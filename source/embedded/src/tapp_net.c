#include "tapp_embedded.h"
#include "tal_api.h"
#include "tal_network.h"
#include "tal_memory.h"
#include "tal_thread.h"
#include "lv_vendor.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_HTTPD_REQS 4
#define MAX_HTTP_REQS  4
#define MAX_TCP_SOCKS  4

/* ---- Helper: resolve host string -> TUYA_IP_ADDR_T ---- */
static bool resolve_host(const char *host, TUYA_IP_ADDR_T *out_ip)
{
    if (!host || !out_ip) return false;
    if (strcmp(host, "127.0.0.1") == 0 || strcmp(host, "localhost") == 0) {
        *out_ip = TY_IPADDR_LOOPBACK;
        return true;
    }
    /* Try numeric dotted-quad first */
    bool digits_only = true;
    for (const char *p = host; *p; p++) {
        if ((*p < '0' || *p > '9') && *p != '.') { digits_only = false; break; }
    }
    if (digits_only) {
        *out_ip = tal_net_str2addr(host);
        return (*out_ip != 0);
    }
    return (tal_net_gethostbyname(host, out_ip) == OPRT_OK && *out_ip != 0);
}

/* ============================================================================
 * 1. Embedded HTTP/1.1 Server (sys_httpd)
 * ========================================================================== */
typedef struct {
    bool    used;
    int     client_fd;
    char    path[128];
    char    body[512];
    int32_t body_len;
} httpd_req_slot_t;

static volatile bool    g_httpd_run = false;
static int              g_httpd_fd = -1;
static int32_t          g_httpd_cb = -1;
static THREAD_HANDLE    g_httpd_thrd = NULL;
static httpd_req_slot_t g_httpd_reqs[MAX_HTTPD_REQS];

typedef struct {
    int32_t cb_id, req_id, method, body_len;
} httpd_async_t;

static void httpd_async_cb(void *ud)
{
    httpd_async_t *a = (httpd_async_t *)ud;
    if (!a) return;
    tapp_runtime_dispatch_http_req(a->cb_id, a->req_id, a->method, a->body_len);
    tal_free(a);
}

static void httpd_thread(void *arg)
{
    (void)arg;
    char rx[1024];
    while (g_httpd_run && g_httpd_fd >= 0) {
        TUYA_IP_ADDR_T cip = 0;
        uint16_t cport = 0;
        int cfd = tal_net_accept(g_httpd_fd, &cip, &cport);
        if (cfd < 0) {
            if (!g_httpd_run) break;
            tal_system_sleep(20);
            continue;
        }
        tal_net_set_timeout(cfd, 1500, TRANS_RECV);
        int n = tal_net_recv(cfd, rx, sizeof(rx) - 1);
        if (n <= 0) {
            tal_net_close(cfd);
            continue;
        }
        rx[n] = '\0';

        int32_t method = 0;
        if (strncmp(rx, "GET ", 4) == 0) method = 1;
        else if (strncmp(rx, "POST ", 5) == 0) method = 2;
        else if (strncmp(rx, "PUT ", 4) == 0) method = 3;
        else if (strncmp(rx, "DELETE ", 7) == 0) method = 4;

        char path[128] = "/";
        char *sp1 = strchr(rx, ' ');
        if (sp1) {
            sp1++;
            char *sp2 = strchr(sp1, ' ');
            size_t plen = sp2 ? (size_t)(sp2 - sp1) : strlen(sp1);
            if (plen >= sizeof(path)) plen = sizeof(path) - 1;
            memcpy(path, sp1, plen);
            path[plen] = '\0';
        }

        const char *bptr = strstr(rx, "\r\n\r\n");
        int32_t blen = 0;
        if (bptr) {
            bptr += 4;
            blen = (int32_t)(n - (bptr - rx));
            if (blen < 0) blen = 0;
            if (blen > 511) blen = 511;
        }

        int slot = -1;
        for (int i = 0; i < MAX_HTTPD_REQS; i++) {
            if (!g_httpd_reqs[i].used) { slot = i; break; }
        }
        if (slot < 0) {
            const char *busy = "HTTP/1.1 503 Busy\r\nContent-Length: 4\r\nConnection: close\r\n\r\nBusy";
            tal_net_send(cfd, busy, (uint32_t)strlen(busy));
            tal_net_close(cfd);
            continue;
        }

        memset(&g_httpd_reqs[slot], 0, sizeof(g_httpd_reqs[slot]));
        g_httpd_reqs[slot].used = true;
        g_httpd_reqs[slot].client_fd = cfd;
        snprintf(g_httpd_reqs[slot].path, sizeof(g_httpd_reqs[slot].path), "%s", path);
        if (bptr && blen > 0) memcpy(g_httpd_reqs[slot].body, bptr, (size_t)blen);
        g_httpd_reqs[slot].body_len = blen;

        httpd_async_t *ev = (httpd_async_t *)tal_malloc(sizeof(httpd_async_t));
        if (ev) {
            ev->cb_id = g_httpd_cb;
            ev->req_id = slot + 1;
            ev->method = method;
            ev->body_len = blen;
            lv_vendor_disp_lock();
            lv_async_call(httpd_async_cb, ev);
            lv_vendor_disp_unlock();
        } else {
            tal_net_close(cfd);
            g_httpd_reqs[slot].used = false;
        }
    }
    if (g_httpd_fd >= 0) { tal_net_close(g_httpd_fd); g_httpd_fd = -1; }
    THREAD_HANDLE self = g_httpd_thrd;
    g_httpd_thrd = NULL;
    if (self) tal_thread_delete(self);
}

