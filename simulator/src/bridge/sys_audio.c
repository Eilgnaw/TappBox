#include "bridge.h"
#include "wasm_container.h"

#include <SDL2/SDL.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PLAY_SAMPLE_RATE 22050
#define MIC_SAMPLE_RATE  16000
#define PLAY_MAX_SAMPLES (PLAY_SAMPLE_RATE * 4) /* up to 4s buffered */
#define MIC_PCM_CAP      (16 * 1024)

static pthread_mutex_t g_audio_lock = PTHREAD_MUTEX_INITIALIZER;

/* Playback state */
static SDL_AudioDeviceID g_play_dev = 0;
static int16_t          *g_play_buf = NULL;
static size_t            g_play_len = 0;
static size_t            g_play_pos = 0;
static int32_t           g_volume   = 80; /* 0..100 */

/* Mic capture state */
static SDL_AudioDeviceID g_mic_dev = 0;
static int32_t           g_mic_level = 0; /* 0..100 RMS */
static uint8_t           g_mic_pcm[MIC_PCM_CAP];
static size_t            g_mic_pcm_len = 0;

static void play_audio_cb(void *userdata, Uint8 *stream, int len) {
    (void)userdata;
    memset(stream, 0, (size_t)len);

    int16_t *out = (int16_t *)stream;
    size_t req_samples = (size_t)len / sizeof(int16_t);

    pthread_mutex_lock(&g_audio_lock);
    if (g_play_buf && g_play_pos < g_play_len) {
        size_t avail = g_play_len - g_play_pos;
        size_t n = (req_samples < avail) ? req_samples : avail;
        float gain = (float)g_volume / 100.0f;
        for (size_t i = 0; i < n; i++) {
            out[i] = (int16_t)((float)g_play_buf[g_play_pos + i] * gain);
        }
        g_play_pos += n;
        if (g_play_pos >= g_play_len) {
            free(g_play_buf);
            g_play_buf = NULL;
            g_play_len = 0;
            g_play_pos = 0;
        }
    }
    pthread_mutex_unlock(&g_audio_lock);
}

static void mic_capture_cb(void *userdata, Uint8 *stream, int len) {
    (void)userdata;
    if (!stream || len <= 0) return;

    const int16_t *samples = (const int16_t *)stream;
    size_t count = (size_t)len / sizeof(int16_t);
    double sum_sq = 0.0;
    for (size_t i = 0; i < count; i++) {
        double v = (double)samples[i] / 32768.0;
        sum_sq += v * v;
    }
    double rms = count > 0 ? sqrt(sum_sq / (double)count) : 0.0;
    /* Boost sensitivity for normal speech/blowing on Mac mic */
    int32_t lvl = (int32_t)(rms * 360.0);
    if (lvl > 100) lvl = 100;

    pthread_mutex_lock(&g_audio_lock);
    if (lvl > g_mic_level) {
        g_mic_level = lvl; /* fast attack */
    } else {
        g_mic_level = (g_mic_level * 3 + lvl) / 4; /* smooth decay */
    }

    size_t bytes = (size_t)len;
    if (bytes > MIC_PCM_CAP) {
        stream += (bytes - MIC_PCM_CAP);
        bytes = MIC_PCM_CAP;
    }
    if (g_mic_pcm_len + bytes > MIC_PCM_CAP) {
        size_t drop = (g_mic_pcm_len + bytes) - MIC_PCM_CAP;
        if (drop < g_mic_pcm_len) {
            memmove(g_mic_pcm, g_mic_pcm + drop, g_mic_pcm_len - drop);
            g_mic_pcm_len -= drop;
        } else {
            g_mic_pcm_len = 0;
        }
    }
    memcpy(g_mic_pcm + g_mic_pcm_len, stream, bytes);
    g_mic_pcm_len += bytes;
    pthread_mutex_unlock(&g_audio_lock);
}

static bool ensure_play_device(void) {
    if (g_play_dev != 0) return true;
    if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return false;
    }

    SDL_AudioSpec want, have;
    memset(&want, 0, sizeof(want));
    want.freq = PLAY_SAMPLE_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = 512;
    want.callback = play_audio_cb;

    g_play_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (g_play_dev == 0) return false;
    SDL_PauseAudioDevice(g_play_dev, 0);
    return true;
}

void sys_audio_set_global_volume(int32_t vol_0_100) {
    if (vol_0_100 < 0) vol_0_100 = 0;
    if (vol_0_100 > 100) vol_0_100 = 100;
    pthread_mutex_lock(&g_audio_lock);
    g_volume = vol_0_100;
    pthread_mutex_unlock(&g_audio_lock);
}

