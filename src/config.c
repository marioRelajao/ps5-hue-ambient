#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void config_defaults(ha_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->rest_port = 443;
    cfg->dtls_port = 2100;
#ifdef HA_HAVE_GLINT
    snprintf(cfg->capture, sizeof(cfg->capture), "glint");
#else
    snprintf(cfg->capture, sizeof(cfg->capture), "test");
#endif
    cfg->capture_bitrate = 10000000u;
    cfg->decode_threads = 1;
    cfg->sample_hz = 12.0f;
    cfg->hfr_off = 1;
    cfg->stream_hz = 50.0f;
    cfg->smoothing_ms = 120.0f;
    cfg->brightness = 1.0f;
    cfg->min_brightness = 0.0f;
    cfg->saturation = 1.2f;
    cfg->gamma = 1.0f;
    cfg->zone_size = 0.35f;
    cfg->vertical_axis = 'z';
    cfg->letterbox = 1;
    cfg->idle_timeout_s = 15;
    cfg->area_check_s = 30;
    cfg->pair_timeout_s = 180;
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) *--end = 0;
    return s;
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = tolower(c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

int parse_hex_bytes(const char *text, uint8_t *out, size_t want)
{
    size_t n = 0;
    int hi = -1;
    for (const char *p = text; *p; p++) {
        if (*p == ':' || *p == ' ') continue;
        int v = hexval((unsigned char)*p);
        if (v < 0) return -1;
        if (hi < 0) {
            hi = v;
        } else {
            if (n >= want) return -1;
            out[n++] = (uint8_t)(hi << 4 | v);
            hi = -1;
        }
    }
    return (n == want && hi < 0) ? 0 : -1;
}

static ha_channel *channel_slot(ha_config *cfg, int id)
{
    for (int i = 0; i < cfg->channel_count; i++)
        if (cfg->channels[i].id == id) return &cfg->channels[i];
    if (cfg->channel_count >= HA_MAX_CHANNELS) return NULL;
    ha_channel *c = &cfg->channels[cfg->channel_count++];
    memset(c, 0, sizeof(*c));
    c->id = id;
    return c;
}

static int parse_float(const char *v, float *out, float lo, float hi)
{
    char *end = NULL;
    float f = strtof(v, &end);
    if (!end || end == v || *trim(end) != 0 || f < lo || f > hi) return -1;
    *out = f;
    return 0;
}

static int parse_int(const char *v, long *out, long lo, long hi)
{
    char *end = NULL;
    long n = strtol(v, &end, 10);
    if (!end || end == v || *trim(end) != 0 || n < lo || n > hi) return -1;
    *out = n;
    return 0;
}

static int apply(ha_config *cfg, const char *key, char *val)
{
    long n;
    if (!strcmp(key, "bridge_ip")) {
        snprintf(cfg->bridge_ip, sizeof(cfg->bridge_ip), "%s", val);
    } else if (!strcmp(key, "rest_port")) {
        if (parse_int(val, &n, 1, 65535)) return -1;
        cfg->rest_port = (uint16_t)n;
    } else if (!strcmp(key, "dtls_port")) {
        if (parse_int(val, &n, 1, 65535)) return -1;
        cfg->dtls_port = (uint16_t)n;
    } else if (!strcmp(key, "app_key")) {
        if (!*val) { cfg->app_key[0] = 0; return 0; }
        if (strlen(val) >= sizeof(cfg->app_key)) return -1;
        snprintf(cfg->app_key, sizeof(cfg->app_key), "%s", val);
    } else if (!strcmp(key, "bridge_id")) {
        snprintf(cfg->bridge_id, sizeof(cfg->bridge_id), "%s", val);
    } else if (!strcmp(key, "area")) {
        snprintf(cfg->area_choice, sizeof(cfg->area_choice), "%s", val);
    } else if (!strcmp(key, "discovery_subnet")) {
        snprintf(cfg->discovery_subnet, sizeof(cfg->discovery_subnet), "%s", val);
    } else if (!strcmp(key, "pair_timeout_s")) {
        if (parse_int(val, &n, 10, 3600)) return -1;
        cfg->pair_timeout_s = (int)n;
    } else if (!strcmp(key, "client_key")) {
        if (!*val) { cfg->have_psk = 0; return 0; }
        if (parse_hex_bytes(val, cfg->psk, sizeof(cfg->psk))) return -1;
        cfg->have_psk = 1;
    } else if (!strcmp(key, "area_id")) {
        if (!*val) { cfg->area_id[0] = 0; return 0; }
        if (strlen(val) != 36) return -1;
        snprintf(cfg->area_id, sizeof(cfg->area_id), "%s", val);
    } else if (!strcmp(key, "bridge_cert_sha256")) {
        if (!*val) return 0;
        if (parse_hex_bytes(val, cfg->cert_sha256, sizeof(cfg->cert_sha256))) return -1;
        cfg->have_cert_pin = 1;
    } else if (!strncmp(key, "channel.", 8) || !strncmp(key, "zone.", 5)) {
        int zone = key[0] == 'z';
        if (parse_int(key + (zone ? 5 : 8), &n, 0, 255)) return -1;
        ha_channel *c = channel_slot(cfg, (int)n);
        if (!c) return -1;
        float a, b, d, e;
        if (zone) {
            if (sscanf(val, "%f %f %f %f", &a, &b, &d, &e) != 4) return -1;
            if (a < 0 || b < 0 || d > 1 || e > 1 || d <= a || e <= b) return -1;
            c->has_zone = 1;
            c->u0 = a; c->v0 = b; c->u1 = d; c->v1 = e;
        } else {
            if (sscanf(val, "%f %f %f", &a, &b, &d) != 3) return -1;
            c->x = a; c->y = b; c->z = d;
        }
    } else if (!strcmp(key, "capture")) {
        if (strcmp(val, "glint") && strcmp(val, "test") && strcmp(val, "file")) return -1;
        snprintf(cfg->capture, sizeof(cfg->capture), "%s", val);
    } else if (!strcmp(key, "capture_file")) {
        snprintf(cfg->capture_file, sizeof(cfg->capture_file), "%s", val);
    } else if (!strcmp(key, "capture_bitrate")) {
        if (parse_int(val, &n, 1000000, 100000000)) return -1;
        cfg->capture_bitrate = (uint32_t)n;
    } else if (!strcmp(key, "decode_threads")) {
        if (parse_int(val, &n, 1, 8)) return -1;
        cfg->decode_threads = (int)n;
    } else if (!strcmp(key, "sample_hz")) {
        return parse_float(val, &cfg->sample_hz, 1, 30);
    } else if (!strcmp(key, "hfr_off")) {
        if (parse_int(val, &n, 0, 1)) return -1;
        cfg->hfr_off = (int)n;
    } else if (!strcmp(key, "stream_hz")) {
        return parse_float(val, &cfg->stream_hz, 10, 60);
    } else if (!strcmp(key, "smoothing_ms")) {
        return parse_float(val, &cfg->smoothing_ms, 0, 5000);
    } else if (!strcmp(key, "brightness")) {
        return parse_float(val, &cfg->brightness, 0, 1);
    } else if (!strcmp(key, "min_brightness")) {
        return parse_float(val, &cfg->min_brightness, 0, 1);
    } else if (!strcmp(key, "saturation")) {
        return parse_float(val, &cfg->saturation, 0, 3);
    } else if (!strcmp(key, "gamma")) {
        return parse_float(val, &cfg->gamma, 0.2f, 5);
    } else if (!strcmp(key, "zone_size")) {
        return parse_float(val, &cfg->zone_size, 0.05f, 1);
    } else if (!strcmp(key, "vertical_axis")) {
        if (strcmp(val, "z") && strcmp(val, "y")) return -1;
        cfg->vertical_axis = val[0];
    } else if (!strcmp(key, "letterbox")) {
        if (parse_int(val, &n, 0, 1)) return -1;
        cfg->letterbox = (int)n;
    } else if (!strcmp(key, "area_check_s")) {
        if (parse_int(val, &n, 1, 3600)) return -1;
        cfg->area_check_s = (int)n;
    } else if (!strcmp(key, "idle_timeout_s")) {
        if (parse_int(val, &n, 3, 3600)) return -1;
        cfg->idle_timeout_s = (int)n;
    } else {
        return 1;  /* unknown key: warn, keep going */
    }
    return 0;
}

int config_load(const char *path, ha_config *cfg, char *err, size_t errlen)
{
    FILE *f = fopen(path, "r");
    if (!f) return 1;
    char line[512];
    int lineno = 0;
    while (fgets(line, sizeof(line), f)) {
        lineno++;
        char *s = line;
        /* Notepad and PowerShell 5 may save UTF-8 with a byte-order mark. */
        if (lineno == 1 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB &&
            (unsigned char)s[2] == 0xBF)
            s += 3;
        s = trim(s);
        if (!*s || *s == '#' || *s == ';') continue;
        char *eq = strchr(s, '=');
        if (!eq) {
            snprintf(err, errlen, "%s:%d: expected key = value", path, lineno);
            fclose(f);
            return -1;
        }
        *eq = 0;
        char *key = trim(s);
        char *val = trim(eq + 1);
        int rc = apply(cfg, key, val);
        if (rc < 0) {
            snprintf(err, errlen, "%s:%d: bad value for %s", path, lineno, key);
            fclose(f);
            return -1;
        }
        if (rc > 0) fprintf(stderr, "hue-ambient: %s:%d: unknown key %s ignored\n", path, lineno, key);
    }
    fclose(f);
    return 0;
}

int config_has_bridge(const ha_config *cfg)
{
    return cfg->bridge_ip[0] && cfg->app_key[0] && cfg->have_psk && cfg->area_id[0];
}

void config_set_channels(ha_config *cfg, const int *ids, const float (*xyz)[3], int count)
{
    ha_channel keep[HA_MAX_CHANNELS];
    int nkeep = cfg->channel_count;
    memcpy(keep, cfg->channels, sizeof(keep));
    if (count > HA_MAX_CHANNELS) count = HA_MAX_CHANNELS;
    for (int i = 0; i < count; i++) {
        ha_channel *c = &cfg->channels[i];
        memset(c, 0, sizeof(*c));
        c->id = ids[i];
        c->x = xyz[i][0];
        c->y = xyz[i][1];
        c->z = xyz[i][2];
        for (int k = 0; k < nkeep; k++) {
            if (keep[k].id == ids[i] && keep[k].has_zone) {
                c->has_zone = 1;
                c->u0 = keep[k].u0; c->v0 = keep[k].v0;
                c->u1 = keep[k].u1; c->v1 = keep[k].v1;
            }
        }
    }
    cfg->channel_count = count;
}

int config_save_bridge(const char *path, const ha_config *cfg, const char *client_hex,
                       char *err, size_t errlen)
{
    char pin[100] = "";
    if (cfg->have_cert_pin) {
        for (int i = 0; i < 32; i++) {
            char b[4];
            snprintf(b, sizeof(b), "%02X", cfg->cert_sha256[i]);
            if (i) strcat(pin, ":");
            strcat(pin, b);
        }
    }
    const char *keys[] = { "bridge_ip", "bridge_id", "app_key", "client_key", "area_id",
                           "bridge_cert_sha256" };
    const char *vals[] = { cfg->bridge_ip, cfg->bridge_id, cfg->app_key, client_hex,
                           cfg->area_id, pin };
    enum { NKEYS = 6 };
    int written[NKEYS] = { 0 };

    char tmp[300];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *out = fopen(tmp, "w");
    if (!out) {
        snprintf(err, errlen, "cannot write %s", tmp);
        return -1;
    }
    FILE *in = fopen(path, "r");
    if (in) {
        char line[512];
        int lineno = 0;
        while (fgets(line, sizeof(line), in)) {
            lineno++;
            char *s = line;
            if (lineno == 1 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB &&
                (unsigned char)s[2] == 0xBF)
                s += 3;
            char copy[512];
            snprintf(copy, sizeof(copy), "%s", s);
            char *t = trim(copy);
            char *eq = strchr(t, '=');
            int replaced = 0;
            if (*t && *t != '#' && *t != ';' && eq) {
                *eq = 0;
                char *key = trim(t);
                for (int k = 0; k < NKEYS; k++) {
                    if (!strcmp(key, keys[k])) {
                        if (!written[k]) fprintf(out, "%s = %s\n", keys[k], vals[k]);
                        written[k] = 1;
                        replaced = 1;
                    }
                }
            }
            if (!replaced) {
                /* Keep the line, normalising Windows line endings. */
                size_t len = strlen(s);
                while (len && (s[len - 1] == '\n' || s[len - 1] == '\r')) s[--len] = 0;
                fprintf(out, "%s\n", s);
            }
        }
        fclose(in);
    }
    int missing = 0;
    for (int k = 0; k < NKEYS; k++) missing += !written[k];
    if (missing) {
        fprintf(out, "\n# --- bridge: found and paired by Hue Ambient on the PS5. Keep private:\n"
                     "# these keys control your lights. Delete these lines to pair again. ---\n");
        for (int k = 0; k < NKEYS; k++)
            if (!written[k]) fprintf(out, "%s = %s\n", keys[k], vals[k]);
    }
    if (fclose(out) != 0 || rename(tmp, path) != 0) {
        remove(tmp);
        snprintf(err, errlen, "cannot write %s", path);
        return -1;
    }
    return 0;
}
