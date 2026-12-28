#include "bridge.h"
#include "wasm_container.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAX_TCP_SOCKS 4
#define TCP_RX_CAP    (16 * 1024)

#define TCP_EVT_CONNECTED 1
#define TCP_EVT_DATA      2
#define TCP_EVT_CLOSED    3
#define TCP_EVT_ERROR     4
#define TCP_EVT_ACCEPTED  5

typedef struct {
    bool     used;
    bool     closing;
    int      fd;
    int32_t  cb_id;
    uint32_t session_id;
    uint8_t  rx_buf[TCP_RX_CAP];
    size_t   rx_len;
} tcp_slot_t;

typedef struct {
    int32_t  sock_id;
    int32_t  cb_id;
    uint32_t session_id;
    char     host[256];
    int32_t  port;
} tcp_connect_job_t;

typedef struct {
    int32_t cb_id;
    int32_t sock_id;
    int32_t evt;
    int32_t arg;
} tcp_ev_t;

static pthread_mutex_t g_tcp_lock = PTHREAD_MUTEX_INITIALIZER;
static tcp_slot_t      g_socks[MAX_TCP_SOCKS + 1];
static int             g_listen_fd = -1;
static bool            g_listening = false;
static int32_t         g_listen_cb = -1;
static uint32_t        g_listen_sid = 0;

static void tcp_ev_main(void *user_data) {
    tcp_ev_t *ev = (tcp_ev_t *)user_data;
    int32_t cb_id = ev->cb_id;
    int32_t sock_id = ev->sock_id;
    int32_t evt = ev->evt;
    int32_t arg = ev->arg;
    free(ev);
    wasm_container_dispatch_tcp_event(cb_id, sock_id, evt, arg);
}

static void post_tcp_ev(uint32_t sid, int32_t cb_id, int32_t sock_id, int32_t evt, int32_t arg) {
    tcp_ev_t *ev = (tcp_ev_t *)malloc(sizeof(tcp_ev_t));
    if (!ev) return;
    ev->cb_id = cb_id;
    ev->sock_id = sock_id;
    ev->evt = evt;
    ev->arg = arg;
    bridge_post_event(tcp_ev_main, ev, sid);
}

void sys_tcp_init(void) {
    pthread_mutex_lock(&g_tcp_lock);
    g_listen_fd = -1;
    g_listening = false;
    g_listen_cb = -1;
    for (int i = 1; i <= MAX_TCP_SOCKS; i++) {
        g_socks[i].used = false;
        g_socks[i].closing = false;
        g_socks[i].fd = -1;
        g_socks[i].rx_len = 0;
    }
    pthread_mutex_unlock(&g_tcp_lock);
}

void sys_tcp_cleanup(void) {
    pthread_mutex_lock(&g_tcp_lock);
    g_listening = false;
    if (g_listen_fd >= 0) {
        shutdown(g_listen_fd, SHUT_RDWR);
        close(g_listen_fd);
        g_listen_fd = -1;
    }
    for (int i = 1; i <= MAX_TCP_SOCKS; i++) {
        if (g_socks[i].used) {
            g_socks[i].closing = true;
            if (g_socks[i].fd >= 0) {
                shutdown(g_socks[i].fd, SHUT_RDWR);
                close(g_socks[i].fd);
                g_socks[i].fd = -1;
            }
            g_socks[i].used = false;
            g_socks[i].rx_len = 0;
        }
    }
    pthread_mutex_unlock(&g_tcp_lock);
}