int32_t tapp_net_httpd_start(int32_t port, int32_t cb_id)
{
    tapp_net_httpd_stop();
    if (port <= 0 || port > 65535) return -1;

    int fd = tal_net_socket_create(PROTOCOL_TCP);
    if (fd < 0) {
        PR_ERR("[TappNet] httpd socket create failed");
        return -1;
    }
    tal_net_set_reuse(fd);
    if (tal_net_bind(fd, TY_IPADDR_ANY, (uint16_t)port) < 0) {
        PR_ERR("[TappNet] httpd bind port %d failed", (int)port);
        tal_net_close(fd);
        return -1;
    }
    if (tal_net_listen(fd, 4) < 0) {
        PR_ERR("[TappNet] httpd listen failed");
        tal_net_close(fd);
        return -1;
    }

    memset(g_httpd_reqs, 0, sizeof(g_httpd_reqs));
    g_httpd_fd = fd;
    g_httpd_cb = cb_id;
    g_httpd_run = true;

    THREAD_CFG_T cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stackDepth = 1024 * 4;
    cfg.priority   = THREAD_PRIO_3;
    cfg.thrdname   = "tapp_httpd";
    if (tal_thread_create_and_start(&g_httpd_thrd, NULL, NULL, httpd_thread, NULL, &cfg) != OPRT_OK) {
        g_httpd_run = false;
        tal_net_close(g_httpd_fd);
        g_httpd_fd = -1;
        return -1;
    }
    PR_NOTICE("[TappNet] HTTPD listening on port %d", (int)port);
    return 0;
}

void tapp_net_httpd_stop(void)
{
    g_httpd_run = false;
    if (g_httpd_fd >= 0) {
        int fd = g_httpd_fd;
        g_httpd_fd = -1;
        tal_net_close(fd);
    }
    for (int i = 0; i < MAX_HTTPD_REQS; i++) {
        if (g_httpd_reqs[i].used && g_httpd_reqs[i].client_fd >= 0) {
            tal_net_close(g_httpd_reqs[i].client_fd);
        }
        memset(&g_httpd_reqs[i], 0, sizeof(g_httpd_reqs[i]));
    }
}

int32_t tapp_net_httpd_read_path(int32_t req_id, char *out, uint32_t max_len)
{
    int idx = req_id - 1;
    if (idx < 0 || idx >= MAX_HTTPD_REQS || !g_httpd_reqs[idx].used || !out || max_len == 0) return -1;
    size_t n = strlen(g_httpd_reqs[idx].path);
    if (n >= max_len) n = max_len - 1;
    memcpy(out, g_httpd_reqs[idx].path, n);
    out[n] = '\0';
    return (int32_t)n;
}

int32_t tapp_net_httpd_read_body(int32_t req_id, char *out, uint32_t max_len)
{
    int idx = req_id - 1;
    if (idx < 0 || idx >= MAX_HTTPD_REQS || !g_httpd_reqs[idx].used || !out || max_len == 0) return -1;
    uint32_t n = (uint32_t)g_httpd_reqs[idx].body_len;
    if (n >= max_len) n = max_len - 1;
    memcpy(out, g_httpd_reqs[idx].body, n);
    out[n] = '\0';
    return (int32_t)n;
}

int32_t tapp_net_httpd_respond(int32_t req_id, int32_t status, const char *ctype,
                               const void *body, uint32_t body_len)
{
    int idx = req_id - 1;
    if (idx < 0 || idx >= MAX_HTTPD_REQS || !g_httpd_reqs[idx].used) return -1;
    int cfd = g_httpd_reqs[idx].client_fd;
    if (cfd >= 0) {
        char hdr[256];
        int hlen = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 %d OK\r\nContent-Type: %s\r\nContent-Length: %u\r\nConnection: close\r\n\r\n",
            (int)status, ctype ? ctype : "text/plain", (unsigned)body_len);
        tal_net_send(cfd, hdr, (uint32_t)hlen);
        if (body && body_len > 0) tal_net_send(cfd, body, body_len);
        tal_net_close(cfd);
    }
    memset(&g_httpd_reqs[idx], 0, sizeof(g_httpd_reqs[idx]));
    return 0;
}

/* ============================================================================
 * 2. Async HTTP Client (sys_net.http_get / http_read)
 * ========================================================================== */
typedef struct {
    bool    used;
    int32_t cb_id;
    char    url[192];
    char   *body;
    int32_t body_len;
} http_cli_slot_t;

