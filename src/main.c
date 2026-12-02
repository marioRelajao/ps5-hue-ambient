/*
 * ps5-hue-ambient: Philips Hue entertainment sync from a jailbroken PS5,
 * with no PC, relay or HDMI box in between.
 *
 *   capture backend --frames--> zones (screen colours per light)
 *        main loop  --smoothing--> HueStream v2 over DTLS --> Hue bridge
 *
 * Usage on the console: load the ELF; it reads /data/hue-ambient/config.ini.
 * Host builds: hue-ambient [--config path] [--seconds N]
 */
#include "capture.h"
#include "config.h"
#include "hfr.h"
#include "hue_dtls.h"
#include "hue_rest.h"
#include "huestream.h"
#include "log.h"
#include "setup.h"
#include "tls_common.h"
#include "zones.h"

#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define HA_VERSION "0.2.0"

#ifdef HA_PS5
int sceKernelSetProcessName(const char *name) __attribute__((weak));
#endif

static volatile int g_quit;

static ha_config g_cfg;
static const char *g_config_path;
static ha_zones g_zones;

/* Latest measured colours, written by the capture thread. */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static float g_target[HA_MAX_CHANNELS][3];
static uint64_t g_last_frame_ms;
static unsigned long g_frames;

static void on_signal(int sig)
{
    (void)sig;
    g_quit = 1;
}

static void on_frame(const ha_frame *f, void *user)
{
    (void)user;
    float rgb[HA_MAX_CHANNELS][3];
    zones_measure(&g_zones, f, g_cfg.letterbox, rgb);
    pthread_mutex_lock(&g_lock);
    memcpy(g_target, rgb, sizeof(rgb));
    g_last_frame_ms = ha_now_ms();
    g_frames++;
    pthread_mutex_unlock(&g_lock);
}

