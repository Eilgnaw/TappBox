#include "bridge.h"
#include "wasm_container.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAX_MQTT_CLIENTS 2
#define MQTT_TOPIC_MAX   256
#define MQTT_PAYLOAD_MAX 4096

#define MQTT_EVT_CONNECTED    1
#define MQTT_EVT_MESSAGE      2
#define MQTT_EVT_DISCONNECTED 3
#define MQTT_EVT_ERROR        4

typedef struct {
    bool     used;
    bool     closing;
    int      fd;
    int32_t  cb_id;
    uint32_t session_id;
    uint16_t next_pkt_id;
    char     last_topic[MQTT_TOPIC_MAX];
    uint8_t  last_payload[MQTT_PAYLOAD_MAX];
    size_t   last_payload_len;
} mqtt_slot_t;

typedef struct {
    int32_t  mid;
    int32_t  cb_id;
    uint32_t session_id;
    char     host[256];
    int32_t  port;
    char     client_id[64];
} mqtt_job_t;

typedef struct {
    int32_t cb_id;
    int32_t mid;
    int32_t evt;
    int32_t payload_len;
} mqtt_ev_t;

static pthread_mutex_t g_mqtt_lock = PTHREAD_MUTEX_INITIALIZER;
static mqtt_slot_t     g_mqtt[MAX_MQTT_CLIENTS + 1];

static void mqtt_ev_main(void *user_data) {
    mqtt_ev_t *ev = (mqtt_ev_t *)user_data;
    int32_t cb_id = ev->cb_id;
    int32_t mid = ev->mid;
    int32_t evt = ev->evt;
    int32_t payload_len = ev->payload_len;
    free(ev);
    wasm_container_dispatch_mqtt_event(cb_id, mid, evt, payload_len);
}

static void post_mqtt_ev(uint32_t sid, int32_t cb_id, int32_t mid, int32_t evt, int32_t plen) {
    mqtt_ev_t *ev = (mqtt_ev_t *)malloc(sizeof(mqtt_ev_t));
    if (!ev) return;
    ev->cb_id = cb_id;
    ev->mid = mid;
    ev->evt = evt;
    ev->payload_len = plen;
    bridge_post_event(mqtt_ev_main, ev, sid);
}

void sys_mqtt_init(void) {
    pthread_mutex_lock(&g_mqtt_lock);
    for (int i = 1; i <= MAX_MQTT_CLIENTS; i++) {
        memset(&g_mqtt[i], 0, sizeof(g_mqtt[i]));
        g_mqtt[i].fd = -1;
        g_mqtt[i].next_pkt_id = 1;
    }
    pthread_mutex_unlock(&g_mqtt_lock);
}

void sys_mqtt_cleanup(void) {
    pthread_mutex_lock(&g_mqtt_lock);
    for (int i = 1; i <= MAX_MQTT_CLIENTS; i++) {
        if (g_mqtt[i].used) {
            g_mqtt[i].closing = true;
            if (g_mqtt[i].fd >= 0) {
                uint8_t disc[2] = { 0xE0, 0x00 };
                (void)send(g_mqtt[i].fd, disc, 2, 0);
                shutdown(g_mqtt[i].fd, SHUT_RDWR);
                close(g_mqtt[i].fd);
                g_mqtt[i].fd = -1;
            }
            g_mqtt[i].used = false;
        }
    }
    pthread_mutex_unlock(&g_mqtt_lock);
}

static int send_all(int fd, const uint8_t *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static int recv_exact(int fd, uint8_t *buf, size_t len) {
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, buf + got, len - got, 0);
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    return 0;
}

static size_t encode_rem_len(uint8_t *out, size_t x) {
    size_t n = 0;
    do {
        uint8_t b = (uint8_t)(x % 128);
        x /= 128;
        if (x > 0) b |= 0x80;
        out[n++] = b;
    } while (x > 0 && n < 4);
    return n;
}