static void *tcp_reader_thread(void *arg) {
    tcp_connect_job_t *job = (tcp_connect_job_t *)arg;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", job->port);

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    int fd = -1;
    if (getaddrinfo(job->host, port_str, &hints, &res) == 0 && res) {
        for (struct addrinfo *p = res; p != NULL; p = p->ai_next) {
            fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
            if (fd < 0) continue;
            if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) {
                break;
            }
            close(fd);
            fd = -1;
        }
        freeaddrinfo(res);
    }

    if (fd < 0) {
        pthread_mutex_lock(&g_tcp_lock);
        if (g_socks[job->sock_id].session_id == job->session_id) {
            g_socks[job->sock_id].used = false;
        }
        pthread_mutex_unlock(&g_tcp_lock);
        post_tcp_ev(job->session_id, job->cb_id, job->sock_id, TCP_EVT_ERROR, -1);
        free(job);
        return NULL;
    }

    bool cancelled = false;
    pthread_mutex_lock(&g_tcp_lock);
    if (!g_socks[job->sock_id].used || g_socks[job->sock_id].closing ||
        g_socks[job->sock_id].session_id != job->session_id) {
        cancelled = true;
    } else {
        g_socks[job->sock_id].fd = fd;
    }
    pthread_mutex_unlock(&g_tcp_lock);

    if (cancelled) {
        close(fd);
        free(job);
        return NULL;
    }

    post_tcp_ev(job->session_id, job->cb_id, job->sock_id, TCP_EVT_CONNECTED, 0);

    uint8_t tmp[2048];
    while (1) {
        ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
        if (n <= 0) break;

        size_t avail = 0;
        bool alive = false;
        pthread_mutex_lock(&g_tcp_lock);
        if (g_socks[job->sock_id].used && g_socks[job->sock_id].session_id == job->session_id) {
            alive = true;
            size_t space = TCP_RX_CAP - g_socks[job->sock_id].rx_len;
            size_t cp = ((size_t)n < space) ? (size_t)n : space;
            if (cp > 0) {
                memcpy(g_socks[job->sock_id].rx_buf + g_socks[job->sock_id].rx_len, tmp, cp);
                g_socks[job->sock_id].rx_len += cp;
            }
            avail = g_socks[job->sock_id].rx_len;
        }
        pthread_mutex_unlock(&g_tcp_lock);

        if (!alive) break;
        post_tcp_ev(job->session_id, job->cb_id, job->sock_id, TCP_EVT_DATA, (int32_t)avail);
    }

    bool should_notify = false;
    pthread_mutex_lock(&g_tcp_lock);
    if (g_socks[job->sock_id].used && g_socks[job->sock_id].session_id == job->session_id) {
        should_notify = !g_socks[job->sock_id].closing;
        if (g_socks[job->sock_id].fd >= 0) {
            close(g_socks[job->sock_id].fd);
            g_socks[job->sock_id].fd = -1;
        }
        g_socks[job->sock_id].used = false;
    } else {
        close(fd);
    }
    pthread_mutex_unlock(&g_tcp_lock);

    if (should_notify) {
        post_tcp_ev(job->session_id, job->cb_id, job->sock_id, TCP_EVT_CLOSED, 0);
    }
    free(job);
    return NULL;
}

static int32_t native_tcp_connect(wasm_exec_env_t env, const char *host, int32_t port, int32_t cb_id) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_TCP)) {
        fprintf(stderr, "[sys_tcp] Permission denied (add \"tcp\" to manifest.json permissions)\n");
        return -1;
    }
    if (!host || !host[0] || port <= 0 || port > 65535) return -1;

    uint32_t sid = wasm_container_get_session_id();
    int32_t sock_id = -1;

    pthread_mutex_lock(&g_tcp_lock);
    for (int i = 1; i <= MAX_TCP_SOCKS; i++) {
        if (!g_socks[i].used) {
            g_socks[i].used = true;
            g_socks[i].closing = false;
            g_socks[i].fd = -1;
            g_socks[i].cb_id = cb_id;
            g_socks[i].session_id = sid;
            g_socks[i].rx_len = 0;
            sock_id = i;
            break;
        }
    }
    pthread_mutex_unlock(&g_tcp_lock);

    if (sock_id < 0) return -1;

    tcp_connect_job_t *job = (tcp_connect_job_t *)calloc(1, sizeof(tcp_connect_job_t));
    if (!job) return -1;
    job->sock_id = sock_id;
    job->cb_id = cb_id;
    job->session_id = sid;
    snprintf(job->host, sizeof(job->host), "%s", host);
    job->port = port;

    pthread_t th;
    if (pthread_create(&th, NULL, tcp_reader_thread, job) != 0) {
        free(job);
        pthread_mutex_lock(&g_tcp_lock);
        g_socks[sock_id].used = false;
        pthread_mutex_unlock(&g_tcp_lock);
        return -1;
    }
    pthread_detach(th);
    return sock_id;
}

