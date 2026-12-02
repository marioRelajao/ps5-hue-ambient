/*
 * File capture (host builds): loops an Annex-B H.264 file and feeds only its
 * IDR access units to the decoder at sample_hz, exactly like the console
 * backend does with the encoder's output. Lets the decoder, letterbox
 * detection and zone colours be tested against real video.
 */
#include "capture.h"
#include "h264dec.h"
#include "log.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct nal { size_t off, len; int type; } nal;

static pthread_t g_thread;
static volatile int g_run;
static ha_frame_cb g_cb;
static void *g_user;
static float g_hz;
static int g_threads;
static uint8_t *g_data;
static size_t g_len;
static nal *g_nals;
static size_t g_nal_count;

/* Splits the file into NAL units (offsets include the start code). */
static void split_nals(void)
{
    size_t cap = 1024;
    g_nals = malloc(cap * sizeof(nal));
    size_t i = 0;
    while (i + 3 < g_len) {
        size_t sc = (g_data[i] == 0 && g_data[i + 1] == 0 && g_data[i + 2] == 1) ? 3 :
                    (i + 4 < g_len && !g_data[i] && !g_data[i + 1] && !g_data[i + 2] && g_data[i + 3] == 1) ? 4 : 0;
        if (!sc) { i++; continue; }
        if (g_nal_count == cap) g_nals = realloc(g_nals, (cap *= 2) * sizeof(nal));
        if (g_nal_count) g_nals[g_nal_count - 1].len = i - g_nals[g_nal_count - 1].off;
        g_nals[g_nal_count].off = i;
        g_nals[g_nal_count].type = g_data[i + sc] & 0x1f;
        g_nal_count++;
        i += sc + 1;
    }
    if (g_nal_count) g_nals[g_nal_count - 1].len = g_len - g_nals[g_nal_count - 1].off;
}

static void *run(void *arg)
{
    (void)arg;
    h264dec *dec = h264dec_open(g_threads);
    if (!dec) {
        ha_log("capture: decoder unavailable");
        return NULL;
    }
    uint8_t *au = malloc(g_len);
    size_t sps = 0, pps = 0;
    int have_sps = 0, have_pps = 0;
    unsigned period = (unsigned)(1000.0f / g_hz);
    long decoded = 0;
    uint64_t decode_ms_total = 0;

    while (g_run) {
        for (size_t i = 0; i < g_nal_count && g_run; i++) {
            if (g_nals[i].type == 7) { sps = i; have_sps = 1; continue; }
            if (g_nals[i].type == 8) { pps = i; have_pps = 1; continue; }
            if (g_nals[i].type != 5 || !have_sps || !have_pps) continue;

            /* SPS + PPS + every slice of this IDR picture. */
            size_t n = 0;
            memcpy(au + n, g_data + g_nals[sps].off, g_nals[sps].len); n += g_nals[sps].len;
            memcpy(au + n, g_data + g_nals[pps].off, g_nals[pps].len); n += g_nals[pps].len;
            while (i < g_nal_count && g_nals[i].type == 5) {
                memcpy(au + n, g_data + g_nals[i].off, g_nals[i].len);
                n += g_nals[i].len;
                i++;
            }
            i--;

            uint64_t t0 = ha_now_ms();
            ha_frame f;
            int rc = h264dec_decode(dec, au, n, &f);
            decode_ms_total += ha_now_ms() - t0;
            if (rc == 1) {
                if (decoded++ == 0) ha_log("capture: first picture %dx%d", f.width, f.height);
                g_cb(&f, g_user);
            }
            if (decoded && decoded % 100 == 0)
                ha_log("capture: %ld pictures, %.1f ms average decode", decoded,
                       (double)decode_ms_total / (double)decoded);
            ha_sleep_ms(period);
        }
    }
    free(au);
    h264dec_close(dec);
    return NULL;
}

static int file_start(const ha_config *cfg, ha_frame_cb cb, void *user)
{
    FILE *f = fopen(cfg->capture_file, "rb");
    if (!f) {
        ha_log("capture: cannot open %s", cfg->capture_file);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    g_data = malloc((size_t)size);
    g_len = fread(g_data, 1, (size_t)size, f);
    fclose(f);
    split_nals();
    size_t idr = 0;
    for (size_t i = 0; i < g_nal_count; i++) idr += g_nals[i].type == 5;
    if (!idr) {
        ha_log("capture: %s has no IDR pictures", cfg->capture_file);
        return -1;
    }
    ha_log("capture: %s, %zu NAL units, %zu IDR slices", cfg->capture_file, g_nal_count, idr);

    g_cb = cb;
    g_user = user;
    g_hz = cfg->sample_hz;
    g_threads = cfg->decode_threads;
    g_run = 1;
    if (pthread_create(&g_thread, NULL, run, NULL) != 0) {
        g_run = 0;
        return -1;
    }
    return 0;
}

static void file_stop(void)
{
    if (g_run) {
        g_run = 0;
        pthread_join(g_thread, NULL);
    }
    free(g_nals);
    free(g_data);
    g_nals = NULL;
    g_data = NULL;
    g_nal_count = g_len = 0;
}

static int file_failed(void)
{
    return 0;
}

const ha_capture ha_capture_file = { "file", file_start, file_stop, file_failed };