static int read_packet(int fd, uint8_t *pkt_type, uint8_t **out_body, size_t *out_len) {
    uint8_t hdr = 0;
    if (recv_exact(fd, &hdr, 1) < 0) return -1;
    *pkt_type = hdr;

    size_t mult = 1, rem = 0;
    uint8_t b = 0;
    for (int i = 0; i < 4; i++) {
        if (recv_exact(fd, &b, 1) < 0) return -1;
        rem += (size_t)(b & 0x7F) * mult;
        mult *= 128;
        if ((b & 0x80) == 0) break;
    }
    if (rem > MQTT_PAYLOAD_MAX + MQTT_TOPIC_MAX + 64) return -1;

    uint8_t *body = NULL;
    if (rem > 0) {
        body = (uint8_t *)malloc(rem);
        if (!body) return -1;
        if (recv_exact(fd, body, rem) < 0) {
            free(body);
            return -1;
        }
    }
    *out_body = body;
    *out_len = rem;
    return 0;
}

static void *mqtt_worker_thread(void *arg) {
    mqtt_job_t *job = (mqtt_job_t *)arg;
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
            if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
            close(fd);
            fd = -1;
        }
        freeaddrinfo(res);
    }

    if (fd < 0) {
        pthread_mutex_lock(&g_mqtt_lock);
        if (g_mqtt[job->mid].session_id == job->session_id) g_mqtt[job->mid].used = false;
        pthread_mutex_unlock(&g_mqtt_lock);
        post_mqtt_ev(job->session_id, job->cb_id, job->mid, MQTT_EVT_ERROR, -1);
        free(job);
        return NULL;
    }

    /* Build MQTT 3.1.1 CONNECT packet */
    size_t cid_len = strlen(job->client_id);
    size_t rem_len = 10 + 2 + cid_len;
    uint8_t pkt[256];
    size_t pos = 0;
    pkt[pos++] = 0x10; /* CONNECT */
    pos += encode_rem_len(pkt + pos, rem_len);
    pkt[pos++] = 0x00; pkt[pos++] = 0x04;
    pkt[pos++] = 'M';  pkt[pos++] = 'Q'; pkt[pos++] = 'T'; pkt[pos++] = 'T';
    pkt[pos++] = 0x04; /* Protocol Level 4 (MQTT 3.1.1) */
    pkt[pos++] = 0x02; /* Clean Session */
    pkt[pos++] = 0x00; pkt[pos++] = 30; /* Keepalive 30s */
    pkt[pos++] = (uint8_t)(cid_len >> 8);
    pkt[pos++] = (uint8_t)(cid_len & 0xFF);
    memcpy(pkt + pos, job->client_id, cid_len);
    pos += cid_len;

    if (send_all(fd, pkt, pos) < 0) {
        close(fd);
        pthread_mutex_lock(&g_mqtt_lock);
        if (g_mqtt[job->mid].session_id == job->session_id) g_mqtt[job->mid].used = false;
        pthread_mutex_unlock(&g_mqtt_lock);
        post_mqtt_ev(job->session_id, job->cb_id, job->mid, MQTT_EVT_ERROR, -2);
        free(job);
        return NULL;
    }

    /* Wait for CONNACK */
    uint8_t ptype = 0;
    uint8_t *body = NULL;
    size_t blen = 0;
    if (read_packet(fd, &ptype, &body, &blen) < 0 ||
        (ptype & 0xF0) != 0x20 || blen < 2 || body[1] != 0x00) {
        free(body);
        close(fd);
        pthread_mutex_lock(&g_mqtt_lock);
        if (g_mqtt[job->mid].session_id == job->session_id) g_mqtt[job->mid].used = false;
        pthread_mutex_unlock(&g_mqtt_lock);
        post_mqtt_ev(job->session_id, job->cb_id, job->mid, MQTT_EVT_ERROR, -3);
        free(job);
        return NULL;
    }
    free(body);

    bool cancelled = false;
    pthread_mutex_lock(&g_mqtt_lock);
    if (!g_mqtt[job->mid].used || g_mqtt[job->mid].closing ||
        g_mqtt[job->mid].session_id != job->session_id) {
        cancelled = true;
    } else {
        g_mqtt[job->mid].fd = fd;
    }
    pthread_mutex_unlock(&g_mqtt_lock);

    if (cancelled) {
        close(fd);
        free(job);
        return NULL;
    }

    post_mqtt_ev(job->session_id, job->cb_id, job->mid, MQTT_EVT_CONNECTED, 0);

    /* Main MQTT receive + keepalive loop */
    while (1) {
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        int pr = poll(&pfd, 1, 20000); /* 20s keepalive ping interval */
        if (pr < 0) break;
        if (pr == 0) {
            uint8_t ping[2] = { 0xC0, 0x00 }; /* PINGREQ */
            if (send_all(fd, ping, 2) < 0) break;
            continue;
        }

        ptype = 0;
        body = NULL;
        blen = 0;
        if (read_packet(fd, &ptype, &body, &blen) < 0) break;

        uint8_t kind = ptype & 0xF0;
        if (kind == 0x30 && body && blen >= 2) { /* PUBLISH */
            uint16_t tlen = (uint16_t)((body[0] << 8) | body[1]);
            uint8_t qos = (ptype >> 1) & 0x03;
            size_t off = 2 + tlen;
            if (off <= blen) {
                if (qos > 0 && off + 2 <= blen) {
                    uint16_t pid = (uint16_t)((body[off] << 8) | body[off + 1]);
                    off += 2;
                    if (qos == 1) {
                        uint8_t puback[4] = { 0x40, 0x02, (uint8_t)(pid >> 8), (uint8_t)(pid & 0xFF) };
                        (void)send_all(fd, puback, 4);
                    }
                }
                size_t plen = blen - off;
                if (plen >= MQTT_PAYLOAD_MAX) plen = MQTT_PAYLOAD_MAX - 1;
                size_t tcp_tlen = (tlen < MQTT_TOPIC_MAX - 1) ? tlen : (MQTT_TOPIC_MAX - 1);

                pthread_mutex_lock(&g_mqtt_lock);
                if (g_mqtt[job->mid].used && g_mqtt[job->mid].session_id == job->session_id) {
                    memcpy(g_mqtt[job->mid].last_topic, body + 2, tcp_tlen);
                    g_mqtt[job->mid].last_topic[tcp_tlen] = '\0';
                    memcpy(g_mqtt[job->mid].last_payload, body + off, plen);
                    g_mqtt[job->mid].last_payload[plen] = '\0';
                    g_mqtt[job->mid].last_payload_len = plen;
                }
                pthread_mutex_unlock(&g_mqtt_lock);

                post_mqtt_ev(job->session_id, job->cb_id, job->mid, MQTT_EVT_MESSAGE, (int32_t)plen);
            }
        }
        free(body);
    }

    bool notify = false;
    pthread_mutex_lock(&g_mqtt_lock);
    if (g_mqtt[job->mid].used && g_mqtt[job->mid].session_id == job->session_id) {
        notify = !g_mqtt[job->mid].closing;
        if (g_mqtt[job->mid].fd >= 0) {
            close(g_mqtt[job->mid].fd);
            g_mqtt[job->mid].fd = -1;
        }
        g_mqtt[job->mid].used = false;
    } else {
        close(fd);
    }
    pthread_mutex_unlock(&g_mqtt_lock);

    if (notify) {
        post_mqtt_ev(job->session_id, job->cb_id, job->mid, MQTT_EVT_DISCONNECTED, 0);
    }
    free(job);
    return NULL;
}

