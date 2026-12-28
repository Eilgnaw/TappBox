#include "bridge.h"
#include "wasm_container.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAX_HTTPD_REQS   8
#define MAX_HTTPD_PATH   256
#define MAX_HTTPD_BODY   (8 * 1024)

typedef struct {
    bool     used;
    int      client_fd;
    uint32_t session_id;
    char     path[MAX_HTTPD_PATH];
    char    *body;
    size_t   body_len;
} httpd_req_slot_t;

typedef struct {
    int32_t cb_id;
    int32_t req_id;
    int32_t method;
    int32_t body_len;
} httpd_ev_t;

static pthread_mutex_t g_httpd_lock = PTHREAD_MUTEX_INITIALIZER;
static int             g_listen_fd = -1;
static bool            g_httpd_running = false;
static int32_t         g_httpd_cb_id = -1;
static uint32_t        g_httpd_session = 0;
static httpd_req_slot_t g_reqs[MAX_HTTPD_REQS + 1];

static void httpd_ev_main(void *user_data) {
    httpd_ev_t *ev = (httpd_ev_t *)user_data;
    int32_t cb_id = ev->cb_id;
    int32_t req_id = ev->req_id;
    int32_t method = ev->method;
    int32_t body_len = ev->body_len;
    free(ev);
    wasm_container_dispatch_http_req(cb_id, req_id, method, body_len);
}

void sys_httpd_init(void) {
    pthread_mutex_lock(&g_httpd_lock);
    g_listen_fd = -1;
    g_httpd_running = false;
    g_httpd_cb_id = -1;
    for (int i = 1; i <= MAX_HTTPD_REQS; i++) {
        g_reqs[i].used = false;
        g_reqs[i].client_fd = -1;
        g_reqs[i].body = NULL;
        g_reqs[i].body_len = 0;
    }
    pthread_mutex_unlock(&g_httpd_lock);
}

void sys_httpd_cleanup(void) {
    pthread_mutex_lock(&g_httpd_lock);
    g_httpd_running = false;
    if (g_listen_fd >= 0) {
        shutdown(g_listen_fd, SHUT_RDWR);
        close(g_listen_fd);
        g_listen_fd = -1;
    }
    for (int i = 1; i <= MAX_HTTPD_REQS; i++) {
        if (g_reqs[i].used) {
            if (g_reqs[i].client_fd >= 0) close(g_reqs[i].client_fd);
            free(g_reqs[i].body);
            g_reqs[i].used = false;
            g_reqs[i].client_fd = -1;
            g_reqs[i].body = NULL;
            g_reqs[i].body_len = 0;
        }
    }
    pthread_mutex_unlock(&g_httpd_lock);
}

static int32_t parse_http_method(const char *m) {
    if (strcmp(m, "GET") == 0)    return 1;
    if (strcmp(m, "POST") == 0)   return 2;
    if (strcmp(m, "PUT") == 0)    return 3;
    if (strcmp(m, "DELETE") == 0) return 4;
    return 0;
}