static float clamp01(float v)
{
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

/* Saturation, gamma, brightness and floor, then 16-bit. */
static void finish_colour(const float in[3], hs_color *out)
{
    float r = in[0], g = in[1], b = in[2];
    float l = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    r = clamp01(l + (r - l) * g_cfg.saturation);
    g = clamp01(l + (g - l) * g_cfg.saturation);
    b = clamp01(l + (b - l) * g_cfg.saturation);
    if (g_cfg.gamma != 1.0f) {
        r = powf(r, g_cfg.gamma);
        g = powf(g, g_cfg.gamma);
        b = powf(b, g_cfg.gamma);
    }
    r *= g_cfg.brightness;
    g *= g_cfg.brightness;
    b *= g_cfg.brightness;
    float mx = fmaxf(r, fmaxf(g, b));
    float floor_v = g_cfg.min_brightness;
    if (mx < floor_v) {
        if (mx > 0.001f) {
            float k = floor_v / mx;
            r *= k; g *= k; b *= k;
        } else {
            r = g = b = floor_v;
        }
    }
    out->r = (uint16_t)lrintf(clamp01(r) * 65535.0f);
    out->g = (uint16_t)lrintf(clamp01(g) * 65535.0f);
    out->b = (uint16_t)lrintf(clamp01(b) * 65535.0f);
}

/* ---- the Hue session ---- */

typedef struct session {
    hue_dtls *dtls;
    int area_started;
    uint8_t seq;
    uint64_t next_retry_ms;
    unsigned failures;
    int told_user;
} session;

static void session_end(session *s, const char *why)
{
    char err[256];
    if (s->dtls) {
        hue_dtls_close(s->dtls);
        s->dtls = NULL;
    }
    if (s->area_started) {
        if (hue_area_action(&g_cfg, "stop", err, sizeof(err)) != 0)
            ha_log("stopping the entertainment area: %s", err);
        s->area_started = 0;
    }
    if (why) ha_log("stream stopped: %s", why);
}

static int session_begin(session *s)
{
    char err[256];
    int rc = hue_area_action(&g_cfg, "start", err, sizeof(err));
    if (rc != 0) goto fail;
    s->area_started = 1;
    s->dtls = hue_dtls_connect(g_cfg.bridge_ip, g_cfg.dtls_port, g_cfg.app_key,
                               g_cfg.psk, sizeof(g_cfg.psk), 8000, err, sizeof(err));
    if (!s->dtls) goto fail;
    s->failures = 0;
    if (s->told_user) ha_notify("Hue Ambient: connected to the bridge again.");
    s->told_user = 0;
    ha_log("streaming %d channel(s) to %s at %.0f Hz", g_cfg.channel_count, g_cfg.bridge_ip,
           (double)g_cfg.stream_hz);
    return 0;

fail:
    ha_log("bridge: %s", err);
    session_end(s, NULL);
    s->failures++;
    /* Not answering (or something else answers at its address): the router
     * may have given the bridge a new IP. Look for it by its certificate. */
    if ((rc == HUE_ERR_NET || rc == HUE_ERR_PIN) && s->failures >= 2 &&
        setup_rediscover(&g_cfg, g_config_path)) {
        s->failures = 0;
        s->next_retry_ms = 0;
        return -1;
    }
    unsigned backoff = s->failures < 6 ? 2000u << (s->failures - 1) : 60000u;
    if (backoff > 60000u) backoff = 60000u;
    s->next_retry_ms = ha_now_ms() + backoff;
    if (!s->told_user) {
        ha_notify("Hue Ambient: can't reach the Hue bridge (%.80s). Retrying.", err);
        s->told_user = 1;
    }
    return -1;
}

static void usage(void)
{
    fprintf(stderr, "usage: hue-ambient [--config path] [--seconds N]\n");
}

int main(int argc, char **argv)
{
    const char *config_path = HA_DATA_DIR "/config.ini";
    double run_seconds = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--config") && i + 1 < argc) config_path = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) run_seconds = atof(argv[++i]);
        else { usage(); return 2; }
    }

#ifdef HA_PS5
    /* Payload Manager lists names ending in .elf as payloads. */
    if (sceKernelSetProcessName) sceKernelSetProcessName("HueAmbient.elf");
    mkdir(HA_DATA_DIR, 0777);
#endif
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    ha_log_open(HA_DATA_DIR "/log.txt");
    ha_log("ps5-hue-ambient " HA_VERSION);
    remove(HA_DATA_DIR "/stop");

    char err[256];
    g_config_path = config_path;
    config_defaults(&g_cfg);
    int loaded = config_load(config_path, &g_cfg, err, sizeof(err));
    if (loaded < 0) {
        ha_notify("Hue Ambient: %s", err);
        return 1;
    }
    if (loaded > 0) ha_log("%s not found: first-time setup", config_path);

    /* Find and pair the bridge if needed, and read the area's lights. */
    if (setup_bridge(&g_cfg, config_path) != 0) return 1;
    zones_init(&g_zones, &g_cfg);
    for (int i = 0; i < g_zones.count; i++)
        ha_log("channel %d -> screen box (%.2f,%.2f)-(%.2f,%.2f)", g_zones.channel[i],
               (double)g_zones.u0[i], (double)g_zones.v0[i],
               (double)g_zones.u1[i], (double)g_zones.v1[i]);

    if (tls_rng_init() != 0) {
        ha_notify("Hue Ambient: random generator failed to start.");
        return 1;
    }

    const ha_capture *cap = capture_by_name(g_cfg.capture);
    if (!cap) {
        ha_notify("Hue Ambient: capture backend '%s' is not in this build.", g_cfg.capture);
        return 1;
    }
    ha_notify("Hue Ambient " HA_VERSION " loaded (%d lights).", g_cfg.channel_count);
    /* Only the console encoder cares about 120 Hz. */
    const int use_hfr = g_cfg.hfr_off && !strcmp(g_cfg.capture, "glint");
    if (use_hfr) hfr_off();
    if (cap->start(&g_cfg, on_frame, NULL) != 0) {
        ha_notify("Hue Ambient: screen capture could not start.");
        cap->stop();
        if (use_hfr) hfr_restore();
        return 1;
    }

    session s;
    memset(&s, 0, sizeof(s));
    float current[HA_MAX_CHANNELS][3];
    memset(current, 0, sizeof(current));
    const uint64_t started = ha_now_ms();
    const unsigned period_ms = (unsigned)(1000.0f / g_cfg.stream_hz);
    uint64_t last_tick = started, last_check = started, next_status = started + 5000;
    uint64_t next_area_check = 0;
    unsigned long sent = 0;
    uint8_t packet[HUESTREAM_MAX_LEN];

    while (!g_quit) {
        uint64_t now = ha_now_ms();
        if (run_seconds > 0 && (double)(now - started) >= run_seconds * 1000.0) break;

        if (now - last_check >= 1000) {
            last_check = now;
            if (ha_stop_requested()) {
                ha_log("stop file found");
                break;
            }
            if (cap->failed()) {
                ha_notify("Hue Ambient: the console's encoder refused to capture. "
                          "Restart the PS5 and load Hue Ambient before starting a game.");
                break;
            }
        }

        pthread_mutex_lock(&g_lock);
        uint64_t last_frame = g_last_frame_ms;
        float target[HA_MAX_CHANNELS][3];
        memcpy(target, g_target, sizeof(target));
        unsigned long frames = g_frames;
        pthread_mutex_unlock(&g_lock);

        int have_picture = last_frame != 0 &&
                           now - last_frame < (uint64_t)g_cfg.idle_timeout_s * 1000u;

        if (!s.dtls) {
            if (have_picture && now >= s.next_retry_ms) {
                session_begin(&s);
                last_tick = ha_now_ms();
                next_area_check = last_tick + (uint64_t)g_cfg.area_check_s * 1000u;
            } else {
                ha_sleep_ms(100);
            }
            continue;
        }
        if (!have_picture) {
            /* Console idle or capture stalled: let the lights go back to normal. */
            session_end(&s, "no new pictures");
            continue;
        }

        /* Another app (e.g. the Hue app's own sync) can take the area over:
         * then the bridge drops our packets, so start again. */
        if (now >= next_area_check) {
            next_area_check = now + (uint64_t)g_cfg.area_check_s * 1000u;
            if (hue_area_active(&g_cfg, err, sizeof(err)) == 0) {
                session_end(&s, "the entertainment area was stopped elsewhere");
                s.next_retry_ms = ha_now_ms() + 2000;
                continue;
            }
        }

        /* Exponential smoothing towards the newest measurement. */
        float dt = (float)(now - last_tick);
        last_tick = now;
        float a = g_cfg.smoothing_ms > 0 ? 1.0f - expf(-dt / g_cfg.smoothing_ms) : 1.0f;
        hs_color out[HUESTREAM_MAX_CHANNELS];
        for (int i = 0; i < g_zones.count; i++) {
            for (int c = 0; c < 3; c++) current[i][c] += (target[i][c] - current[i][c]) * a;
            out[i].channel = (uint8_t)g_zones.channel[i];
            finish_colour(current[i], &out[i]);
        }

        size_t len = huestream_build(packet, sizeof(packet), s.seq++, g_cfg.area_id,
                                     out, g_zones.count);
        if (hue_dtls_send(s.dtls, packet, len, err, sizeof(err)) != 0) {
            session_end(&s, err);
            s.next_retry_ms = ha_now_ms() + 2000;
            continue;
        }
        sent++;

        if (now >= next_status) {
            float top, bottom;
            zones_last_crop(&top, &bottom);
            ha_log("status: %lu packets, %lu pictures, picture rows %.0f%%-%.0f%%, ch%d rgb %u/%u/%u",
                   sent, frames, (double)(top * 100), (double)(bottom * 100), out[0].channel,
                   out[0].r >> 8, out[0].g >> 8, out[0].b >> 8);
            next_status = now + 30000;
        }

        uint64_t spent = ha_now_ms() - now;
        if (spent < period_ms) ha_sleep_ms(period_ms - (unsigned)spent);
    }

    session_end(&s, "shutting down");
    cap->stop();
    if (use_hfr) hfr_restore();
    ha_log("sent %lu packets", sent);
    ha_notify("Hue Ambient stopped.");
    tls_rng_free();
    ha_log_close();
    return 0;
}
