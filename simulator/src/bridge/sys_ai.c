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

#define AI_UDP_PORT 19002
#define AI_TEXT_MAX 512

#define AI_STATE_IDLE      0
#define AI_STATE_LISTENING 1
#define AI_STATE_THINKING  2
#define AI_STATE_SPEAKING  3

#define AI_EVT_STATE       1
#define AI_EVT_ASR         2
#define AI_EVT_REPLY_START 3
#define AI_EVT_REPLY_DELTA 4
#define AI_EVT_REPLY_END   5
#define AI_EVT_TTS_START   6
#define AI_EVT_TTS_STOP    7
#define AI_EVT_ERROR       8
#define AI_EVT_WAKEUP      10

#define AI_TEXT_ASR   0
#define AI_TEXT_REPLY 1
#define AI_TEXT_ERROR 2

#define AI_READY_WIFI  (1 << 0)
#define AI_READY_PID   (1 << 1)
#define AI_READY_MQTT  (1 << 2)
#define AI_READY_AGENT (1 << 3)

typedef struct {
    int32_t cb_id;
    int32_t evt;
    int32_t arg;
    int32_t text_len;
} ai_ev_t;

typedef struct {
    char     user_text[AI_TEXT_MAX];
    char     reply_text[AI_TEXT_MAX];
    int32_t  cb_id;
    uint32_t sid;
    uint32_t gen;
} ai_reply_job_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int32_t         g_cb_id = -1;
static int32_t         g_state = AI_STATE_IDLE;
static bool            g_listening = false;
static bool            g_kws_enabled = false;
static uint32_t        g_session = 0;
static uint32_t        g_gen = 0;
static int             g_udp_fd = -1;
static char            g_asr_text[AI_TEXT_MAX] = {0};
static char            g_reply_text[AI_TEXT_MAX] = {0};
static char            g_err_text[160] = {0};

static void ai_ev_main(void *ud) {
    ai_ev_t *ev = (ai_ev_t *)ud;
    int32_t cb = ev->cb_id, evt = ev->evt, arg = ev->arg, tl = ev->text_len;
    free(ev);
    wasm_container_dispatch_ai_event(cb, evt, arg, tl);
}

static void post_ai_ev(int32_t cb_id, int32_t evt, int32_t arg, int32_t text_len, uint32_t sid) {
    if (cb_id < 0) return;
    ai_ev_t *ev = (ai_ev_t *)malloc(sizeof(ai_ev_t));
    if (!ev) return;
    ev->cb_id = cb_id;
    ev->evt = evt;
    ev->arg = arg;
    ev->text_len = text_len;
    bridge_post_event(ai_ev_main, ev, sid);
}

static void set_state_locked(int32_t st, uint32_t sid) {
    g_state = st;
    if (g_cb_id >= 0) post_ai_ev(g_cb_id, AI_EVT_STATE, st, 0, sid);
}

static void make_mock_reply(const char *user, char *out, size_t out_sz) {
    if (strstr(user, "天气")) {
        snprintf(out, out_sz, "今天晴朗微风，温度约 24 度，适合出门散步。");
    } else if (strstr(user, "时间") || strstr(user, "几点")) {
        snprintf(out, out_sz, "现在是模拟器本地时间，祝你开发顺利！");
    } else if (strstr(user, "你好") || strstr(user, "介绍")) {
        snprintf(out, out_sz, "你好！我是运行在 TappBox 上的涂鸦语音助手模拟器。");
    } else {
        snprintf(out, out_sz, "收到：\"%.80s\"。已通过模拟器流式回复并播报。", user);
    }
}

