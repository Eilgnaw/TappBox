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

#define ASR_UDP_PORT    19001
#define ASR_TEXT_MAX    256

#define ASR_EVT_FINAL     3
#define ASR_EVT_CMD_MATCH 4

typedef struct {
    int32_t cb_id;
    int32_t evt_type;
    int32_t cmd_id;
    int32_t text_len;
} asr_ev_t;

static pthread_mutex_t g_asr_lock = PTHREAD_MUTEX_INITIALIZER;
static bool            g_asr_active = false;
static int32_t         g_asr_cb_id = -1;
static uint32_t        g_asr_session = 0;
static int             g_udp_fd = -1;
static char            g_last_text[ASR_TEXT_MAX] = {0};

static void asr_ev_main(void *user_data) {
    asr_ev_t *ev = (asr_ev_t *)user_data;
    int32_t cb_id = ev->cb_id;
    int32_t evt_type = ev->evt_type;
    int32_t cmd_id = ev->cmd_id;
    int32_t text_len = ev->text_len;
    free(ev);
    wasm_container_dispatch_asr_event(cb_id, evt_type, cmd_id, text_len);
}

static int32_t match_builtin_cmd(const char *txt) {
    if (!txt) return 0;
    if (strcasestr(txt, "feed") != NULL || strstr(txt, "喂鱼") != NULL) return 1;
    if (strcasestr(txt, "new") != NULL  || strstr(txt, "重来") != NULL) return 2;
    if (strcasestr(txt, "exit") != NULL || strstr(txt, "退出") != NULL) return 3;
    return 0;
}

void sys_asr_inject_text(const char *text) {
    if (!text || !text[0]) return;

    int32_t cb_id = -1;
    uint32_t sid = 0;
    int32_t len = 0;
    int32_t cmd_id = 0;

    pthread_mutex_lock(&g_asr_lock);
    if (!g_asr_active) {
        pthread_mutex_unlock(&g_asr_lock);
        return;
    }
    cb_id = g_asr_cb_id;
    sid = g_asr_session;

    /* Copy and strip trailing newline */
    snprintf(g_last_text, sizeof(g_last_text), "%s", text);
    size_t n = strlen(g_last_text);
    while (n > 0 && (g_last_text[n - 1] == '\n' || g_last_text[n - 1] == '\r')) {
        g_last_text[--n] = '\0';
    }
    len = (int32_t)n;
    cmd_id = match_builtin_cmd(g_last_text);
    pthread_mutex_unlock(&g_asr_lock);

    asr_ev_t *ev = (asr_ev_t *)malloc(sizeof(asr_ev_t));
    if (!ev) return;
    ev->cb_id = cb_id;
    ev->evt_type = (cmd_id > 0) ? ASR_EVT_CMD_MATCH : ASR_EVT_FINAL;
    ev->cmd_id = cmd_id;
    ev->text_len = len;
    bridge_post_event(asr_ev_main, ev, sid);
}

static void *asr_udp_thread(void *arg) {
    uint32_t my_session = (uint32_t)(uintptr_t)arg;
    char buf[ASR_TEXT_MAX];

    while (1) {
        int fd = -1;
        pthread_mutex_lock(&g_asr_lock);
        if (!g_asr_active || g_asr_session != my_session || g_udp_fd < 0) {
            pthread_mutex_unlock(&g_asr_lock);
            break;
        }
        fd = g_udp_fd;
        pthread_mutex_unlock(&g_asr_lock);

        ssize_t n = recv(fd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) break;
        buf[n] = '\0';
        sys_asr_inject_text(buf);
    }
    return NULL;
}

void sys_asr_init(void) {
    pthread_mutex_lock(&g_asr_lock);
    g_asr_active = false;
    g_asr_cb_id = -1;
    g_udp_fd = -1;
    g_last_text[0] = '\0';
    pthread_mutex_unlock(&g_asr_lock);
}

void sys_asr_cleanup(void) {
    pthread_mutex_lock(&g_asr_lock);
    g_asr_active = false;
    if (g_udp_fd >= 0) {
        shutdown(g_udp_fd, SHUT_RDWR);
        close(g_udp_fd);
        g_udp_fd = -1;
    }
    g_last_text[0] = '\0';
    pthread_mutex_unlock(&g_asr_lock);
}

static int32_t native_asr_start(wasm_exec_env_t env, int32_t cb_id) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_ASR)) {
        fprintf(stderr, "[sys_asr] Permission denied (add \"asr\" to manifest.json permissions)\n");
        return -1;
    }

    sys_asr_cleanup();

    uint32_t sid = wasm_container_get_session_id();
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd >= 0) {
        int opt = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(ASR_UDP_PORT);
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
            close(fd);
            fd = -1;
        }
    }

    pthread_mutex_lock(&g_asr_lock);
    g_asr_active = true;
    g_asr_cb_id = cb_id;
    g_asr_session = sid;
    g_udp_fd = fd;
    pthread_mutex_unlock(&g_asr_lock);

    if (fd >= 0) {
        pthread_t th;
        if (pthread_create(&th, NULL, asr_udp_thread, (void *)(uintptr_t)sid) == 0) {
            pthread_detach(th);
        }
        printf("[sys_asr] Listening (Press 'V' or send UDP to 127.0.0.1:%d)\n", ASR_UDP_PORT);
    }
    return 0;
}

static void native_asr_stop(wasm_exec_env_t env) {
    (void)env;
    sys_asr_cleanup();
}

static int32_t native_asr_read_text(wasm_exec_env_t env, void *out_buf, uint32_t max_len) {
    (void)env;
    if (!out_buf || max_len == 0) return -1;

    int32_t len = 0;
    pthread_mutex_lock(&g_asr_lock);
    size_t n = strlen(g_last_text);
    if (n >= max_len) n = max_len - 1;
    memcpy(out_buf, g_last_text, n);
    ((char *)out_buf)[n] = '\0';
    len = (int32_t)n;
    pthread_mutex_unlock(&g_asr_lock);
    return len;
}

static NativeSymbol g_sys_asr_natives[] = {
    { "start",     (void *)native_asr_start,     "(i)i",  NULL },
    { "stop",      (void *)native_asr_stop,      "()",    NULL },
    { "read_text", (void *)native_asr_read_text, "(*~)i", NULL },
};

NativeSymbol *sys_asr_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_asr_natives) / sizeof(g_sys_asr_natives[0]));
    return g_sys_asr_natives;
}