static int32_t native_mqtt_connect(wasm_exec_env_t env, const char *host, int32_t port,
                                   const char *client_id, int32_t cb_id) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_MQTT)) {
        fprintf(stderr, "[sys_mqtt] Permission denied (add \"mqtt\" to manifest.json permissions)\n");
        return -1;
    }
    if (!host || !host[0] || port <= 0 || port > 65535) return -1;

    uint32_t sid = wasm_container_get_session_id();
    int32_t mid = -1;

    pthread_mutex_lock(&g_mqtt_lock);
    for (int i = 1; i <= MAX_MQTT_CLIENTS; i++) {
        if (!g_mqtt[i].used) {
            memset(&g_mqtt[i], 0, sizeof(g_mqtt[i]));
            g_mqtt[i].used = true;
            g_mqtt[i].fd = -1;
            g_mqtt[i].cb_id = cb_id;
            g_mqtt[i].session_id = sid;
            g_mqtt[i].next_pkt_id = 1;
            mid = i;
            break;
        }
    }
    pthread_mutex_unlock(&g_mqtt_lock);
    if (mid < 0) return -1;

    mqtt_job_t *job = (mqtt_job_t *)calloc(1, sizeof(mqtt_job_t));
    if (!job) return -1;
    job->mid = mid;
    job->cb_id = cb_id;
    job->session_id = sid;
    snprintf(job->host, sizeof(job->host), "%s", host);
    job->port = port;
    snprintf(job->client_id, sizeof(job->client_id), "%s",
             (client_id && client_id[0]) ? client_id : "tapp-sim");

    pthread_t th;
    if (pthread_create(&th, NULL, mqtt_worker_thread, job) != 0) {
        free(job);
        pthread_mutex_lock(&g_mqtt_lock);
        g_mqtt[mid].used = false;
        pthread_mutex_unlock(&g_mqtt_lock);
        return -1;
    }
    pthread_detach(th);
    return mid;
}