static int32_t native_tcp_send(wasm_exec_env_t env, int32_t sock_id, void *buf, uint32_t byte_len) {
    (void)env;
    if (sock_id <= 0 || sock_id > MAX_TCP_SOCKS || !buf || byte_len == 0) return -1;

    int fd = -1;
    pthread_mutex_lock(&g_tcp_lock);
    if (g_socks[sock_id].used) fd = g_socks[sock_id].fd;
    pthread_mutex_unlock(&g_tcp_lock);

    if (fd < 0) return -1;
    ssize_t sent = send(fd, buf, byte_len, 0);
    return (sent >= 0) ? (int32_t)sent : -1;
}

static int32_t native_tcp_recv(wasm_exec_env_t env, int32_t sock_id, void *out_buf, uint32_t max_len) {
    (void)env;
    if (sock_id <= 0 || sock_id > MAX_TCP_SOCKS || !out_buf || max_len == 0) return -1;

    int32_t n = 0;
    pthread_mutex_lock(&g_tcp_lock);
    if (g_socks[sock_id].rx_len > 0) {
        size_t cp = (g_socks[sock_id].rx_len < max_len) ? g_socks[sock_id].rx_len : max_len;
        memcpy(out_buf, g_socks[sock_id].rx_buf, cp);
        if (cp < g_socks[sock_id].rx_len) {
            memmove(g_socks[sock_id].rx_buf, g_socks[sock_id].rx_buf + cp,
                    g_socks[sock_id].rx_len - cp);
        }
        g_socks[sock_id].rx_len -= cp;
        n = (int32_t)cp;
    }
    pthread_mutex_unlock(&g_tcp_lock);
    return n;
}

static void native_tcp_close(wasm_exec_env_t env, int32_t sock_id) {
    (void)env;
    if (sock_id <= 0 || sock_id > MAX_TCP_SOCKS) return;

    pthread_mutex_lock(&g_tcp_lock);
    if (g_socks[sock_id].used) {
        g_socks[sock_id].closing = true;
        if (g_socks[sock_id].fd >= 0) {
            shutdown(g_socks[sock_id].fd, SHUT_RDWR);
            close(g_socks[sock_id].fd);
            g_socks[sock_id].fd = -1;
        }
        g_socks[sock_id].used = false;
        g_socks[sock_id].rx_len = 0;
    }
    pthread_mutex_unlock(&g_tcp_lock);
}

typedef struct {
    int32_t  sock_id;
    int32_t  cb_id;
    uint32_t session_id;
    int      fd;
} tcp_accepted_job_t;

static void *tcp_accepted_reader(void *arg) {
    tcp_accepted_job_t *job = (tcp_accepted_job_t *)arg;
    int fd = job->fd;

    post_tcp_ev(job->session_id, job->cb_id, job->sock_id, TCP_EVT_ACCEPTED, 0);

    uint8_t tmp[2048];
    while (1) {
        ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
        if (n <= 0) break;

        size_t avail = 0;
        bool alive = false;
        pthread_mutex_lock(&g_tcp_lock);
        if (g_socks[job->sock_id].used && g_socks[job->sock_id].session_id == job->session_id) {
            alive = true;
            size_t space = TCP_RX_CAP - g_socks[job->sock_id].rx_len;
            size_t cp = ((size_t)n < space) ? (size_t)n : space;
            if (cp > 0) {
                memcpy(g_socks[job->sock_id].rx_buf + g_socks[job->sock_id].rx_len, tmp, cp);
                g_socks[job->sock_id].rx_len += cp;
            }
            avail = g_socks[job->sock_id].rx_len;
        }
        pthread_mutex_unlock(&g_tcp_lock);

        if (!alive) break;
        post_tcp_ev(job->session_id, job->cb_id, job->sock_id, TCP_EVT_DATA, (int32_t)avail);
    }

    bool should_notify = false;
    pthread_mutex_lock(&g_tcp_lock);
    if (g_socks[job->sock_id].used && g_socks[job->sock_id].session_id == job->session_id) {
        should_notify = !g_socks[job->sock_id].closing;
        if (g_socks[job->sock_id].fd >= 0) {
            close(g_socks[job->sock_id].fd);
            g_socks[job->sock_id].fd = -1;
        }
        g_socks[job->sock_id].used = false;
    } else {
        close(fd);
    }
    pthread_mutex_unlock(&g_tcp_lock);

    if (should_notify) {
        post_tcp_ev(job->session_id, job->cb_id, job->sock_id, TCP_EVT_CLOSED, 0);
    }
    free(job);
    return NULL;
}

