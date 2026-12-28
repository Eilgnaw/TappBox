#include "bridge.h"
#include "wasm_container.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define LAN_DISC_PORT  19888
#define MAX_LAN_PEERS  8
#define PEER_TTL_SEC   4

typedef struct {
    bool     used;
    uint32_t uid;
    char     room_name[64];
    char     ip[64];
    int32_t  tcp_port;
    char     meta[96];
    time_t   last_seen;
} lan_peer_t;

typedef struct {
    int32_t cb_id;
    int32_t count;
} lan_ev_t;

static pthread_mutex_t g_lan_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t        g_my_uid = 0;

/* Advertiser state */
static bool     g_adv_running = false;
static uint32_t g_adv_session = 0;
static char     g_adv_room[64] = {0};
static int32_t  g_adv_port = 0;
static char     g_adv_meta[96] = {0};

/* Scanner state */
static bool       g_scan_running = false;
static uint32_t   g_scan_session = 0;
static int32_t    g_scan_cb_id = -1;
static int        g_scan_fd = -1;
static lan_peer_t g_peers[MAX_LAN_PEERS];

static void lan_ev_main(void *ud) {
    lan_ev_t *ev = (lan_ev_t *)ud;
    int32_t cb_id = ev->cb_id;
    int32_t count = ev->count;
    free(ev);
    wasm_container_dispatch_lan_event(cb_id, count);
}

static void post_lan_ev(uint32_t sid, int32_t cb_id, int32_t count) {
    lan_ev_t *ev = (lan_ev_t *)malloc(sizeof(lan_ev_t));
    if (!ev) return;
    ev->cb_id = cb_id;
    ev->count = count;
    bridge_post_event(lan_ev_main, ev, sid);
}

void sys_lan_init(void) {
    pthread_mutex_lock(&g_lan_lock);
    g_my_uid = ((uint32_t)getpid() * 2654435761u) ^ (uint32_t)time(NULL);
    if (g_my_uid == 0) g_my_uid = 1;
    g_adv_running = false;
    g_scan_running = false;
    g_scan_fd = -1;
    memset(g_peers, 0, sizeof(g_peers));
    pthread_mutex_unlock(&g_lan_lock);
}

void sys_lan_cleanup(void) {
    pthread_mutex_lock(&g_lan_lock);
    g_adv_running = false;
    g_scan_running = false;
    if (g_scan_fd >= 0) {
        shutdown(g_scan_fd, SHUT_RDWR);
        close(g_scan_fd);
        g_scan_fd = -1;
    }
    memset(g_peers, 0, sizeof(g_peers));
    pthread_mutex_unlock(&g_lan_lock);
}

static void *adv_thread(void *arg) {
    uint32_t my_sid = (uint32_t)(uintptr_t)arg;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return NULL;

    int bcast = 1;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &bcast, sizeof(bcast));

    struct sockaddr_in bcast_addr, lo_addr;
    memset(&bcast_addr, 0, sizeof(bcast_addr));
    bcast_addr.sin_family = AF_INET;
    bcast_addr.sin_port = htons(LAN_DISC_PORT);
    bcast_addr.sin_addr.s_addr = htonl(INADDR_BROADCAST);

    memset(&lo_addr, 0, sizeof(lo_addr));
    lo_addr.sin_family = AF_INET;
    lo_addr.sin_port = htons(LAN_DISC_PORT);
    lo_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    while (1) {
        char pkt[256];
        int plen = 0;

        pthread_mutex_lock(&g_lan_lock);
        if (!g_adv_running || g_adv_session != my_sid) {
            pthread_mutex_unlock(&g_lan_lock);
            break;
        }
        plen = snprintf(pkt, sizeof(pkt), "TAPP_ROOM|%u|%s|%d|%s",
                        g_my_uid, g_adv_room, g_adv_port, g_adv_meta);
        pthread_mutex_unlock(&g_lan_lock);

        if (plen > 0) {
            /* Send to both loopback (dual local simulators) and LAN broadcast (2 devices) */
            (void)sendto(fd, pkt, (size_t)plen, 0,
                         (struct sockaddr *)&lo_addr, sizeof(lo_addr));
            (void)sendto(fd, pkt, (size_t)plen, 0,
                         (struct sockaddr *)&bcast_addr, sizeof(bcast_addr));
        }
        usleep(500 * 1000);
    }

    close(fd);
    return NULL;
}