static int32_t native_mqtt_subscribe(wasm_exec_env_t env, int32_t mid, const char *topic, int32_t qos) {
    (void)env;
    if (mid <= 0 || mid > MAX_MQTT_CLIENTS || !topic || !topic[0]) return -1;

    int fd = -1;
    uint16_t pid = 1;
    pthread_mutex_lock(&g_mqtt_lock);
    if (g_mqtt[mid].used && g_mqtt[mid].fd >= 0) {
        fd = g_mqtt[mid].fd;
        pid = g_mqtt[mid].next_pkt_id++;
    }
    pthread_mutex_unlock(&g_mqtt_lock);
    if (fd < 0) return -1;

    size_t tlen = strlen(topic);
    if (tlen > MQTT_TOPIC_MAX) return -1;
    size_t rem_len = 2 + 2 + tlen + 1;

    uint8_t pkt[512];
    size_t pos = 0;
    pkt[pos++] = 0x82; /* SUBSCRIBE */
    pos += encode_rem_len(pkt + pos, rem_len);
    pkt[pos++] = (uint8_t)(pid >> 8);
    pkt[pos++] = (uint8_t)(pid & 0xFF);
    pkt[pos++] = (uint8_t)(tlen >> 8);
    pkt[pos++] = (uint8_t)(tlen & 0xFF);
    memcpy(pkt + pos, topic, tlen);
    pos += tlen;
    pkt[pos++] = (uint8_t)(qos & 0x01);

    return (send_all(fd, pkt, pos) == 0) ? 0 : -1;
}

static int32_t native_mqtt_publish(wasm_exec_env_t env, int32_t mid, const char *topic,
                                   void *payload, uint32_t payload_len, int32_t qos) {
    (void)env;
    if (mid <= 0 || mid > MAX_MQTT_CLIENTS || !topic || !topic[0]) return -1;
    if (payload_len > MQTT_PAYLOAD_MAX) return -1;

    int fd = -1;
    uint16_t pid = 1;
    pthread_mutex_lock(&g_mqtt_lock);
    if (g_mqtt[mid].used && g_mqtt[mid].fd >= 0) {
        fd = g_mqtt[mid].fd;
        pid = g_mqtt[mid].next_pkt_id++;
    }
    pthread_mutex_unlock(&g_mqtt_lock);
    if (fd < 0) return -1;

    size_t tlen = strlen(topic);
    uint8_t q = (qos > 0) ? 1 : 0;
    size_t rem_len = 2 + tlen + (q ? 2 : 0) + payload_len;

    uint8_t *pkt = (uint8_t *)malloc(1 + 4 + rem_len);
    if (!pkt) return -1;

    size_t pos = 0;
    pkt[pos++] = (uint8_t)(0x30 | (q << 1));
    pos += encode_rem_len(pkt + pos, rem_len);
    pkt[pos++] = (uint8_t)(tlen >> 8);
    pkt[pos++] = (uint8_t)(tlen & 0xFF);
    memcpy(pkt + pos, topic, tlen);
    pos += tlen;
    if (q) {
        pkt[pos++] = (uint8_t)(pid >> 8);
        pkt[pos++] = (uint8_t)(pid & 0xFF);
    }
    if (payload && payload_len > 0) {
        memcpy(pkt + pos, payload, payload_len);
        pos += payload_len;
    }

    int rc = send_all(fd, pkt, pos);
    free(pkt);
    return (rc == 0) ? 0 : -1;
}