static void *tcp_accept_loop(void *arg) {
    uint32_t my_sid = (uint32_t)(uintptr_t)arg;

    while (1) {
        int lfd = -1;
        int32_t cb_id = -1;
        pthread_mutex_lock(&g_tcp_lock);
        if (!g_listening || g_listen_sid != my_sid || g_listen_fd < 0) {
            pthread_mutex_unlock(&g_tcp_lock);
            break;
        }
        lfd = g_listen_fd;
        cb_id = g_listen_cb;
        pthread_mutex_unlock(&g_tcp_lock);

        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        int cfd = accept(lfd, (struct sockaddr *)&cli, &clen);
        if (cfd < 0) break;

        int32_t sock_id = -1;
        pthread_mutex_lock(&g_tcp_lock);
        if (g_listening && g_listen_sid == my_sid) {
            for (int i = 1; i <= MAX_TCP_SOCKS; i++) {
                if (!g_socks[i].used) {
                    g_socks[i].used = true;
                    g_socks[i].closing = false;
                    g_socks[i].fd = cfd;
                    g_socks[i].cb_id = cb_id;
                    g_socks[i].session_id = my_sid;
                    g_socks[i].rx_len = 0;
                    sock_id = i;
                    break;
                }
            }
        }
        pthread_mutex_unlock(&g_tcp_lock);

        if (sock_id < 0) {
            close(cfd);
            continue;
        }

        tcp_accepted_job_t *job = (tcp_accepted_job_t *)malloc(sizeof(tcp_accepted_job_t));
        if (!job) {
            close(cfd);
            continue;
        }
        job->sock_id = sock_id;
        job->cb_id = cb_id;
        job->session_id = my_sid;
        job->fd = cfd;

        pthread_t th;
        if (pthread_create(&th, NULL, tcp_accepted_reader, job) == 0) {
            pthread_detach(th);
        } else {
            free(job);
            close(cfd);
        }
    }
    return NULL;
}

static int32_t native_tcp_listen(wasm_exec_env_t env, int32_t port, int32_t cb_id) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_TCP)) return -1;
    if (port <= 0 || port > 65500) return -1;

    pthread_mutex_lock(&g_tcp_lock);
    g_listening = false;
    if (g_listen_fd >= 0) {
        shutdown(g_listen_fd, SHUT_RDWR);
        close(g_listen_fd);
        g_listen_fd = -1;
    }
    pthread_mutex_unlock(&g_tcp_lock);

    int fd = -1;
    int32_t bound_port = -1;
    for (int32_t p = port; p < port + 16; p++) {
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) continue;
        int opt = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons((uint16_t)p);

        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 && listen(fd, 4) == 0) {
            bound_port = p;
            break;
        }
        close(fd);
        fd = -1;
    }

    if (fd < 0 || bound_port < 0) return -1;

    uint32_t sid = wasm_container_get_session_id();
    pthread_mutex_lock(&g_tcp_lock);
    g_listen_fd = fd;
    g_listening = true;
    g_listen_cb = cb_id;
    g_listen_sid = sid;
    pthread_mutex_unlock(&g_tcp_lock);

    pthread_t th;
    if (pthread_create(&th, NULL, tcp_accept_loop, (void *)(uintptr_t)sid) != 0) {
        close(fd);
        return -1;
    }
    pthread_detach(th);
    return bound_port;
}

static void native_tcp_stop_listen(wasm_exec_env_t env) {
    (void)env;
    pthread_mutex_lock(&g_tcp_lock);
    g_listening = false;
    if (g_listen_fd >= 0) {
        shutdown(g_listen_fd, SHUT_RDWR);
        close(g_listen_fd);
        g_listen_fd = -1;
    }
    pthread_mutex_unlock(&g_tcp_lock);
}

static NativeSymbol g_sys_tcp_natives[] = {
    { "connect",     (void *)native_tcp_connect,     "($ii)i", NULL },
    { "listen",      (void *)native_tcp_listen,      "(ii)i",  NULL },
    { "stop_listen", (void *)native_tcp_stop_listen, "()",     NULL },
    { "send",        (void *)native_tcp_send,        "(i*~)i", NULL },
    { "recv",        (void *)native_tcp_recv,        "(i*~)i", NULL },
    { "close",       (void *)native_tcp_close,       "(i)",    NULL },
};

NativeSymbol *sys_tcp_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_tcp_natives) / sizeof(g_sys_tcp_natives[0]));
    return g_sys_tcp_natives;
}