void sys_audio_init(void) {
    pthread_mutex_lock(&g_audio_lock);
    g_volume = sys_admin_get_volume();
    g_mic_level = 0;
    g_mic_pcm_len = 0;
    pthread_mutex_unlock(&g_audio_lock);
}

void sys_audio_cleanup(void) {
    if (g_mic_dev != 0) {
        SDL_CloseAudioDevice(g_mic_dev);
        g_mic_dev = 0;
    }
    if (g_play_dev != 0) {
        SDL_CloseAudioDevice(g_play_dev);
        g_play_dev = 0;
    }
    pthread_mutex_lock(&g_audio_lock);
    free(g_play_buf);
    g_play_buf = NULL;
    g_play_len = 0;
    g_play_pos = 0;
    g_mic_level = 0;
    g_mic_pcm_len = 0;
    pthread_mutex_unlock(&g_audio_lock);
}

void sys_audio_play_tone_host(int32_t freq_hz, int32_t duration_ms) {
    if (freq_hz < 80 || freq_hz > 8000 || duration_ms <= 0 || duration_ms > 2000) return;
    if (!ensure_play_device()) return;

    size_t n = (size_t)((PLAY_SAMPLE_RATE * (int64_t)duration_ms) / 1000);
    if (n == 0 || n > PLAY_MAX_SAMPLES) return;
    int16_t *pcm = (int16_t *)malloc(n * sizeof(int16_t));
    if (!pcm) return;

    size_t fade = PLAY_SAMPLE_RATE / 100;
    if (fade * 2 > n) fade = n / 2;
    double phase_inc = 2.0 * 3.14159265358979323846 * (double)freq_hz / (double)PLAY_SAMPLE_RATE;
    for (size_t i = 0; i < n; i++) {
        double env_gain = 1.0;
        if (i < fade) env_gain = (double)i / (double)fade;
        else if (i > n - fade) env_gain = (double)(n - i) / (double)fade;
        pcm[i] = (int16_t)(sin(phase_inc * (double)i) * 14000.0 * env_gain);
    }

    pthread_mutex_lock(&g_audio_lock);
    free(g_play_buf);
    g_play_buf = pcm;
    g_play_len = n;
    g_play_pos = 0;
    pthread_mutex_unlock(&g_audio_lock);
}

/* Native: play_tone(freq_hz, duration_ms) -> 0 or -1 */
static int32_t native_play_tone(wasm_exec_env_t env, int32_t freq_hz, int32_t duration_ms) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_AUDIO)) return -1;
    if (freq_hz < 80 || freq_hz > 8000 || duration_ms <= 0 || duration_ms > 2000) return -1;
    if (!ensure_play_device()) return -1;

    size_t n = (size_t)((PLAY_SAMPLE_RATE * (int64_t)duration_ms) / 1000);
    if (n == 0 || n > PLAY_MAX_SAMPLES) return -1;

    int16_t *pcm = (int16_t *)malloc(n * sizeof(int16_t));
    if (!pcm) return -1;

    size_t fade = PLAY_SAMPLE_RATE / 100; /* 10ms envelope to prevent clicks */
    if (fade * 2 > n) fade = n / 2;

    double phase_inc = 2.0 * 3.14159265358979323846 * (double)freq_hz / (double)PLAY_SAMPLE_RATE;
    for (size_t i = 0; i < n; i++) {
        double env_gain = 1.0;
        if (i < fade) env_gain = (double)i / (double)fade;
        else if (i > n - fade) env_gain = (double)(n - i) / (double)fade;
        pcm[i] = (int16_t)(sin(phase_inc * (double)i) * 14000.0 * env_gain);
    }

    pthread_mutex_lock(&g_audio_lock);
    free(g_play_buf);
    g_play_buf = pcm;
    g_play_len = n;
    g_play_pos = 0;
    pthread_mutex_unlock(&g_audio_lock);
    return 0;
}

