#include "bridge.h"
#include "wasm_container.h"

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define TTS_EVT_START 1
#define TTS_EVT_STOP  2
#define TTS_EVT_ERROR 3

typedef struct {
    int32_t cb_id;
    int32_t evt;
    int32_t arg;
} tts_ev_t;

typedef struct {
    char     text[512];
    int32_t  cb_id;
    uint32_t sid;
    uint32_t gen;
} tts_job_t;

static pthread_mutex_t g_tts_lock = PTHREAD_MUTEX_INITIALIZER;
static bool            g_speaking = false;
static pid_t           g_say_pid = -1;
static uint32_t        g_tts_gen = 0;

static void tts_ev_main(void *ud) {
    tts_ev_t *ev = (tts_ev_t *)ud;
    int32_t cb = ev->cb_id, evt = ev->evt, arg = ev->arg;
    free(ev);
    wasm_container_dispatch_tts_event(cb, evt, arg);
}

static void post_tts_ev(int32_t cb_id, int32_t evt, int32_t arg, uint32_t sid) {
    if (cb_id < 0) return;
    tts_ev_t *ev = (tts_ev_t *)malloc(sizeof(tts_ev_t));
    if (!ev) return;
    ev->cb_id = cb_id;
    ev->evt = evt;
    ev->arg = arg;
    bridge_post_event(tts_ev_main, ev, sid);
}

static void *tts_worker(void *arg) {
    tts_job_t *job = (tts_job_t *)arg;
    post_tts_ev(job->cb_id, TTS_EVT_START, 0, job->sid);

    pid_t pid = fork();
    if (pid == 0) {
        /* macOS built-in speech synthesizer (simulator mock for Tuya Cloud TTS) */
        char *argv[] = { "/usr/bin/say", job->text, NULL };
        execvp("/usr/bin/say", argv);
        _exit(127);
    } else if (pid > 0) {
        pthread_mutex_lock(&g_tts_lock);
        if (job->gen == g_tts_gen) {
            g_say_pid = pid;
        } else {
            kill(pid, SIGTERM);
        }
        pthread_mutex_unlock(&g_tts_lock);

        int status = 0;
        waitpid(pid, &status, 0);

        pthread_mutex_lock(&g_tts_lock);
        if (g_say_pid == pid) g_say_pid = -1;
        if (job->gen == g_tts_gen) g_speaking = false;
        pthread_mutex_unlock(&g_tts_lock);

        if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
            post_tts_ev(job->cb_id, TTS_EVT_ERROR, -1, job->sid);
        } else {
            post_tts_ev(job->cb_id, TTS_EVT_STOP, 0, job->sid);
        }
    } else {
        pthread_mutex_lock(&g_tts_lock);
        if (job->gen == g_tts_gen) g_speaking = false;
        pthread_mutex_unlock(&g_tts_lock);
        post_tts_ev(job->cb_id, TTS_EVT_ERROR, -1, job->sid);
    }

    free(job);
    return NULL;
}

void sys_tts_init(void) {
    pthread_mutex_lock(&g_tts_lock);
    g_speaking = false;
    g_say_pid = -1;
    g_tts_gen++;
    pthread_mutex_unlock(&g_tts_lock);
}

void sys_tts_cleanup(void) {
    pid_t pid = -1;
    pthread_mutex_lock(&g_tts_lock);
    g_tts_gen++;
    g_speaking = false;
    pid = g_say_pid;
    g_say_pid = -1;
    pthread_mutex_unlock(&g_tts_lock);
    if (pid > 0) {
        kill(pid, SIGTERM);
    }
}

int32_t sys_tts_speak_host(const char *text, int32_t cb_id) {
    if (!text || !text[0]) return -1;
    sys_tts_cleanup();

    tts_job_t *job = (tts_job_t *)calloc(1, sizeof(tts_job_t));
    if (!job) return -1;
    snprintf(job->text, sizeof(job->text), "%s", text);
    job->cb_id = cb_id;
    job->sid = wasm_container_get_session_id();

    pthread_mutex_lock(&g_tts_lock);
    g_speaking = true;
    job->gen = g_tts_gen;
    pthread_mutex_unlock(&g_tts_lock);

    pthread_t th;
    if (pthread_create(&th, NULL, tts_worker, job) != 0) {
        pthread_mutex_lock(&g_tts_lock);
        g_speaking = false;
        pthread_mutex_unlock(&g_tts_lock);
        free(job);
        return -1;
    }
    pthread_detach(th);
    printf("[sys_tts] Speaking: %s\n", text);
    return 0;
}

bool sys_tts_is_speaking_host(void) {
    pthread_mutex_lock(&g_tts_lock);
    bool s = g_speaking;
    pthread_mutex_unlock(&g_tts_lock);
    return s;
}

static int32_t native_tts_speak(wasm_exec_env_t env, const char *text, int32_t cb_id) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_TTS)) {
        fprintf(stderr, "[sys_tts] Permission denied (add \"tts\" to manifest.json permissions)\n");
        return -1;
    }
    return sys_tts_speak_host(text, cb_id);
}

static void native_tts_stop(wasm_exec_env_t env) {
    (void)env;
    sys_tts_cleanup();
}

static int32_t native_tts_is_speaking(wasm_exec_env_t env) {
    (void)env;
    return sys_tts_is_speaking_host() ? 1 : 0;
}

static NativeSymbol g_sys_tts_natives[] = {
    { "speak",       (void *)native_tts_speak,       "($i)i", NULL },
    { "stop",        (void *)native_tts_stop,        "()",    NULL },
    { "is_speaking", (void *)native_tts_is_speaking, "()i",   NULL },
};

NativeSymbol *sys_tts_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_tts_natives) / sizeof(g_sys_tts_natives[0]));
    return g_sys_tts_natives;
}