static void *httpd_accept_thread(void *arg) {
    uint32_t my_session = (uint32_t)(uintptr_t)arg;

    while (1) {
        int lfd = -1;
        int32_t cb_id = -1;
        pthread_mutex_lock(&g_httpd_lock);
        if (!g_httpd_running || g_httpd_session != my_session || g_listen_fd < 0) {
            pthread_mutex_unlock(&g_httpd_lock);
            break;
        }
        lfd = g_listen_fd;
        cb_id = g_httpd_cb_id;
        pthread_mutex_unlock(&g_httpd_lock);

        struct sockaddr_in cli_addr;
        socklen_t cli_len = sizeof(cli_addr);
        int cfd = accept(lfd, (struct sockaddr *)&cli_addr, &cli_len);
        if (cfd < 0) break;

        /* Set 3s receive timeout on client socket */
        struct timeval tv = { .tv_sec = 3, .tv_usec = 0 };
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        char *raw = (char *)malloc(MAX_HTTPD_BODY + 2048);
        if (!raw) {
            close(cfd);
            continue;
        }

        ssize_t total = 0;
        char *hdr_end = NULL;
        while (total < (ssize_t)(MAX_HTTPD_BODY + 2047)) {
            ssize_t n = recv(cfd, raw + total, (size_t)(MAX_HTTPD_BODY + 2047 - total), 0);
            if (n <= 0) break;
            total += n;
            raw[total] = '\0';
            hdr_end = strstr(raw, "\r\n\r\n");
            if (hdr_end) {
                /* Check Content-Length */
                size_t content_len = 0;
                char *cl = strcasestr(raw, "Content-Length:");
                if (cl && cl < hdr_end) {
                    content_len = (size_t)strtoul(cl + 15, NULL, 10);
                    if (content_len > MAX_HTTPD_BODY) content_len = MAX_HTTPD_BODY;
                }
                size_t body_have = (size_t)(raw + total - (hdr_end + 4));
                if (body_have >= content_len) break;
            }
        }

        if (total <= 0 || !hdr_end) {
            free(raw);
            close(cfd);
            continue;
        }

        char method_str[16] = {0};
        char path_str[MAX_HTTPD_PATH] = {0};
        if (sscanf(raw, "%15s %255s", method_str, path_str) != 2) {
            free(raw);
            close(cfd);
            continue;
        }

        const char *body_ptr = hdr_end + 4;
        size_t body_len = (size_t)(raw + total - body_ptr);
        if (body_len > MAX_HTTPD_BODY) body_len = MAX_HTTPD_BODY;

        int32_t req_id = -1;
        pthread_mutex_lock(&g_httpd_lock);
        if (g_httpd_running && g_httpd_session == my_session) {
            for (int i = 1; i <= MAX_HTTPD_REQS; i++) {
                if (!g_reqs[i].used) {
                    g_reqs[i].used = true;
                    g_reqs[i].client_fd = cfd;
                    g_reqs[i].session_id = my_session;
                    snprintf(g_reqs[i].path, sizeof(g_reqs[i].path), "%s", path_str);
                    if (body_len > 0) {
                        g_reqs[i].body = (char *)malloc(body_len + 1);
                        if (g_reqs[i].body) {
                            memcpy(g_reqs[i].body, body_ptr, body_len);
                            g_reqs[i].body[body_len] = '\0';
                            g_reqs[i].body_len = body_len;
                        }
                    } else {
                        g_reqs[i].body = NULL;
                        g_reqs[i].body_len = 0;
                    }
                    req_id = i;
                    break;
                }
            }
        }
        pthread_mutex_unlock(&g_httpd_lock);

        free(raw);

        if (req_id < 0) {
            const char *busy = "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\n\r\nBusy";
            (void)send(cfd, busy, strlen(busy), 0);
            close(cfd);
            continue;
        }

        httpd_ev_t *ev = (httpd_ev_t *)malloc(sizeof(httpd_ev_t));
        if (ev) {
            ev->cb_id = cb_id;
            ev->req_id = req_id;
            ev->method = parse_http_method(method_str);
            ev->body_len = (int32_t)body_len;
            bridge_post_event(httpd_ev_main, ev, my_session);
        }
    }

    return NULL;
}

static int32_t native_httpd_start(wasm_exec_env_t env, int32_t port, int32_t cb_id) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_HTTPD)) {
        fprintf(stderr, "[sys_httpd] Permission denied (add \"httpd\" to manifest.json permissions)\n");
        return -1;
    }
    if (port <= 0 || port > 65535) return -1;

    sys_httpd_cleanup();

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "[sys_httpd] bind port %d failed\n", port);
        close(fd);
        return -1;
    }
    if (listen(fd, 8) < 0) {
        close(fd);
        return -1;
    }

    uint32_t sid = wasm_container_get_session_id();
    pthread_mutex_lock(&g_httpd_lock);
    g_listen_fd = fd;
    g_httpd_running = true;
    g_httpd_cb_id = cb_id;
    g_httpd_session = sid;
    pthread_mutex_unlock(&g_httpd_lock);

    pthread_t th;
    if (pthread_create(&th, NULL, httpd_accept_thread, (void *)(uintptr_t)sid) != 0) {
        sys_httpd_cleanup();
        return -1;
    }
    pthread_detach(th);
    printf("[sys_httpd] Listening on http://127.0.0.1:%d\n", port);
    return 0;
}

