/*
 * Stand-in for third_party/glint/capture_ps5.c on Linux, so the console code
 * path (src/capture_glint.c) runs end to end without a PS5.
 *
 * Behaves like the encoder seen through Glint's backend:
 *   - calls sl_server_start() with SPS/PPS without start codes,
 *   - publishes one Annex-B frame (4-byte start codes, no SPS/PPS) per 1/60 s
 *     while g.running,
 *   - polls sl_take_keyframe_request() before each frame; a request makes the
 *     next published frame an IDR (it skips ahead to the file's next IDR, the
 *     way the encoder would cut a new one).
 * The file comes from $HA_FAKE_H264.
 */
#include "glint.h"
#include "log.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct nal { size_t off, len; int type; } nal;   /* off/len exclude the start code */
typedef struct frame { size_t first, count; int idr; } frame;

static pthread_t g_thread;
static int g_active;
static volatile int g_quit;
static unsigned long g_requests, g_published;

static void *run(void *arg)
{
    (void)arg;
    const char *path = getenv("HA_FAKE_H264");
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f) {
        ha_log("fake console: set HA_FAKE_H264 to an Annex-B file");
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    size_t len = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *data = malloc(len);
    len = fread(data, 1, len, f);
    fclose(f);

    nal *nals = malloc(sizeof(nal) * (len / 4 + 1));
    size_t nn = 0;
    for (size_t i = 0; i + 3 < len;) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            if (nn) nals[nn - 1].len = i - nals[nn - 1].off - (i > 0 && data[i - 1] == 0);
            nals[nn].off = i + 3;
            nals[nn].type = data[i + 3] & 0x1f;
            nn++;
            i += 3;
        } else {
            i++;
        }
    }
    if (nn) nals[nn - 1].len = len - nals[nn - 1].off;

    /* One frame per slice NAL (the test file has one slice per picture). */
    frame *frames = malloc(sizeof(frame) * (nn + 1));
    size_t nf = 0;
    ssize_t sps = -1, pps = -1;
    for (size_t i = 0; i < nn; i++) {
        if (nals[i].type == 7 && sps < 0) sps = (ssize_t)i;
        if (nals[i].type == 8 && pps < 0) pps = (ssize_t)i;
        if (nals[i].type == 1 || nals[i].type == 5) {
            frames[nf].first = i;
            frames[nf].count = 1;
            frames[nf].idr = nals[i].type == 5;
            nf++;
        }
    }
    if (sps < 0 || pps < 0 || !nf) {
        ha_log("fake console: %s lacks SPS/PPS or slices", path);
        return NULL;
    }

    sl_server_start(0, sl_opts.bitrate, 1080, 60, data + nals[sps].off, nals[sps].len,
                    data + nals[pps].off, nals[pps].len);

    uint8_t *out = malloc(len + 64);
    size_t pos = 0;
    while (!g_quit && g.running) {
        if (sl_take_keyframe_request()) {
            g_requests++;
            /* The encoder cuts an IDR now: jump to the next IDR in the file. */
            size_t p = pos;
            do p = (p + 1) % nf; while (!frames[p].idr && p != pos);
            pos = p;
        }
        const frame *fr = &frames[pos];
        size_t n = 0;
        for (size_t k = 0; k < fr->count; k++) {
            const nal *x = &nals[fr->first + k];
            out[n++] = 0; out[n++] = 0; out[n++] = 0; out[n++] = 1;
            memcpy(out + n, data + x->off, x->len);
            n += x->len;
        }
        sl_h264_publish(out, n, 0);
        g_published++;
        pos = (pos + 1) % nf;
        sl_sleep_ms(16);
    }
    ha_log("fake console: published %lu frames, %lu keyframe requests", g_published, g_requests);
    free(out);
    free(frames);
    free(nals);
    free(data);
    return NULL;
}

int sl_capture_start(void)
{
    g_quit = 0;
    if (pthread_create(&g_thread, NULL, run, NULL) != 0) return -1;
    g_active = 1;
    return 0;
}

void sl_capture_stop(void)
{
    g_quit = 1;
    g.running = 0;
    if (g_active) {
        pthread_join(g_thread, NULL);
        g_active = 0;
    }
}

int sl_capture_failed(void)
{
    return 0;
}