static void *reply_worker(void *arg) {
    ai_reply_job_t *job = (ai_reply_job_t *)arg;
    usleep(220000); /* simulate cloud thinking latency */

    size_t total = strlen(job->reply_text);
    size_t pos = 0;
    bool first = true;

    while (pos < total) {
        pthread_mutex_lock(&g_lock);
        bool cancelled = (job->gen != g_gen);
        pthread_mutex_unlock(&g_lock);
        if (cancelled) { free(job); return NULL; }

        /* Advance by UTF-8 codepoint chunks (~6 chars per delta) */
        size_t step = 0;
        int chars = 0;
        while (pos + step < total && chars < 4) {
            unsigned char c = (unsigned char)job->reply_text[pos + step];
            if ((c & 0x80) == 0) step += 1;
            else if ((c & 0xE0) == 0xC0) step += 2;
            else if ((c & 0xF0) == 0xE0) step += 3;
            else step += 4;
            chars++;
        }
        if (pos + step > total) step = total - pos;
        pos += step;

        pthread_mutex_lock(&g_lock);
        if (job->gen != g_gen) { pthread_mutex_unlock(&g_lock); free(job); return NULL; }
        memcpy(g_reply_text, job->reply_text, pos);
        g_reply_text[pos] = '\0';
        pthread_mutex_unlock(&g_lock);

        post_ai_ev(job->cb_id, first ? AI_EVT_REPLY_START : AI_EVT_REPLY_DELTA, 0, (int32_t)pos, job->sid);
        first = false;
        usleep(90000);
    }

    pthread_mutex_lock(&g_lock);
    if (job->gen != g_gen) { pthread_mutex_unlock(&g_lock); free(job); return NULL; }
    set_state_locked(AI_STATE_SPEAKING, job->sid);
    pthread_mutex_unlock(&g_lock);

    post_ai_ev(job->cb_id, AI_EVT_REPLY_END, 0, (int32_t)total, job->sid);
    post_ai_ev(job->cb_id, AI_EVT_TTS_START, 0, 0, job->sid);

    /* Speak via macOS say (blocking inside this worker via polling) */
    if (sys_tts_speak_host(job->reply_text, -1) == 0) {
        usleep(120000);
        while (sys_tts_is_speaking_host()) {
            pthread_mutex_lock(&g_lock);
            bool cancelled = (job->gen != g_gen);
            pthread_mutex_unlock(&g_lock);
            if (cancelled) {
                sys_tts_cleanup();
                free(job);
                return NULL;
            }
            usleep(60000);
        }
    }

    pthread_mutex_lock(&g_lock);
    if (job->gen == g_gen) {
        set_state_locked(AI_STATE_IDLE, job->sid);
        post_ai_ev(job->cb_id, AI_EVT_TTS_STOP, 0, 0, job->sid);
    }
    pthread_mutex_unlock(&g_lock);

    free(job);
    return NULL;
}

static void start_turn(const char *user_text) {
    if (!user_text || !user_text[0]) return;
    ai_reply_job_t *job = (ai_reply_job_t *)calloc(1, sizeof(ai_reply_job_t));
    if (!job) return;
    snprintf(job->user_text, sizeof(job->user_text), "%s", user_text);
    make_mock_reply(user_text, job->reply_text, sizeof(job->reply_text));

    pthread_mutex_lock(&g_lock);
    g_gen++;
    g_listening = false;
    job->gen = g_gen;
    job->cb_id = g_cb_id;
    job->sid = g_session;
    snprintf(g_asr_text, sizeof(g_asr_text), "%s", user_text);
    g_reply_text[0] = '\0';
    int32_t ulen = (int32_t)strlen(g_asr_text);
    set_state_locked(AI_STATE_THINKING, g_session);
    post_ai_ev(g_cb_id, AI_EVT_ASR, 0, ulen, g_session);
    pthread_mutex_unlock(&g_lock);

    pthread_t th;
    if (pthread_create(&th, NULL, reply_worker, job) == 0) {
        pthread_detach(th);
    } else {
        free(job);
    }
}