static void native_httpd_stop(wasm_exec_env_t env) {
    (void)env;
    sys_httpd_cleanup();
}

static int32_t native_httpd_read_path(wasm_exec_env_t env, int32_t req_id,
                                      void *out_buf, uint32_t max_len) {
    (void)env;
    if (req_id <= 0 || req_id > MAX_HTTPD_REQS || !out_buf || max_len == 0) return -1;

    int32_t len = -1;
    pthread_mutex_lock(&g_httpd_lock);
    if (g_reqs[req_id].used) {
        size_t n = strlen(g_reqs[req_id].path);
        if (n >= max_len) n = max_len - 1;
        memcpy(out_buf, g_reqs[req_id].path, n);
        ((char *)out_buf)[n] = '\0';
        len = (int32_t)n;
    }
    pthread_mutex_unlock(&g_httpd_lock);
    return len;
}

static int32_t native_httpd_read_body(wasm_exec_env_t env, int32_t req_id,
                                      void *out_buf, uint32_t max_len) {
    (void)env;
    if (req_id <= 0 || req_id > MAX_HTTPD_REQS || !out_buf || max_len == 0) return -1;

    int32_t len = -1;
    pthread_mutex_lock(&g_httpd_lock);
    if (g_reqs[req_id].used) {
        if (g_reqs[req_id].body && g_reqs[req_id].body_len > 0) {
            size_t n = g_reqs[req_id].body_len;
            if (n >= max_len) n = max_len - 1;
            memcpy(out_buf, g_reqs[req_id].body, n);
            ((char *)out_buf)[n] = '\0';
            len = (int32_t)n;
        } else {
            ((char *)out_buf)[0] = '\0';
            len = 0;
        }
    }
    pthread_mutex_unlock(&g_httpd_lock);
    return len;
}

static const char *status_text(int32_t code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 500: return "Internal Server Error";
        default:  return "OK";
    }
}

static int32_t native_httpd_respond(wasm_exec_env_t env, int32_t req_id, int32_t status_code,
                                    const char *content_type, void *body, uint32_t body_len) {
    (void)env;
    if (req_id <= 0 || req_id > MAX_HTTPD_REQS) return -1;

    int cfd = -1;
    pthread_mutex_lock(&g_httpd_lock);
    if (g_reqs[req_id].used) {
        cfd = g_reqs[req_id].client_fd;
        g_reqs[req_id].client_fd = -1;
        free(g_reqs[req_id].body);
        g_reqs[req_id].body = NULL;
        g_reqs[req_id].body_len = 0;
        g_reqs[req_id].used = false;
    }
    pthread_mutex_unlock(&g_httpd_lock);

    if (cfd < 0) return -1;

    char hdr[512];
    int hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 %d %s\r\n"
                        "Content-Type: %s\r\n"
                        "Content-Length: %u\r\n"
                        "Access-Control-Allow-Origin: *\r\n"
                        "Connection: close\r\n\r\n",
                        status_code, status_text(status_code),
                        (content_type && content_type[0]) ? content_type : "text/plain",
                        body_len);
    (void)send(cfd, hdr, (size_t)hlen, 0);
    if (body && body_len > 0) {
        (void)send(cfd, body, body_len, 0);
    }
    close(cfd);
    return 0;
}

static NativeSymbol g_sys_httpd_natives[] = {
    { "start",     (void *)native_httpd_start,     "(ii)i",   NULL },
    { "stop",      (void *)native_httpd_stop,      "()",      NULL },
    { "read_path", (void *)native_httpd_read_path, "(i*~)i",  NULL },
    { "read_body", (void *)native_httpd_read_body, "(i*~)i",  NULL },
    { "respond",   (void *)native_httpd_respond,   "(ii$*~)i", NULL },
};

NativeSymbol *sys_httpd_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_httpd_natives) / sizeof(g_sys_httpd_natives[0]));
    return g_sys_httpd_natives;
}
