#include "tapp_embedded.h"
#include "tal_api.h"
#include "tal_memory.h"
#include "tal_mutex.h"
#include "tal_semaphore.h"
#include "tal_thread.h"
#include "tdl_audio_manage.h"
#include "board_com_api.h"

#include <math.h>
#include <string.h>

#define AUDIO_SAMPLE_RATE 16000
#define MIC_RING_BYTES    (16000 * 2) /* 1 second of 16kHz 16-bit mono PCM */
#define PLAY_CHUNK_BYTES  640         /* 20ms @ 16kHz 16-bit mono */

static TDL_AUDIO_HANDLE_T g_hdl = NULL;
static bool               g_ready = false;
static uint8_t            g_volume = 75;

/* Microphone capture state */
static volatile bool      g_mic_active = false;
static volatile bool      g_ai_mic_active = false;
static volatile bool      g_tts_playing_flag = false;
static tapp_audio_pcm_cb_t g_pcm_tap = NULL;
static volatile int32_t   g_mic_level = 0;
static MUTEX_HANDLE       g_mic_mtx = NULL;
static uint8_t           *g_mic_ring = NULL;
static uint32_t           g_mic_head = 0;
static uint32_t           g_mic_tail = 0;
static uint32_t           g_mic_count = 0;

/* Async speaker playback state */
static MUTEX_HANDLE       g_play_mtx = NULL;
static SEM_HANDLE         g_play_sem = NULL;
static THREAD_HANDLE      g_play_thrd = NULL;
static uint8_t           *g_play_pcm = NULL;
static uint32_t           g_play_len = 0;
static volatile bool      g_play_abort = false;

static void mic_frame_cb(TDL_AUDIO_FRAME_FORMAT_E type, TDL_AUDIO_STATUS_E status,
                         uint8_t *data, uint32_t len)
{
    (void)type; (void)status;
    if ((!g_mic_active && !g_ai_mic_active) || !data || len < 2) return;

    /* Compute RMS energy -> 0..100 */
    const int16_t *samples = (const int16_t *)data;
    uint32_t n = len / 2;
    uint64_t sum_sq = 0;
    for (uint32_t i = 0; i < n; i++) {
        int32_t s = samples[i];
        sum_sq += (uint64_t)(s * s);
    }
    uint32_t rms = (uint32_t)sqrtf((float)sum_sq / (float)(n > 0 ? n : 1));
    int32_t lvl = (int32_t)((rms * 100u) / 8000u);
    if (lvl > 100) lvl = 100;
    g_mic_level = lvl;

    if (g_ai_mic_active && g_pcm_tap) {
        g_pcm_tap(data, len);
    }

    if (g_mic_active && g_mic_mtx && g_mic_ring) {
        tal_mutex_lock(g_mic_mtx);
        for (uint32_t i = 0; i < len; i++) {
            g_mic_ring[g_mic_head] = data[i];
            g_mic_head = (g_mic_head + 1u) % MIC_RING_BYTES;
            if (g_mic_count < MIC_RING_BYTES) {
                g_mic_count++;
            } else {
                g_mic_tail = (g_mic_tail + 1u) % MIC_RING_BYTES;
            }
        }
        tal_mutex_unlock(g_mic_mtx);
    }
}

static void audio_play_thread(void *arg)
{
    (void)arg;
    while (1) {
        tal_semaphore_wait(g_play_sem, SEM_WAIT_FOREVER);

        uint8_t *pcm = NULL;
        uint32_t len = 0;
        tal_mutex_lock(g_play_mtx);
        pcm = g_play_pcm;
        len = g_play_len;
        g_play_pcm = NULL;
        g_play_len = 0;
        g_play_abort = false;
        tal_mutex_unlock(g_play_mtx);

        if (!pcm || len == 0 || !g_hdl) {
            if (pcm) tal_psram_free(pcm);
            continue;
        }

        uint32_t off = 0;
        while (off < len && !g_play_abort) {
            uint32_t chunk = len - off;
            if (chunk > PLAY_CHUNK_BYTES) chunk = PLAY_CHUNK_BYTES;
            tdl_audio_play(g_hdl, pcm + off, chunk);
            off += chunk;
        }
        if (g_play_abort) {
            tdl_audio_play_stop(g_hdl);
        }
        tal_psram_free(pcm);
    }
}

