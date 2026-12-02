/*
 * Console capture through Glint's libSceAvcap2 backend
 * (third_party/glint/capture_ps5.c, GPL-3.0).
 *
 * Glint's backend drives the PS5's H.264 encoder inside SceRemotePlay and
 * hands every encoded frame to sl_h264_publish(), expecting Glint's HTTP
 * server on the other side. This file is that other side, reduced to what an
 * ambient light needs:
 *
 *   - sl_take_keyframe_request() asks the encoder for an IDR picture
 *     sample_hz times per second;
 *   - sl_h264_publish() keeps only the newest IDR picture;
 *   - a decoder thread turns it into pixels (P-frames are never decoded,
 *     which keeps the CPU cost to a few small software decodes per second).
 */
#include "capture.h"
#include "h264dec.h"
#include "log.h"

#include "glint.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- what Glint's capture backend expects from the rest of Glint ---- */

sl_state g;
sl_options sl_opts = {
    .port = 0,
    .height = 1080,
    .fps = 60,
    .bitrate = 10000000u,
    .minqp = 18,
    .audio = 1,   /* the backend always opens the audio companion; we drop it */
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;

/* Stream headers, without start codes. */
static uint8_t g_sps[128], g_pps[128];
static size_t g_sps_len, g_pps_len;
static uint64_t g_header_gen;

/* Newest IDR picture waiting for the decoder (Annex-B). */
static uint8_t *g_pending;
static size_t g_pending_len, g_pending_cap;
static int g_have_pending;

static uint64_t g_last_key_ms;
static unsigned g_key_period_ms = 83;
static volatile int g_error_notified;

/* Counters for the periodic log line. */
static unsigned long g_frames_in, g_idr_in, g_decoded, g_dropped;
static uint64_t g_decode_ms;

int sl_server_start(uint16_t port, uint32_t bitrate, uint16_t height, uint32_t fps,
                    const uint8_t *sps, size_t sps_len, const uint8_t *pps, size_t pps_len)
{
    (void)port;
    if (sps_len > sizeof(g_sps) || pps_len > sizeof(g_pps)) return -1;
    pthread_mutex_lock(&g_lock);
    memcpy(g_sps, sps, sps_len);
    memcpy(g_pps, pps, pps_len);
    g_sps_len = sps_len;
    g_pps_len = pps_len;
    g_header_gen++;
    g_last_key_ms = 0;  /* ask for an IDR right away */
    pthread_mutex_unlock(&g_lock);
    g.running = 1;
    ha_log("capture: encoder running %ux%u@%u, %u bit/s, sps %zu B, pps %zu B",
           (unsigned)(height * 16 / 9), (unsigned)height, (unsigned)fps, (unsigned)bitrate,
           sps_len, pps_len);
    return 0;
}

int sl_server_running(void)
{
    return g.running;
}

void sl_h264_publish(const uint8_t *data, size_t len, uint32_t pts)
{
    (void)pts;
    g_frames_in++;
    if (!h264_has_idr(data, len)) return;
    g_idr_in++;
    pthread_mutex_lock(&g_lock);
    if (g_pending_cap < len) {
        uint8_t *bigger = realloc(g_pending, len);
        if (!bigger) {
            pthread_mutex_unlock(&g_lock);
            return;
        }
        g_pending = bigger;
        g_pending_cap = len;
    }
    if (g_have_pending) g_dropped++;  /* decoder still busy: newest wins */
    memcpy(g_pending, data, len);
    g_pending_len = len;
    g_have_pending = 1;
    pthread_cond_signal(&g_cond);
    pthread_mutex_unlock(&g_lock);
}

int sl_audio_configure(const char *codec, int channels, int rate)
{
    (void)codec; (void)channels; (void)rate;
    return 0;
}

int sl_audio_publish(const void *data, size_t len, uint32_t pts)
{
    (void)data; (void)len; (void)pts;
    return 0;
}

void sl_h264_discontinuity(void)
{
    pthread_mutex_lock(&g_lock);
    g_last_key_ms = 0;
    pthread_mutex_unlock(&g_lock);
}

int sl_take_keyframe_request(void)
{
    uint64_t now = ha_now_ms();
    int due;
    pthread_mutex_lock(&g_lock);
    due = now - g_last_key_ms >= g_key_period_ms;
    if (due) g_last_key_ms = now;
    pthread_mutex_unlock(&g_lock);
    return due;
}

int sl_take_restart_request(void) { return 0; }
int sl_take_profile_request(uint16_t *height) { (void)height; return 0; }
void sl_profile_applied(uint16_t height) { (void)height; }
void sl_profile_failed(void) {}

uint64_t sl_now_ms(void) { return ha_now_ms(); }
void sl_sleep_ms(unsigned ms) { ha_sleep_ms(ms); }
const char *sl_data_dir(void) { return "/data/glint"; }

void sl_notify(int error, const char *fmt, ...)
{
    char text[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    if (error) g_error_notified = 1;
    ha_notify("%s", text);
}

int sl_error_notified(void) { return g_error_notified; }

/* ---- decoder thread ---- */

static pthread_t g_dec_thread;
static int g_dec_active;
static volatile int g_dec_quit;
static ha_frame_cb g_cb;
static void *g_user;
static int g_threads;

static size_t put_nal(uint8_t *dst, const uint8_t *nal, size_t len)
{
    dst[0] = 0; dst[1] = 0; dst[2] = 0; dst[3] = 1;
    memcpy(dst + 4, nal, len);
    return len + 4;
}

static void *decoder_main(void *arg)
{
    (void)arg;
    h264dec *dec = h264dec_open(g_threads);
    if (!dec) {
        ha_notify("Hue Ambient: the H.264 decoder failed to start.");
        return NULL;
    }
    uint8_t *au = NULL;
    size_t au_cap = 0;
    uint64_t last_stats = ha_now_ms();

    for (;;) {
        pthread_mutex_lock(&g_lock);
        while (!g_have_pending && !g_dec_quit) pthread_cond_wait(&g_cond, &g_lock);
        if (g_dec_quit) {
            pthread_mutex_unlock(&g_lock);
            break;
        }
        /* SPS + PPS + the picture, so every IDR decodes on its own. */
        size_t need = g_sps_len + g_pps_len + 8 + g_pending_len;
        if (au_cap < need) {
            uint8_t *bigger = realloc(au, need);
            if (!bigger) {
                g_have_pending = 0;
                pthread_mutex_unlock(&g_lock);
                continue;
            }
            au = bigger;
            au_cap = need;
        }
        size_t n = put_nal(au, g_sps, g_sps_len);
        n += put_nal(au + n, g_pps, g_pps_len);
        memcpy(au + n, g_pending, g_pending_len);
        n += g_pending_len;
        g_have_pending = 0;
        pthread_mutex_unlock(&g_lock);

        uint64_t t0 = ha_now_ms();
        ha_frame f;
        int rc = h264dec_decode(dec, au, n, &f);
        g_decode_ms += ha_now_ms() - t0;
        if (rc == 1) {
            if (g_decoded++ == 0) ha_log("capture: first picture %dx%d", f.width, f.height);
            g_cb(&f, g_user);
        }

        uint64_t now = ha_now_ms();
        if (now - last_stats >= 10000) {
            ha_log("capture: %lu frames, %lu IDR, %lu decoded (%.1f ms avg), %lu dropped",
                   g_frames_in, g_idr_in, g_decoded,
                   g_decoded ? (double)g_decode_ms / (double)g_decoded : 0.0, g_dropped);
            last_stats = now;
        }
    }
    free(au);
    h264dec_close(dec);
    return NULL;
}

/* ---- ha_capture interface ---- */

static int glint_start(const ha_config *cfg, ha_frame_cb cb, void *user)
{
    g_cb = cb;
    g_user = user;
    g_threads = cfg->decode_threads;
    g_key_period_ms = (unsigned)(1000.0f / cfg->sample_hz);
    sl_opts.bitrate = cfg->capture_bitrate;

    pthread_mutex_init(&g.lock, NULL);
    pthread_cond_init(&g.cond, NULL);
    snprintf(g.platform, sizeof(g.platform), "PS5");

    g_dec_quit = 0;
    if (pthread_create(&g_dec_thread, NULL, decoder_main, NULL) != 0) return -1;
    g_dec_active = 1;

    if (sl_capture_start() != 0) {
        ha_log("capture: could not start Glint's capture thread");
        return -1;
    }
    ha_log("capture: console encoder via libSceAvcap2, IDR every %u ms, %u bit/s",
           g_key_period_ms, (unsigned)cfg->capture_bitrate);
    return 0;
}

static void glint_stop(void)
{
    sl_capture_stop();
    if (g_dec_active) {
        pthread_mutex_lock(&g_lock);
        g_dec_quit = 1;
        pthread_cond_signal(&g_cond);
        pthread_mutex_unlock(&g_lock);
        pthread_join(g_dec_thread, NULL);
        g_dec_active = 0;
    }
    free(g_pending);
    g_pending = NULL;
    g_pending_cap = 0;
}

static int glint_failed(void)
{
    return sl_capture_failed();
}

const ha_capture ha_capture_glint = { "glint", glint_start, glint_stop, glint_failed };