static int prune_and_count_peers_locked(time_t now) {
    int count = 0;
    for (int i = 0; i < MAX_LAN_PEERS; i++) {
        if (g_peers[i].used && (now - g_peers[i].last_seen) > PEER_TTL_SEC) {
            g_peers[i].used = false;
        }
        if (g_peers[i].used) count++;
    }
    return count;
}

static void *scan_thread(void *arg) {
    uint32_t my_sid = (uint32_t)(uintptr_t)arg;
    char buf[300];

    while (1) {
        int fd = -1;
        int32_t cb_id = -1;
        pthread_mutex_lock(&g_lan_lock);
        if (!g_scan_running || g_scan_session != my_sid || g_scan_fd < 0) {
            pthread_mutex_unlock(&g_lan_lock);
            break;
        }
        fd = g_scan_fd;
        cb_id = g_scan_cb_id;
        pthread_mutex_unlock(&g_lan_lock);

        struct sockaddr_in from;
        socklen_t flen = sizeof(from);
        ssize_t n = recvfrom(fd, buf, sizeof(buf) - 1, 0,
                             (struct sockaddr *)&from, &flen);
        if (n <= 0) break;
        buf[n] = '\0';

        if (strncmp(buf, "TAPP_ROOM|", 10) != 0) continue;

        /* Parse: TAPP_ROOM|<uid>|<room_name>|<port>|<meta> */
        char *p1 = buf + 10;
        char *p2 = strchr(p1, '|'); if (!p2) continue; *p2++ = '\0';
        char *p3 = strchr(p2, '|'); if (!p3) continue; *p3++ = '\0';
        char *p4 = strchr(p3, '|'); if (!p4) continue; *p4++ = '\0';

        uint32_t uid = (uint32_t)strtoul(p1, NULL, 10);
        int32_t port = (int32_t)atoi(p3);
        if (port <= 0 || port > 65535) continue;

        char ip_str[64] = "127.0.0.1";
        inet_ntop(AF_INET, &from.sin_addr, ip_str, sizeof(ip_str));

        time_t now = time(NULL);
        int count = 0;

        pthread_mutex_lock(&g_lan_lock);
        if (uid == g_my_uid) {
            pthread_mutex_unlock(&g_lan_lock);
            continue; /* Ignore our own beacon */
        }
        int slot = -1;
        for (int i = 0; i < MAX_LAN_PEERS; i++) {
            if (g_peers[i].used && g_peers[i].uid == uid) {
                slot = i;
                break;
            }
            if (!g_peers[i].used && slot < 0) slot = i;
        }
        if (slot >= 0) {
            g_peers[slot].used = true;
            g_peers[slot].uid = uid;
            snprintf(g_peers[slot].room_name, sizeof(g_peers[slot].room_name), "%s", p2);
            snprintf(g_peers[slot].ip, sizeof(g_peers[slot].ip), "%s", ip_str);
            g_peers[slot].tcp_port = port;
            snprintf(g_peers[slot].meta, sizeof(g_peers[slot].meta), "%s", p4);
            g_peers[slot].last_seen = now;
        }
        count = prune_and_count_peers_locked(now);
        pthread_mutex_unlock(&g_lan_lock);

        post_lan_ev(my_sid, cb_id, count);
    }

    return NULL;
}