bool tapp_audio_init(void)
{
    if (g_ready) return true;
#if defined(AUDIO_CODEC_NAME)
    if (tdl_audio_find(AUDIO_CODEC_NAME, &g_hdl) != OPRT_OK || !g_hdl) {
        PR_ERR("[TappAudio] audio device %s not found", AUDIO_CODEC_NAME);
        return false;
    }
    if (tdl_audio_open(g_hdl, mic_frame_cb) != OPRT_OK) {
        PR_ERR("[TappAudio] tdl_audio_open failed");
        g_hdl = NULL;
        return false;
    }
    tdl_audio_volume_set(g_hdl, g_volume);

    tal_mutex_create_init(&g_mic_mtx);
    tal_mutex_create_init(&g_play_mtx);
    tal_semaphore_create_init(&g_play_sem, 0, 1);
    g_mic_ring = (uint8_t *)tal_psram_malloc(MIC_RING_BYTES);

    THREAD_CFG_T cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stackDepth = 1024 * 4;
    cfg.priority   = THREAD_PRIO_2;
    cfg.thrdname   = "tapp_audio";
    tal_thread_create_and_start(&g_play_thrd, NULL, NULL, audio_play_thread, NULL, &cfg);

    g_ready = true;
    PR_NOTICE("[TappAudio] ready (16kHz mono, vol=%u)", (unsigned)g_volume);
    return true;
#else
    return false;
#endif
}

bool tapp_audio_is_ready(void) { return g_ready; }
uint8_t tapp_audio_get_volume(void) { return g_volume; }

void tapp_audio_set_volume(int32_t vol)
{
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    g_volume = (uint8_t)vol;
    if (g_ready && g_hdl) {
        tdl_audio_volume_set(g_hdl, g_volume);
    }
}

void tapp_audio_stop(void)
{
    if (!g_ready) return;
    g_play_abort = true;
    if (g_play_mtx) {
        tal_mutex_lock(g_play_mtx);
        if (g_play_pcm) {
            tal_psram_free(g_play_pcm);
            g_play_pcm = NULL;
            g_play_len = 0;
        }
        tal_mutex_unlock(g_play_mtx);
    }
    if (g_hdl) tdl_audio_play_stop(g_hdl);
}

static int32_t queue_pcm_buffer(uint8_t *pcm, uint32_t len)
{
    if (!g_ready || g_tts_playing_flag || !pcm || len == 0) {
        if (pcm) tal_psram_free(pcm);
        return -1;
    }
    g_play_abort = true;
    tal_mutex_lock(g_play_mtx);
    if (g_play_pcm) tal_psram_free(g_play_pcm);
    g_play_pcm = pcm;
    g_play_len = len;
    tal_mutex_unlock(g_play_mtx);
    tal_semaphore_post(g_play_sem);
    return 0;
}

int32_t tapp_audio_play_tone(int32_t freq_hz, int32_t duration_ms)
{
    if (!g_ready) return -1;
    if (freq_hz < 80) freq_hz = 80;
    if (freq_hz > 6000) freq_hz = 6000;
    if (duration_ms < 20) duration_ms = 20;
    if (duration_ms > 2000) duration_ms = 2000;

    uint32_t num_samples = (uint32_t)((AUDIO_SAMPLE_RATE * duration_ms) / 1000);
    uint32_t byte_len = num_samples * sizeof(int16_t);
    int16_t *pcm = (int16_t *)tal_psram_malloc(byte_len);
    if (!pcm) return -1;

    const float two_pi_f = 6.2831853f * (float)freq_hz / (float)AUDIO_SAMPLE_RATE;
    uint32_t fade = num_samples / 10u;
    if (fade < 16u) fade = 16u;
    if (fade > 200u) fade = 200u;

    for (uint32_t i = 0; i < num_samples; i++) {
        float env = 1.0f;
        if (i < fade) env = (float)i / (float)fade;
        else if (i > num_samples - fade) env = (float)(num_samples - i) / (float)fade;
        float s = sinf(two_pi_f * (float)i) * 14000.0f * env;
        pcm[i] = (int16_t)s;
    }
    return queue_pcm_buffer((uint8_t *)pcm, byte_len);
}