void sys_ai_inject_text(const char *text) {
    if (!text || !text[0]) return;
    char clean[AI_TEXT_MAX];
    snprintf(clean, sizeof(clean), "%s", text);
    size_t n = strlen(clean);
    while (n > 0 && (clean[n - 1] == '\n' || clean[n - 1] == '\r')) clean[--n] = '\0';
    if (n == 0) return;

    pthread_mutex_lock(&g_lock);
    bool kws = g_kws_enabled;
    int32_t cb = g_cb_id;
    uint32_t sid = g_session;
    pthread_mutex_unlock(&g_lock);

    if (kws && (strcmp(clean, "你好涂鸦") == 0 || strcasecmp(clean, "wake") == 0)) {
        printf("[sys_ai] KWS wakeup: 你好涂鸦\n");
        post_ai_ev(cb, AI_EVT_WAKEUP, 1, 0, sid);
        return;
    }
    start_turn(clean);
}

static void *ai_udp_thread(void *arg) {
    uint32_t my_sid = (uint32_t)(uintptr_t)arg;
    char buf[AI_TEXT_MAX];
    while (1) {
        pthread_mutex_lock(&g_lock);
        int fd = (g_session == my_sid) ? g_udp_fd : -1;
        pthread_mutex_unlock(&g_lock);
        if (fd < 0) break;

        ssize_t n = recv(fd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) break;
        buf[n] = '\0';
        sys_ai_inject_text(buf);
    }
    return NULL;
}

void sys_ai_init_host(void) {
    pthread_mutex_lock(&g_lock);
    g_cb_id = -1;
    g_state = AI_STATE_IDLE;
    g_listening = false;
    g_kws_enabled = false;
    g_udp_fd = -1;
    g_asr_text[0] = '\0';
    g_reply_text[0] = '\0';
    g_err_text[0] = '\0';
    pthread_mutex_unlock(&g_lock);
}

void sys_ai_cleanup(void) {
    pthread_mutex_lock(&g_lock);
    g_gen++;
    g_listening = false;
    g_kws_enabled = false;
    g_cb_id = -1;
    g_state = AI_STATE_IDLE;
    int fd = g_udp_fd;
    g_udp_fd = -1;
    pthread_mutex_unlock(&g_lock);
    if (fd >= 0) {
        shutdown(fd, SHUT_RDWR);
        close(fd);
    }
    sys_tts_cleanup();
}

static int32_t native_ai_init(wasm_exec_env_t env, int32_t cb_id) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_AI)) {
        fprintf(stderr, "[sys_ai] Permission denied (add \"ai\" to manifest.json permissions)\n");
        return -1;
    }

    sys_ai_cleanup();
    uint32_t sid = wasm_container_get_session_id();
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd >= 0) {
        int opt = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(AI_UDP_PORT);
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
            close(fd);
            fd = -1;
        }
    }

    pthread_mutex_lock(&g_lock);
    g_cb_id = cb_id;
    g_session = sid;
    g_state = AI_STATE_IDLE;
    g_udp_fd = fd;
    pthread_mutex_unlock(&g_lock);

    if (fd >= 0) {
        pthread_t th;
        if (pthread_create(&th, NULL, ai_udp_thread, (void *)(uintptr_t)sid) == 0) {
            pthread_detach(th);
        }
        printf("[sys_ai] Ready (UDP inject: 127.0.0.1:%d, wake word: 你好涂鸦)\n", AI_UDP_PORT);
    }
    return 0;
}

static int32_t native_ai_get_state(wasm_exec_env_t env) {
    (void)env;
    pthread_mutex_lock(&g_lock);
    int32_t s = g_state;
    pthread_mutex_unlock(&g_lock);
    return s;
}

static int32_t native_ai_get_ready_mask(wasm_exec_env_t env) {
    (void)env;
    return AI_READY_WIFI | AI_READY_PID | AI_READY_MQTT | AI_READY_AGENT;
}

static int32_t native_ai_listen_start(wasm_exec_env_t env, int32_t mode) {
    (void)env;
    (void)mode;
    if (!wasm_container_has_permission(TAPP_PERM_AI)) return -1;
    sys_tts_cleanup();
    pthread_mutex_lock(&g_lock);
    g_gen++;
    g_listening = true;
    set_state_locked(AI_STATE_LISTENING, g_session);
    pthread_mutex_unlock(&g_lock);
    return 0;
}