static int32_t native_adv_start(wasm_exec_env_t env, const char *room_name,
                                int32_t tcp_port, const char *meta) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_LAN)) return -1;
    if (!room_name || !room_name[0] || tcp_port <= 0 || tcp_port > 65535) return -1;

    uint32_t sid = wasm_container_get_session_id();
    pthread_mutex_lock(&g_lan_lock);
    g_adv_running = true;
    g_adv_session = sid;
    snprintf(g_adv_room, sizeof(g_adv_room), "%s", room_name);
    g_adv_port = tcp_port;
    snprintf(g_adv_meta, sizeof(g_adv_meta), "%s", meta ? meta : "");
    pthread_mutex_unlock(&g_lan_lock);

    pthread_t th;
    if (pthread_create(&th, NULL, adv_thread, (void *)(uintptr_t)sid) != 0) {
        return -1;
    }
    pthread_detach(th);
    return 0;
}

static void native_adv_stop(wasm_exec_env_t env) {
    (void)env;
    pthread_mutex_lock(&g_lan_lock);
    g_adv_running = false;
    pthread_mutex_unlock(&g_lan_lock);
}

static int32_t native_scan_start(wasm_exec_env_t env, int32_t cb_id) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_LAN)) return -1;

    pthread_mutex_lock(&g_lan_lock);
    g_scan_running = false;
    if (g_scan_fd >= 0) {
        shutdown(g_scan_fd, SHUT_RDWR);
        close(g_scan_fd);
        g_scan_fd = -1;
    }
    memset(g_peers, 0, sizeof(g_peers));
    pthread_mutex_unlock(&g_lan_lock);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#ifdef SO_REUSEPORT
    setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &opt, sizeof(opt));
#endif

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(LAN_DISC_PORT);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }

    uint32_t sid = wasm_container_get_session_id();
    pthread_mutex_lock(&g_lan_lock);
    g_scan_running = true;
    g_scan_session = sid;
    g_scan_cb_id = cb_id;
    g_scan_fd = fd;
    pthread_mutex_unlock(&g_lan_lock);

    pthread_t th;
    if (pthread_create(&th, NULL, scan_thread, (void *)(uintptr_t)sid) != 0) {
        close(fd);
        return -1;
    }
    pthread_detach(th);
    return 0;
}

static void native_scan_stop(wasm_exec_env_t env) {
    (void)env;
    pthread_mutex_lock(&g_lan_lock);
    g_scan_running = false;
    if (g_scan_fd >= 0) {
        shutdown(g_scan_fd, SHUT_RDWR);
        close(g_scan_fd);
        g_scan_fd = -1;
    }
    pthread_mutex_unlock(&g_lan_lock);
}

static int32_t native_get_peer(wasm_exec_env_t env, int32_t idx, void *out_buf, uint32_t max_len) {
    (void)env;
    if (!out_buf || max_len == 0 || idx < 0) return -1;

    int32_t ret = -1;
    time_t now = time(NULL);
    pthread_mutex_lock(&g_lan_lock);
    prune_and_count_peers_locked(now);
    int seen = 0;
    for (int i = 0; i < MAX_LAN_PEERS; i++) {
        if (!g_peers[i].used) continue;
        if (seen == idx) {
            ret = snprintf((char *)out_buf, max_len, "%s|%s|%d|%s",
                           g_peers[i].room_name, g_peers[i].ip,
                           g_peers[i].tcp_port, g_peers[i].meta);
            break;
        }
        seen++;
    }
    pthread_mutex_unlock(&g_lan_lock);
    return ret;
}

static NativeSymbol g_sys_lan_natives[] = {
    { "advertise_start", (void *)native_adv_start,  "($i$)i", NULL },
    { "advertise_stop",  (void *)native_adv_stop,   "()",     NULL },
    { "scan_start",      (void *)native_scan_start, "(i)i",   NULL },
    { "scan_stop",       (void *)native_scan_stop,  "()",     NULL },
    { "get_peer",        (void *)native_get_peer,   "(i*~)i", NULL },
};

NativeSymbol *sys_lan_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_lan_natives) / sizeof(g_sys_lan_natives[0]));
    return g_sys_lan_natives;
}
