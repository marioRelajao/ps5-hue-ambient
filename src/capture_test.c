/*
 * Synthetic capture: a small frame whose four quadrants slowly cycle through
 * the hue wheel, each a quarter turn apart, with black bars at top and
 * bottom. Proves the Hue side (pairing, DTLS, packets, smoothing) without
 * touching the console's encoder.
 */
#include "capture.h"
#include "log.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define TW 320
#define TH 180
#define BAR 22   /* letterbox rows, top and bottom */

static pthread_t g_thread;
static volatile int g_run;
static ha_frame_cb g_cb;
static void *g_user;
static float g_hz;
static uint8_t g_y[TW * TH], g_u[(TW / 2) * (TH / 2)], g_v[(TW / 2) * (TH / 2)];

static void hue_to_rgb(float h, float *r, float *g, float *b)
{
    h = h - floorf(h);
    float x = h * 6.0f;
    int i = (int)x;
    float f = x - (float)i;
    switch (i % 6) {
    case 0: *r = 1; *g = f; *b = 0; break;
    case 1: *r = 1 - f; *g = 1; *b = 0; break;
    case 2: *r = 0; *g = 1; *b = f; break;
    case 3: *r = 0; *g = 1 - f; *b = 1; break;
    case 4: *r = f; *g = 0; *b = 1; break;
    default: *r = 1; *g = 0; *b = 1 - f; break;
    }
}

/* BT.709, video range. */
static void rgb_to_yuv(float r, float g, float b, uint8_t *y, uint8_t *u, uint8_t *v)
{
    float yy = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    float pb = (b - yy) / 1.8556f;
    float pr = (r - yy) / 1.5748f;
    *y = (uint8_t)lrintf(16 + 219 * yy);
    *u = (uint8_t)lrintf(128 + 224 * pb);
    *v = (uint8_t)lrintf(128 + 224 * pr);
}

static void render(float t)
{
    for (int q = 0; q < 4; q++) {
        float r, g, b;
        hue_to_rgb(t * 0.05f + q * 0.25f, &r, &g, &b);
        uint8_t yy, uu, vv;
        rgb_to_yuv(r, g, b, &yy, &uu, &vv);
        int x0 = (q & 1) ? TW / 2 : 0, y0 = (q & 2) ? TH / 2 : 0;
        for (int y = y0; y < y0 + TH / 2; y++)
            memset(g_y + y * TW + x0, (y < BAR || y >= TH - BAR) ? 16 : yy, TW / 2);
        for (int y = y0 / 2; y < (y0 + TH / 2) / 2; y++) {
            int bar = (y * 2 < BAR || y * 2 >= TH - BAR);
            memset(g_u + y * (TW / 2) + x0 / 2, bar ? 128 : uu, TW / 4);
            memset(g_v + y * (TW / 2) + x0 / 2, bar ? 128 : vv, TW / 4);
        }
    }
}

static void *run(void *arg)
{
    (void)arg;
    uint64_t start = ha_now_ms();
    unsigned period = (unsigned)(1000.0f / g_hz);
    while (g_run) {
        uint64_t now = ha_now_ms();
        render((float)(now - start) / 1000.0f);
        ha_frame f = {
            .width = TW, .height = TH,
            .y = g_y, .u = g_u, .v = g_v,
            .y_stride = TW, .u_stride = TW / 2, .v_stride = TW / 2,
            .full_range = 0, .time_ms = now,
        };
        g_cb(&f, g_user);
        ha_sleep_ms(period);
    }
    return NULL;
}

static int test_start(const ha_config *cfg, ha_frame_cb cb, void *user)
{
    g_cb = cb;
    g_user = user;
    g_hz = cfg->sample_hz;
    g_run = 1;
    if (pthread_create(&g_thread, NULL, run, NULL) != 0) {
        g_run = 0;
        return -1;
    }
    ha_log("capture: synthetic test pattern at %.0f Hz", (double)g_hz);
    return 0;
}

static void test_stop(void)
{
    if (!g_run) return;
    g_run = 0;
    pthread_join(g_thread, NULL);
}

static int test_failed(void)
{
    return 0;
}

const ha_capture ha_capture_test = { "test", test_start, test_stop, test_failed };