int32_t tapp_audio_play_wav_mem(const uint8_t *wav_data, uint32_t wav_len)
{
    if (!g_ready || !wav_data || wav_len < 44) return -1;
    if (memcmp(wav_data, "RIFF", 4) != 0 || memcmp(wav_data + 8, "WAVE", 4) != 0) return -1;

    uint32_t src_rate = AUDIO_SAMPLE_RATE;
    uint16_t channels = 1, bits = 16;
    const uint8_t *data_ptr = NULL;
    uint32_t data_len = 0;

    uint32_t pos = 12;
    while (pos + 8 <= wav_len) {
        uint32_t csz = (uint32_t)wav_data[pos + 4] |
                       ((uint32_t)wav_data[pos + 5] << 8) |
                       ((uint32_t)wav_data[pos + 6] << 16) |
                       ((uint32_t)wav_data[pos + 7] << 24);
        if (memcmp(wav_data + pos, "fmt ", 4) == 0 && pos + 24 <= wav_len) {
            channels = (uint16_t)(wav_data[pos + 10] | (wav_data[pos + 11] << 8));
            src_rate = (uint32_t)wav_data[pos + 12] |
                       ((uint32_t)wav_data[pos + 13] << 8) |
                       ((uint32_t)wav_data[pos + 14] << 16) |
                       ((uint32_t)wav_data[pos + 15] << 24);
            bits     = (uint16_t)(wav_data[pos + 22] | (wav_data[pos + 23] << 8));
        } else if (memcmp(wav_data + pos, "data", 4) == 0) {
            data_ptr = wav_data + pos + 8;
            data_len = csz;
            if (pos + 8 + data_len > wav_len) data_len = wav_len - (pos + 8);
            break;
        }
        pos += 8 + csz + (csz & 1u);
    }
    if (!data_ptr || data_len < 2 || bits != 16 || channels == 0 || src_rate == 0) return -1;

    uint32_t src_frames = data_len / (2u * channels);
    uint32_t dst_frames = (uint32_t)(((uint64_t)src_frames * AUDIO_SAMPLE_RATE) / src_rate);
    if (dst_frames == 0) return -1;

    uint32_t dst_bytes = dst_frames * sizeof(int16_t);
    int16_t *dst = (int16_t *)tal_psram_malloc(dst_bytes);
    if (!dst) return -1;

    const int16_t *src = (const int16_t *)data_ptr;
    if (src_rate == AUDIO_SAMPLE_RATE && channels == 1) {
        memcpy(dst, src, dst_bytes);
    } else {
        for (uint32_t i = 0; i < dst_frames; i++) {
            float pos_f = ((float)i * (float)src_rate) / (float)AUDIO_SAMPLE_RATE;
            uint32_t i0 = (uint32_t)pos_f;
            float frac = pos_f - (float)i0;
            if (i0 >= src_frames - 1) {
                dst[i] = src[(src_frames - 1) * channels];
            } else {
                int32_t s0 = src[i0 * channels];
                int32_t s1 = src[(i0 + 1) * channels];
                dst[i] = (int16_t)(s0 + (int32_t)((float)(s1 - s0) * frac));
            }
        }
    }
    return queue_pcm_buffer((uint8_t *)dst, dst_bytes);
}

int32_t tapp_audio_mic_start(void)
{
    if (!g_ready) return -1;
    if (g_mic_mtx) {
        tal_mutex_lock(g_mic_mtx);
        g_mic_head = g_mic_tail = g_mic_count = 0;
        tal_mutex_unlock(g_mic_mtx);
    }
    g_mic_level = 0;
    g_mic_active = true;
    return 0;
}

void tapp_audio_mic_stop(void)
{
    g_mic_active = false;
    g_mic_level = 0;
}

int32_t tapp_audio_mic_get_level(void)
{
    return (g_mic_active || g_ai_mic_active) ? g_mic_level : 0;
}

void tapp_audio_set_pcm_tap(tapp_audio_pcm_cb_t cb)
{
    g_pcm_tap = cb;
}

void tapp_audio_set_ai_mic_active(bool active)
{
    g_ai_mic_active = active;
    if (!active && !g_mic_active) {
        g_mic_level = 0;
    }
}

void tapp_audio_set_tts_playing_flag(bool playing)
{
    g_tts_playing_flag = playing;
}

int32_t tapp_audio_mic_read(uint8_t *out, uint32_t max_len)
{
    if (!g_ready || !g_mic_active || !out || max_len == 0 || !g_mic_ring || !g_mic_mtx) return 0;
    tal_mutex_lock(g_mic_mtx);
    uint32_t n = (g_mic_count < max_len) ? g_mic_count : max_len;
    for (uint32_t i = 0; i < n; i++) {
        out[i] = g_mic_ring[g_mic_tail];
        g_mic_tail = (g_mic_tail + 1u) % MIC_RING_BYTES;
    }
    g_mic_count -= n;
    tal_mutex_unlock(g_mic_mtx);
    return (int32_t)n;
}