static void native_ai_listen_stop(wasm_exec_env_t env) {
    (void)env;
    pthread_mutex_lock(&g_lock);
    bool was = g_listening;
    g_listening = false;
    pthread_mutex_unlock(&g_lock);
    if (was) {
        start_turn("你好，介绍一下你自己");
    }
}

static int32_t native_ai_send_text(wasm_exec_env_t env, const char *text) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_AI) || !text || !text[0]) return -1;
    start_turn(text);
    return 0;
}

static void native_ai_interrupt(wasm_exec_env_t env) {
    (void)env;
    pthread_mutex_lock(&g_lock);
    g_gen++;
    g_listening = false;
    set_state_locked(AI_STATE_IDLE, g_session);
    pthread_mutex_unlock(&g_lock);
    sys_tts_cleanup();
}

static int32_t native_ai_read_text(wasm_exec_env_t env, int32_t which, void *out, uint32_t max_len) {
    (void)env;
    if (!out || max_len == 0) return -1;
    pthread_mutex_lock(&g_lock);
    const char *src = "";
    if (which == AI_TEXT_ASR) src = g_asr_text;
    else if (which == AI_TEXT_REPLY) src = g_reply_text;
    else if (which == AI_TEXT_ERROR) src = g_err_text;
    size_t n = strlen(src);
    if (n >= max_len) n = max_len - 1;
    memcpy(out, src, n);
    ((char *)out)[n] = '\0';
    pthread_mutex_unlock(&g_lock);
    return (int32_t)n;
}

static int32_t native_ai_kws_enable(wasm_exec_env_t env, int32_t enable) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_AI)) return -1;
    pthread_mutex_lock(&g_lock);
    g_kws_enabled = (enable != 0);
    pthread_mutex_unlock(&g_lock);
    printf("[sys_ai] KWS (你好涂鸦) %s\n", enable ? "enabled" : "disabled");
    return 0;
}

static int32_t native_ai_set_continuous(wasm_exec_env_t env, int32_t enable) {
    (void)env;
    printf("[sys_ai] continuous mode %s\n", enable ? "ON" : "OFF");
    return 0;
}

static int32_t native_ai_register_tool(wasm_exec_env_t env, const char *name, const char *desc, int32_t cb_id) {
    (void)env;
    (void)desc;
    (void)cb_id;
    if (!name || !name[0]) return -1;
    printf("[sys_ai] registered tool: %s\n", name);
    return 0;
}

static int32_t native_ai_read_tool_args(wasm_exec_env_t env, void *out, uint32_t max_len) {
    (void)env;
    if (!out || max_len == 0) return -1;
    ((char *)out)[0] = '\0';
    return 0;
}

static NativeSymbol g_sys_ai_natives[] = {
    { "init",           (void *)native_ai_init,           "(i)i",   NULL },
    { "get_state",      (void *)native_ai_get_state,      "()i",    NULL },
    { "get_ready_mask", (void *)native_ai_get_ready_mask, "()i",    NULL },
    { "listen_start",   (void *)native_ai_listen_start,   "(i)i",   NULL },
    { "listen_stop",    (void *)native_ai_listen_stop,    "()",     NULL },
    { "send_text",      (void *)native_ai_send_text,      "($)i",   NULL },
    { "interrupt",      (void *)native_ai_interrupt,      "()",     NULL },
    { "read_text",      (void *)native_ai_read_text,      "(i*~)i", NULL },
    { "kws_enable",     (void *)native_ai_kws_enable,     "(i)i",   NULL },
    { "set_continuous", (void *)native_ai_set_continuous, "(i)i",   NULL },
    { "register_tool",  (void *)native_ai_register_tool,  "($$i)i", NULL },
    { "read_tool_args", (void *)native_ai_read_tool_args, "(*~)i",  NULL },
};

NativeSymbol *sys_ai_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_ai_natives) / sizeof(g_sys_ai_natives[0]));
    return g_sys_ai_natives;
}