/* Native: play_asset(rel_path) -> 0 or -1 (supports WAV in assets/) */
static int32_t native_play_asset(wasm_exec_env_t env, const char *rel_path) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_AUDIO)) return -1;
    if (!ensure_play_device()) return -1;

    char full[640];
    if (!sys_res_resolve_path(rel_path, false, full, sizeof(full))) return -1;

    SDL_AudioSpec wav_spec;
    Uint8 *wav_buf = NULL;
    Uint32 wav_len = 0;
    if (!SDL_LoadWAV(full, &wav_spec, &wav_buf, &wav_len)) {
        return -1;
    }

    SDL_AudioCVT cvt;
    if (SDL_BuildAudioCVT(&cvt, wav_spec.format, wav_spec.channels, wav_spec.freq,
                          AUDIO_S16SYS, 1, PLAY_SAMPLE_RATE) < 0) {
        SDL_FreeWAV(wav_buf);
        return -1;
    }

    size_t alloc_len = (size_t)wav_len * (size_t)(cvt.len_mult > 0 ? cvt.len_mult : 1);
    Uint8 *conv_buf = (Uint8 *)malloc(alloc_len);
    if (!conv_buf) {
        SDL_FreeWAV(wav_buf);
        return -1;
    }
    memcpy(conv_buf, wav_buf, wav_len);
    SDL_FreeWAV(wav_buf);

    cvt.buf = conv_buf;
    cvt.len = (int)wav_len;
    if (SDL_ConvertAudio(&cvt) < 0) {
        free(conv_buf);
        return -1;
    }

    size_t samples = (size_t)cvt.len_cvt / sizeof(int16_t);
    if (samples > PLAY_MAX_SAMPLES) samples = PLAY_MAX_SAMPLES;

    pthread_mutex_lock(&g_audio_lock);
    free(g_play_buf);
    g_play_buf = (int16_t *)conv_buf;
    g_play_len = samples;
    g_play_pos = 0;
    pthread_mutex_unlock(&g_audio_lock);
    return 0;
}

static void native_set_volume(wasm_exec_env_t env, int32_t vol) {
    (void)env;
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    pthread_mutex_lock(&g_audio_lock);
    g_volume = vol;
    pthread_mutex_unlock(&g_audio_lock);
}

static void native_stop(wasm_exec_env_t env) {
    (void)env;
    pthread_mutex_lock(&g_audio_lock);
    free(g_play_buf);
    g_play_buf = NULL;
    g_play_len = 0;
    g_play_pos = 0;
    pthread_mutex_unlock(&g_audio_lock);
}

/* Native: mic_start() -> 0 or -1 */
static int32_t native_mic_start(wasm_exec_env_t env) {
    (void)env;
    if (!wasm_container_has_permission(TAPP_PERM_MIC)) return -1;
    if (g_mic_dev != 0) return 0;

    if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return -1;
    }

    SDL_AudioSpec want, have;
    memset(&want, 0, sizeof(want));
    want.freq = MIC_SAMPLE_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = 512;
    want.callback = mic_capture_cb;

    g_mic_dev = SDL_OpenAudioDevice(NULL, 1, &want, &have, 0);
    if (g_mic_dev == 0) {
        fprintf(stderr, "[sys_audio] Mic open failed: %s\n", SDL_GetError());
        return -1;
    }
    SDL_PauseAudioDevice(g_mic_dev, 0);
    return 0;
}

static void native_mic_stop(wasm_exec_env_t env) {
    (void)env;
    if (g_mic_dev != 0) {
        SDL_CloseAudioDevice(g_mic_dev);
        g_mic_dev = 0;
    }
    pthread_mutex_lock(&g_audio_lock);
    g_mic_level = 0;
    g_mic_pcm_len = 0;
    pthread_mutex_unlock(&g_audio_lock);
}

static int32_t native_mic_get_level(wasm_exec_env_t env) {
    (void)env;
    int32_t lvl = 0;
    pthread_mutex_lock(&g_audio_lock);
    lvl = g_mic_level;
    pthread_mutex_unlock(&g_audio_lock);
    return lvl;
}

static int32_t native_mic_read(wasm_exec_env_t env, void *out_pcm, uint32_t max_bytes) {
    (void)env;
    if (!out_pcm || max_bytes == 0) return -1;

    int32_t n = 0;
    pthread_mutex_lock(&g_audio_lock);
    if (g_mic_pcm_len > 0) {
        size_t cp = (g_mic_pcm_len < max_bytes) ? g_mic_pcm_len : max_bytes;
        memcpy(out_pcm, g_mic_pcm, cp);
        if (cp < g_mic_pcm_len) {
            memmove(g_mic_pcm, g_mic_pcm + cp, g_mic_pcm_len - cp);
        }
        g_mic_pcm_len -= cp;
        n = (int32_t)cp;
    }
    pthread_mutex_unlock(&g_audio_lock);
    return n;
}

static NativeSymbol g_sys_audio_natives[] = {
    { "play_tone",     (void *)native_play_tone,     "(ii)i", NULL },
    { "play_asset",    (void *)native_play_asset,    "($)i",  NULL },
    { "set_volume",    (void *)native_set_volume,    "(i)",   NULL },
    { "stop",          (void *)native_stop,          "()",    NULL },
    { "mic_start",     (void *)native_mic_start,     "()i",   NULL },
    { "mic_stop",      (void *)native_mic_stop,      "()",    NULL },
    { "mic_get_level", (void *)native_mic_get_level, "()i",   NULL },
    { "mic_read",      (void *)native_mic_read,      "(*~)i", NULL },
};

NativeSymbol *sys_audio_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_audio_natives) / sizeof(g_sys_audio_natives[0]));
    return g_sys_audio_natives;
}