static int32_t native_mqtt_read_topic(wasm_exec_env_t env, int32_t mid,
                                      void *out_buf, uint32_t max_len) {
    (void)env;
    if (mid <= 0 || mid > MAX_MQTT_CLIENTS || !out_buf || max_len == 0) return -1;

    int32_t len = 0;
    pthread_mutex_lock(&g_mqtt_lock);
    size_t n = strlen(g_mqtt[mid].last_topic);
    if (n >= max_len) n = max_len - 1;
    memcpy(out_buf, g_mqtt[mid].last_topic, n);
    ((char *)out_buf)[n] = '\0';
    len = (int32_t)n;
    pthread_mutex_unlock(&g_mqtt_lock);
    return len;
}

static int32_t native_mqtt_read_payload(wasm_exec_env_t env, int32_t mid,
                                        void *out_buf, uint32_t max_len) {
    (void)env;
    if (mid <= 0 || mid > MAX_MQTT_CLIENTS || !out_buf || max_len == 0) return -1;

    int32_t len = 0;
    pthread_mutex_lock(&g_mqtt_lock);
    size_t n = g_mqtt[mid].last_payload_len;
    if (n >= max_len) n = max_len - 1;
    if (n > 0) memcpy(out_buf, g_mqtt[mid].last_payload, n);
    ((char *)out_buf)[n] = '\0';
    len = (int32_t)n;
    pthread_mutex_unlock(&g_mqtt_lock);
    return len;
}

static void native_mqtt_close(wasm_exec_env_t env, int32_t mid) {
    (void)env;
    if (mid <= 0 || mid > MAX_MQTT_CLIENTS) return;

    pthread_mutex_lock(&g_mqtt_lock);
    if (g_mqtt[mid].used) {
        g_mqtt[mid].closing = true;
        if (g_mqtt[mid].fd >= 0) {
            uint8_t disc[2] = { 0xE0, 0x00 };
            (void)send(g_mqtt[mid].fd, disc, 2, 0);
            shutdown(g_mqtt[mid].fd, SHUT_RDWR);
            close(g_mqtt[mid].fd);
            g_mqtt[mid].fd = -1;
        }
        g_mqtt[mid].used = false;
    }
    pthread_mutex_unlock(&g_mqtt_lock);
}

static NativeSymbol g_sys_mqtt_natives[] = {
    { "connect",      (void *)native_mqtt_connect,      "($i$i)i",  NULL },
    { "subscribe",    (void *)native_mqtt_subscribe,    "(i$i)i",   NULL },
    { "publish",      (void *)native_mqtt_publish,      "(i$*~i)i", NULL },
    { "read_topic",   (void *)native_mqtt_read_topic,   "(i*~)i",   NULL },
    { "read_payload", (void *)native_mqtt_read_payload, "(i*~)i",   NULL },
    { "close",        (void *)native_mqtt_close,        "(i)",      NULL },
};

NativeSymbol *sys_mqtt_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_mqtt_natives) / sizeof(g_sys_mqtt_natives[0]));
    return g_sys_mqtt_natives;
}