static http_cli_slot_t g_http_cli[MAX_HTTP_REQS];

typedef struct {
    int32_t cb_id, req_id, status, body_len;
} net_async_t;

static void net_async_cb(void *ud)
{
    net_async_t *a = (net_async_t *)ud;
    if (!a) return;
    tapp_runtime_dispatch_net_evt(a->cb_id, a->req_id, a->status, a->body_len);
    tal_free(a);
}

static void http_get_thread(void *arg)
{
    int idx = (int)(intptr_t)arg;
    http_cli_slot_t *s = &g_http_cli[idx];
    int32_t status = -1, blen = 0;

    char host[96] = {0}, path[128] = "/";
    int port = 80;
    const char *p = s->url;
    if (strncmp(p, "http://", 7) == 0) p += 7;
    const char *slash = strchr(p, '/');
    size_t hlen = slash ? (size_t)(slash - p) : strlen(p);
    if (hlen >= sizeof(host)) hlen = sizeof(host) - 1;
    memcpy(host, p, hlen);
    host[hlen] = '\0';
    if (slash) snprintf(path, sizeof(path), "%s", slash);
    char *colon = strchr(host, ':');
    if (colon) { *colon = '\0'; port = atoi(colon + 1); }

    TUYA_IP_ADDR_T ip = 0;
    if (resolve_host(host, &ip)) {
        int fd = tal_net_socket_create(PROTOCOL_TCP);
        if (fd >= 0) {
            tal_net_set_timeout(fd, 4000, TRANS_RECV);
            if (tal_net_connect(fd, ip, (uint16_t)port) == 0) {
                char req[320];
                int rlen = snprintf(req, sizeof(req),
                    "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host);
                tal_net_send(fd, req, (uint32_t)rlen);
                char *buf = (char *)tal_psram_malloc(4096);
                if (buf) {
                    int tot = 0, r;
                    while (tot < 4095 && (r = tal_net_recv(fd, buf + tot, (uint32_t)(4095 - tot))) > 0) {
                        tot += r;
                    }
                    buf[tot] = '\0';
                    if (strncmp(buf, "HTTP/", 5) == 0) {
                        char *sp = strchr(buf, ' ');
                        if (sp) status = atoi(sp + 1);
                    }
                    char *bd = strstr(buf, "\r\n\r\n");
                    if (bd) {
                        bd += 4;
                        blen = (int32_t)(tot - (bd - buf));
                        if (s->body) tal_psram_free(s->body);
                        s->body = (char *)tal_psram_malloc((size_t)blen + 1);
                        if (s->body) {
                            memcpy(s->body, bd, (size_t)blen);
                            s->body[blen] = '\0';
                            s->body_len = blen;
                        }
                    }
                    tal_psram_free(buf);
                }
            }
            tal_net_close(fd);
        }
    }

    net_async_t *ev = (net_async_t *)tal_malloc(sizeof(net_async_t));
    if (ev) {
        ev->cb_id = s->cb_id; ev->req_id = idx + 1; ev->status = status; ev->body_len = blen;
        lv_vendor_disp_lock();
        lv_async_call(net_async_cb, ev);
        lv_vendor_disp_unlock();
    }
    tal_thread_delete(NULL);
}

int32_t tapp_net_http_get(const char *url, int32_t cb_id)
{
    if (!url) return -1;
    int slot = -1;
    for (int i = 0; i < MAX_HTTP_REQS; i++) {
        if (!g_http_cli[i].used) { slot = i; break; }
    }
    if (slot < 0) slot = 0;
    if (g_http_cli[slot].body) { tal_psram_free(g_http_cli[slot].body); g_http_cli[slot].body = NULL; }
    g_http_cli[slot].used = true;
    g_http_cli[slot].cb_id = cb_id;
    g_http_cli[slot].body_len = 0;
    snprintf(g_http_cli[slot].url, sizeof(g_http_cli[slot].url), "%s", url);

    THREAD_HANDLE th = NULL;
    THREAD_CFG_T cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stackDepth = 1024 * 4;
    cfg.priority   = THREAD_PRIO_3;
    cfg.thrdname   = "tapp_httpc";
    if (tal_thread_create_and_start(&th, NULL, NULL, http_get_thread, (void *)(intptr_t)slot, &cfg) != OPRT_OK) {
        g_http_cli[slot].used = false;
        return -1;
    }
    return slot + 1;
}

int32_t tapp_net_http_read(int32_t req_id, char *out, uint32_t max_len)
{
    int idx = req_id - 1;
    if (idx < 0 || idx >= MAX_HTTP_REQS || !g_http_cli[idx].used || !g_http_cli[idx].body || !out || max_len == 0) return -1;
    uint32_t n = (uint32_t)g_http_cli[idx].body_len;
    if (n >= max_len) n = max_len - 1;
    memcpy(out, g_http_cli[idx].body, n);
    out[n] = '\0';
    return (int32_t)n;
}

/* ============================================================================
 * 3. Async Raw TCP Client (sys_tcp)
 * ========================================================================== */
typedef struct {
    bool    used;
    volatile bool open;
    int     fd;
    int32_t cb_id;
    char    host[96];
    int32_t port;
    uint8_t rx_buf[1024];
    int32_t rx_len;
} tcp_slot_t;

static tcp_slot_t g_tcp[MAX_TCP_SOCKS];

typedef struct {
    int32_t cb_id, sock_id, evt_type, arg;
} tcp_async_t;

static void tcp_async_cb(void *ud)
{
    tcp_async_t *a = (tcp_async_t *)ud;
    if (!a) return;
    tapp_runtime_dispatch_tcp_evt(a->cb_id, a->sock_id, a->evt_type, a->arg);
    tal_free(a);
}

static void post_tcp_evt(int32_t cb_id, int32_t sock_id, int32_t evt, int32_t arg)
{
    tcp_async_t *ev = (tcp_async_t *)tal_malloc(sizeof(tcp_async_t));
    if (!ev) return;
    ev->cb_id = cb_id; ev->sock_id = sock_id; ev->evt_type = evt; ev->arg = arg;
    lv_vendor_disp_lock();
    lv_async_call(tcp_async_cb, ev);
    lv_vendor_disp_unlock();
}

static void tcp_client_thread(void *arg)
{
    int idx = (int)(intptr_t)arg;
    tcp_slot_t *s = &g_tcp[idx];
    TUYA_IP_ADDR_T ip = 0;
    if (!resolve_host(s->host, &ip)) {
        post_tcp_evt(s->cb_id, idx + 1, 4 /*ERROR*/, -1);
        s->used = false;
        tal_thread_delete(NULL);
        return;
    }
    int fd = tal_net_socket_create(PROTOCOL_TCP);
    if (fd < 0 || tal_net_connect(fd, ip, (uint16_t)s->port) < 0) {
        if (fd >= 0) tal_net_close(fd);
        post_tcp_evt(s->cb_id, idx + 1, 4 /*ERROR*/, -2);
        s->used = false;
        tal_thread_delete(NULL);
        return;
    }
    s->fd = fd;
    s->open = true;
    tal_net_set_timeout(fd, 250, TRANS_RECV);
    post_tcp_evt(s->cb_id, idx + 1, 1 /*CONNECTED*/, 0);

    uint8_t tmp[512];
    while (s->open && s->fd >= 0) {
        int r = tal_net_recv(s->fd, tmp, sizeof(tmp));
        if (r > 0) {
            int cp = r;
            if (cp > (int)sizeof(s->rx_buf)) cp = (int)sizeof(s->rx_buf);
            memcpy(s->rx_buf, tmp, (size_t)cp);
            s->rx_len = cp;
            post_tcp_evt(s->cb_id, idx + 1, 2 /*DATA*/, cp);
        } else if (r == 0) {
            break;
        }
    }
    if (s->fd >= 0) { tal_net_close(s->fd); s->fd = -1; }
    s->open = false;
    post_tcp_evt(s->cb_id, idx + 1, 3 /*CLOSED*/, 0);
    s->used = false;
    tal_thread_delete(NULL);
}

int32_t tapp_net_tcp_connect(const char *host, int32_t port, int32_t cb_id)
{
    if (!host || port <= 0) return -1;
    int slot = -1;
    for (int i = 0; i < MAX_TCP_SOCKS; i++) {
        if (!g_tcp[i].used) { slot = i; break; }
    }
    if (slot < 0) return -1;
    memset(&g_tcp[slot], 0, sizeof(g_tcp[slot]));
    g_tcp[slot].used = true;
    g_tcp[slot].fd = -1;
    g_tcp[slot].cb_id = cb_id;
    g_tcp[slot].port = port;
    snprintf(g_tcp[slot].host, sizeof(g_tcp[slot].host), "%s", host);

    THREAD_HANDLE th = NULL;
    THREAD_CFG_T cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stackDepth = 1024 * 4;
    cfg.priority   = THREAD_PRIO_3;
    cfg.thrdname   = "tapp_tcp";
    if (tal_thread_create_and_start(&th, NULL, NULL, tcp_client_thread, (void *)(intptr_t)slot, &cfg) != OPRT_OK) {
        g_tcp[slot].used = false;
        return -1;
    }
    return slot + 1;
}

int32_t tapp_net_tcp_send(int32_t sock_id, const void *buf, uint32_t len)
{
    int idx = sock_id - 1;
    if (idx < 0 || idx >= MAX_TCP_SOCKS || !g_tcp[idx].open || g_tcp[idx].fd < 0) return -1;
    return tal_net_send(g_tcp[idx].fd, buf, len);
}

int32_t tapp_net_tcp_recv(int32_t sock_id, void *out, uint32_t max_len)
{
    int idx = sock_id - 1;
    if (idx < 0 || idx >= MAX_TCP_SOCKS || !g_tcp[idx].used || !out || max_len == 0) return 0;
    uint32_t n = (uint32_t)g_tcp[idx].rx_len;
    if (n > max_len) n = max_len;
    if (n > 0) memcpy(out, g_tcp[idx].rx_buf, n);
    g_tcp[idx].rx_len = 0;
    return (int32_t)n;
}

void tapp_net_tcp_close(int32_t sock_id)
{
    int idx = sock_id - 1;
    if (idx < 0 || idx >= MAX_TCP_SOCKS || !g_tcp[idx].used) return;
    g_tcp[idx].open = false;
    if (g_tcp[idx].fd >= 0) {
        int fd = g_tcp[idx].fd;
        g_tcp[idx].fd = -1;
        tal_net_close(fd);
    }
}

/* ---- TCP Server (sys_tcp.listen / stop_listen) ---- */
static volatile bool g_tcp_srv_run = false;
static int           g_tcp_srv_fd  = -1;
static int32_t       g_tcp_srv_cb  = -1;

static void tcp_accepted_reader_thread(void *arg)
{
    int idx = (int)(intptr_t)arg;
    tcp_slot_t *s = &g_tcp[idx];
    tal_net_set_timeout(s->fd, 250, TRANS_RECV);
    post_tcp_evt(s->cb_id, idx + 1, 5 /*ACCEPTED*/, 0);

    uint8_t tmp[512];
    while (s->open && s->fd >= 0) {
        int r = tal_net_recv(s->fd, tmp, sizeof(tmp));
        if (r > 0) {
            int cp = r;
            if (cp > (int)sizeof(s->rx_buf)) cp = (int)sizeof(s->rx_buf);
            memcpy(s->rx_buf, tmp, (size_t)cp);
            s->rx_len = cp;
            post_tcp_evt(s->cb_id, idx + 1, 2 /*DATA*/, cp);
        } else if (r == 0) {
            break;
        }
    }
    if (s->fd >= 0) { tal_net_close(s->fd); s->fd = -1; }
    s->open = false;
    post_tcp_evt(s->cb_id, idx + 1, 3 /*CLOSED*/, 0);
    s->used = false;
    tal_thread_delete(NULL);
}

static void tcp_accept_thread(void *arg)
{
    (void)arg;
    while (g_tcp_srv_run && g_tcp_srv_fd >= 0) {
        TUYA_IP_ADDR_T cip = 0;
        uint16_t cport = 0;
        int cfd = tal_net_accept(g_tcp_srv_fd, &cip, &cport);
        if (cfd < 0) {
            if (!g_tcp_srv_run) break;
            tal_system_sleep(20);
            continue;
        }
        int slot = -1;
        for (int i = 0; i < MAX_TCP_SOCKS; i++) {
            if (!g_tcp[i].used) { slot = i; break; }
        }
        if (slot < 0) {
            tal_net_close(cfd);
            continue;
        }
        memset(&g_tcp[slot], 0, sizeof(g_tcp[slot]));
        g_tcp[slot].used  = true;
        g_tcp[slot].open  = true;
        g_tcp[slot].fd    = cfd;
        g_tcp[slot].cb_id = g_tcp_srv_cb;

        THREAD_HANDLE th = NULL;
        THREAD_CFG_T cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.stackDepth = 1024 * 4;
        cfg.priority   = THREAD_PRIO_3;
        cfg.thrdname   = "tapp_tcp_cli";
        if (tal_thread_create_and_start(&th, NULL, NULL, tcp_accepted_reader_thread,
                                        (void *)(intptr_t)slot, &cfg) != OPRT_OK) {
            tal_net_close(cfd);
            g_tcp[slot].open = false;
            g_tcp[slot].used = false;
            g_tcp[slot].fd   = -1;
        }
    }
    if (g_tcp_srv_fd >= 0) {
        int fd = g_tcp_srv_fd;
        g_tcp_srv_fd = -1;
        tal_net_close(fd);
    }
    tal_thread_delete(NULL);
}

void tapp_net_tcp_stop_listen(void)
{
    g_tcp_srv_run = false;
    if (g_tcp_srv_fd >= 0) {
        int fd = g_tcp_srv_fd;
        g_tcp_srv_fd = -1;
        tal_net_close(fd);
    }
}

int32_t tapp_net_tcp_listen(int32_t port, int32_t cb_id)
{
    tapp_net_tcp_stop_listen();
    if (port <= 0 || port > 65500) return -1;

    int fd = -1;
    int32_t bound_port = -1;
    for (int32_t p = port; p < port + 16; p++) {
        fd = tal_net_socket_create(PROTOCOL_TCP);
        if (fd < 0) continue;
        tal_net_set_reuse(fd);
        if (tal_net_bind(fd, TY_IPADDR_ANY, (uint16_t)p) == 0 && tal_net_listen(fd, 4) == 0) {
            bound_port = p;
            break;
        }
        tal_net_close(fd);
        fd = -1;
    }
    if (fd < 0 || bound_port < 0) {
        PR_ERR("[TappNet] tcp listen port %d failed", (int)port);
        return -1;
    }

    tal_net_set_timeout(fd, 300, TRANS_RECV);
    g_tcp_srv_fd  = fd;
    g_tcp_srv_cb  = cb_id;
    g_tcp_srv_run = true;

    THREAD_HANDLE th = NULL;
    THREAD_CFG_T cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stackDepth = 1024 * 4;
    cfg.priority   = THREAD_PRIO_3;
    cfg.thrdname   = "tapp_tcp_srv";
    if (tal_thread_create_and_start(&th, NULL, NULL, tcp_accept_thread, NULL, &cfg) != OPRT_OK) {
        g_tcp_srv_run = false;
        tal_net_close(g_tcp_srv_fd);
        g_tcp_srv_fd = -1;
        return -1;
    }
    PR_NOTICE("[TappNet] TCP listening on port %d", (int)bound_port);
    return bound_port;
}

/* ============================================================================
 * 3b. LAN Room Discovery via UDP Broadcast (sys_lan)
 *     Protocol: TAPP_ROOM|<uid>|<room_name>|<port>|<meta> on UDP 19888
 * ========================================================================== */
#define LAN_DISC_PORT 19888
#define MAX_LAN_PEERS 8
#define PEER_TTL_MS   4000u

typedef struct {
    bool     used;
    uint32_t uid;
    char     room_name[64];
    char     ip[48];
    int32_t  tcp_port;
    char     meta[96];
    uint32_t last_seen_ms;
} lan_peer_t;

static uint32_t      g_lan_uid = 0;
static volatile bool g_lan_adv_run = false;
static char          g_lan_adv_room[64];
static int32_t       g_lan_adv_port = 0;
static char          g_lan_adv_meta[96];

static volatile bool g_lan_scan_run = false;
static int           g_lan_scan_fd  = -1;
static int32_t       g_lan_scan_cb  = -1;
static lan_peer_t    g_lan_peers[MAX_LAN_PEERS];

typedef struct {
    int32_t cb_id;
    int32_t count;
} lan_async_t;

static void lan_async_cb(void *ud)
{
    lan_async_t *a = (lan_async_t *)ud;
    if (!a) return;
    tapp_runtime_dispatch_lan_evt(a->cb_id, a->count);
    tal_free(a);
}

static void post_lan_evt(int32_t cb_id, int32_t count)
{
    lan_async_t *ev = (lan_async_t *)tal_malloc(sizeof(lan_async_t));
    if (!ev) return;
    ev->cb_id = cb_id;
    ev->count = count;
    lv_vendor_disp_lock();
    lv_async_call(lan_async_cb, ev);
    lv_vendor_disp_unlock();
}

static void lan_ensure_uid(void)
{
    if (g_lan_uid == 0) {
        g_lan_uid = ((uint32_t)tal_system_get_tick_count() * 2654435761u) ^ 0x5A3C9E17u;
        if (g_lan_uid == 0) g_lan_uid = 1;
    }
}

static int lan_prune_and_count(uint32_t now_ms)
{
    int count = 0;
    for (int i = 0; i < MAX_LAN_PEERS; i++) {
        if (g_lan_peers[i].used && (now_ms - g_lan_peers[i].last_seen_ms) > PEER_TTL_MS) {
            g_lan_peers[i].used = false;
        }
        if (g_lan_peers[i].used) count++;
    }
    return count;
}

static void lan_adv_thread(void *arg)
{
    (void)arg;
    int fd = tal_net_socket_create(PROTOCOL_UDP);
    if (fd < 0) {
        tal_thread_delete(NULL);
        return;
    }
    tal_net_set_broadcast(fd);

    char pkt[256];
    while (g_lan_adv_run) {
        int plen = snprintf(pkt, sizeof(pkt), "TAPP_ROOM|%u|%s|%d|%s",
                            (unsigned)g_lan_uid, g_lan_adv_room, (int)g_lan_adv_port, g_lan_adv_meta);
        if (plen > 0) {
            tal_net_send_to(fd, pkt, (uint32_t)plen, TY_IPADDR_BROADCAST, LAN_DISC_PORT);
        }
        tal_system_sleep(500);
    }
    tal_net_close(fd);
    tal_thread_delete(NULL);
}

int32_t tapp_net_lan_adv_start(const char *room_name, int32_t tcp_port, const char *meta)
{
    if (!room_name || !room_name[0] || tcp_port <= 0 || tcp_port > 65535) return -1;
    lan_ensure_uid();
    snprintf(g_lan_adv_room, sizeof(g_lan_adv_room), "%s", room_name);
    g_lan_adv_port = tcp_port;
    snprintf(g_lan_adv_meta, sizeof(g_lan_adv_meta), "%s", meta ? meta : "");

    if (!g_lan_adv_run) {
        g_lan_adv_run = true;
        THREAD_HANDLE th = NULL;
        THREAD_CFG_T cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.stackDepth = 1024 * 3;
        cfg.priority   = THREAD_PRIO_3;
        cfg.thrdname   = "tapp_lan_adv";
        if (tal_thread_create_and_start(&th, NULL, NULL, lan_adv_thread, NULL, &cfg) != OPRT_OK) {
            g_lan_adv_run = false;
            return -1;
        }
    }
    return 0;
}

void tapp_net_lan_adv_stop(void)
{
    g_lan_adv_run = false;
}

static void lan_scan_thread(void *arg)
{
    (void)arg;
    char buf[300];
    while (g_lan_scan_run && g_lan_scan_fd >= 0) {
        TUYA_IP_ADDR_T from_ip = 0;
        uint16_t from_port = 0;
        int n = tal_net_recvfrom(g_lan_scan_fd, buf, sizeof(buf) - 1, &from_ip, &from_port);
        if (n <= 0) {
            if (!g_lan_scan_run) break;
            continue;
        }
        buf[n] = '\0';
        if (strncmp(buf, "TAPP_ROOM|", 10) != 0) continue;

        char *p1 = buf + 10;
        char *p2 = strchr(p1, '|'); if (!p2) continue; *p2++ = '\0';
        char *p3 = strchr(p2, '|'); if (!p3) continue; *p3++ = '\0';
        char *p4 = strchr(p3, '|'); if (!p4) continue; *p4++ = '\0';

        uint32_t uid = (uint32_t)strtoul(p1, NULL, 10);
        int32_t port = (int32_t)atoi(p3);
        if (uid == g_lan_uid || port <= 0 || port > 65535) continue;

        const char *ip_s = tal_net_addr2str(from_ip);
        uint32_t now_ms = (uint32_t)tal_system_get_tick_count();

        int slot = -1;
        for (int i = 0; i < MAX_LAN_PEERS; i++) {
            if (g_lan_peers[i].used && g_lan_peers[i].uid == uid) { slot = i; break; }
            if (!g_lan_peers[i].used && slot < 0) slot = i;
        }
        if (slot >= 0) {
            g_lan_peers[slot].used = true;
            g_lan_peers[slot].uid  = uid;
            snprintf(g_lan_peers[slot].room_name, sizeof(g_lan_peers[slot].room_name), "%s", p2);
            snprintf(g_lan_peers[slot].ip, sizeof(g_lan_peers[slot].ip), "%s", ip_s ? ip_s : "0.0.0.0");
            g_lan_peers[slot].tcp_port = port;
            snprintf(g_lan_peers[slot].meta, sizeof(g_lan_peers[slot].meta), "%s", p4);
            g_lan_peers[slot].last_seen_ms = now_ms;
        }
        int count = lan_prune_and_count(now_ms);
        post_lan_evt(g_lan_scan_cb, count);
    }
    if (g_lan_scan_fd >= 0) {
        int fd = g_lan_scan_fd;
        g_lan_scan_fd = -1;
        tal_net_close(fd);
    }
    tal_thread_delete(NULL);
}

void tapp_net_lan_scan_stop(void)
{
    g_lan_scan_run = false;
    if (g_lan_scan_fd >= 0) {
        int fd = g_lan_scan_fd;
        g_lan_scan_fd = -1;
        tal_net_close(fd);
    }
}

int32_t tapp_net_lan_scan_start(int32_t cb_id)
{
    tapp_net_lan_scan_stop();
    lan_ensure_uid();
    memset(g_lan_peers, 0, sizeof(g_lan_peers));

    int fd = tal_net_socket_create(PROTOCOL_UDP);
    if (fd < 0) return -1;
    tal_net_set_reuse(fd);
    if (tal_net_bind(fd, TY_IPADDR_ANY, LAN_DISC_PORT) < 0) {
        tal_net_close(fd);
        return -1;
    }
    tal_net_set_timeout(fd, 500, TRANS_RECV);

    g_lan_scan_fd  = fd;
    g_lan_scan_cb  = cb_id;
    g_lan_scan_run = true;

    THREAD_HANDLE th = NULL;
    THREAD_CFG_T cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stackDepth = 1024 * 4;
    cfg.priority   = THREAD_PRIO_3;
    cfg.thrdname   = "tapp_lan_scan";
    if (tal_thread_create_and_start(&th, NULL, NULL, lan_scan_thread, NULL, &cfg) != OPRT_OK) {
        g_lan_scan_run = false;
        tal_net_close(g_lan_scan_fd);
        g_lan_scan_fd = -1;
        return -1;
    }
    return 0;
}

int32_t tapp_net_lan_get_peer(int32_t idx, char *out, uint32_t max_len)
{
    if (!out || max_len == 0 || idx < 0) return -1;
    lan_prune_and_count((uint32_t)tal_system_get_tick_count());
    int seen = 0;
    for (int i = 0; i < MAX_LAN_PEERS; i++) {
        if (!g_lan_peers[i].used) continue;
        if (seen == idx) {
            return snprintf(out, max_len, "%s|%s|%d|%s",
                            g_lan_peers[i].room_name, g_lan_peers[i].ip,
                            (int)g_lan_peers[i].tcp_port, g_lan_peers[i].meta);
        }
        seen++;
    }
    return -1;
}

void tapp_net_on_app_stop(void)
{
    tapp_net_lan_adv_stop();
    tapp_net_lan_scan_stop();
    tapp_net_tcp_stop_listen();
    tapp_net_httpd_stop();
    for (int i = 0; i < MAX_TCP_SOCKS; i++) tapp_net_tcp_close(i + 1);
    for (int i = 0; i < MAX_HTTP_REQS; i++) {
        if (g_http_cli[i].body) { tal_psram_free(g_http_cli[i].body); g_http_cli[i].body = NULL; }
        g_http_cli[i].used = false;
    }
}

/* ============================================================================
 * 4. Automatic SNTP Time Calibration (UTC+8 Beijing Time)
 * ========================================================================== */
static volatile bool g_time_synced  = false;
static volatile bool g_time_syncing = false;
static uint32_t      g_local_epoch0 = 0;
static uint32_t      g_tick_sec0    = 0;

static void ntp_sync_thread(void *arg)
{
    (void)arg;
    static const char *hosts[3] = { "ntp.aliyun.com", "cn.pool.ntp.org", "time.cloudflare.com" };
    uint8_t pkt[48];
    uint8_t rx[48];

    for (int i = 0; i < 3 && !g_time_synced; i++) {
        TUYA_IP_ADDR_T ip = 0;
        if (!resolve_host(hosts[i], &ip)) continue;

        int fd = tal_net_socket_create(PROTOCOL_UDP);
        if (fd < 0) continue;
        tal_net_set_timeout(fd, 2500, TRANS_RECV);

        memset(pkt, 0, sizeof(pkt));
        pkt[0] = 0x1B; /* LI=0, VN=3, Mode=3 (Client) */
        if (tal_net_send_to(fd, pkt, sizeof(pkt), ip, 123) == sizeof(pkt)) {
            TUYA_IP_ADDR_T rip = 0;
            uint16_t rport = 0;
            int r = tal_net_recvfrom(fd, rx, sizeof(rx), &rip, &rport);
            if (r >= 48) {
                uint32_t ntp_sec = ((uint32_t)rx[40] << 24) |
                                   ((uint32_t)rx[41] << 16) |
                                   ((uint32_t)rx[42] << 8)  |
                                   ((uint32_t)rx[43]);
                if (ntp_sec > 2208988800UL) {
                    uint32_t unix_sec = ntp_sec - 2208988800UL;
                    g_local_epoch0 = unix_sec + 8u * 3600u; /* UTC+8 */
                    g_tick_sec0    = (uint32_t)(tal_system_get_tick_count() / 1000u);
                    g_time_synced  = true;
                    PR_NOTICE("[TappNTP] Time synced from %s (unix=%u)", hosts[i], (unsigned)unix_sec);
                }
            }
        }
        tal_net_close(fd);
    }

    g_time_syncing = false;
    tal_thread_delete(NULL);
}

void tapp_time_try_sync_async(void)
{
    if (g_time_synced || g_time_syncing) return;
    g_time_syncing = true;
    THREAD_HANDLE th = NULL;
    THREAD_CFG_T cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stackDepth = 1024 * 3;
    cfg.priority   = THREAD_PRIO_3;
    cfg.thrdname   = "tapp_ntp";
    if (tal_thread_create_and_start(&th, NULL, NULL, ntp_sync_thread, NULL, &cfg) != OPRT_OK) {
        g_time_syncing = false;
    }
}

bool tapp_time_is_synced(void) { return g_time_synced; }

void tapp_time_get_hms(uint32_t *hr, uint32_t *min, uint32_t *sec)
{
    uint32_t now_s = (uint32_t)(tal_system_get_tick_count() / 1000u);
    if (g_time_synced) {
        uint32_t cur = g_local_epoch0 + (now_s - g_tick_sec0);
        if (sec) *sec = cur % 60u;
        if (min) *min = (cur / 60u) % 60u;
        if (hr)  *hr  = (cur / 3600u) % 24u;
    } else {
        if (sec) *sec = now_s % 60u;
        if (min) *min = (now_s / 60u) % 60u;
        if (hr)  *hr  = (12u + (now_s / 3600u)) % 24u;
    }
}

bool tapp_time_get_date(int *year, int *month, int *day, int *wday)
{
    if (!g_time_synced) return false;
    uint32_t now_s = (uint32_t)(tal_system_get_tick_count() / 1000u);
    uint32_t cur = g_local_epoch0 + (now_s - g_tick_sec0);
    int64_t z = (int64_t)(cur / 86400u);
    if (wday) *wday = (int)((z + 4) % 7); /* 0=SUN .. 6=SAT */
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp = (5 * doy + 2) / 153;
    uint32_t d = doy - (153 * mp + 2) / 5 + 1;
    uint32_t m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2);
    if (year)  *year  = (int)y;
    if (month) *month = (int)m;
    if (day)   *day   = (int)d;
    return true;
}
