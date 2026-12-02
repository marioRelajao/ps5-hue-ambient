#ifndef HA_CONFIG_H
#define HA_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#define HA_MAX_CHANNELS 20

typedef struct ha_channel {
    int   id;               /* entertainment channel id */
    float x, y, z;          /* position in the area, each -1..1 */
    int   has_zone;         /* zone.<id> given: use it instead of the position */
    float u0, v0, u1, v1;   /* screen rectangle, 0..1, origin top-left */
} ha_channel;

typedef struct ha_config {
    /* Bridge and credentials: written by the payload's own setup (or tools/pair.*). */
    char     bridge_ip[64];
    char     bridge_id[32];          /* e.g. 001788FFFE0A1B2C */
    uint16_t rest_port;          /* 443 */
    uint16_t dtls_port;          /* 2100 */
    char     app_key[96];        /* hue-application-key, also the DTLS PSK identity */
    uint8_t  psk[16];            /* clientkey, decoded */
    int      have_psk;
    char     area_id[37];        /* entertainment_configuration id */
    uint8_t  cert_sha256[32];    /* pinned bridge certificate */
    int      have_cert_pin;
    char     area_choice[96];    /* "area = <name or id>": which area setup picks */

    /* Setup. */
    char     discovery_subnet[32];   /* a.b.c.d/nn to scan; empty = the PS5's own network */
    int      pair_timeout_s;         /* how long to wait for the link button */

    ha_channel channels[HA_MAX_CHANNELS];
    int        channel_count;

    /* Capture. */
    char     capture[16];        /* glint | test | file */
    char     capture_file[256];  /* file backend: Annex-B H.264 to loop */
    uint32_t capture_bitrate;    /* encoder bitrate, bit/s (fixed per boot) */
    int      decode_threads;
    float    sample_hz;          /* frames decoded per second */
    int      hfr_off;            /* turn 120 Hz Output off while running */

    /* Look. */
    float    stream_hz;          /* packets per second to the bridge */
    float    smoothing_ms;       /* time constant of the colour filter */
    float    brightness;         /* 0..1 scale */
    float    min_brightness;     /* floor so dark scenes keep a glow, 0..1 */
    float    saturation;         /* 1 = unchanged */
    float    gamma;              /* applied to the averaged colour */
    float    zone_size;          /* size of a sampled box, fraction of the frame */
    char     vertical_axis;      /* 'z' (height) or 'y' (front/back) maps to screen rows */
    int      letterbox;          /* ignore black bars at top and bottom */

    int      idle_timeout_s;     /* no frames this long: pause the stream */
    int      area_check_s;       /* how often to confirm the area is still ours */
} ha_config;

void config_defaults(ha_config *cfg);

/*
 * Loads key = value lines on top of the defaults. 0 on success, 1 if the
 * file does not exist (not an error: setup creates it), -1 on a bad line.
 */
int config_load(const char *path, ha_config *cfg, char *err, size_t errlen);

/* The bridge, keys and area are all known. */
int config_has_bridge(const ha_config *cfg);

/*
 * Writes the bridge lines (bridge_ip, bridge_id, app_key, client_key,
 * area_id, bridge_cert_sha256) into the file, replacing those keys where
 * they are and appending the rest; every other line stays as it was.
 * client_hex is the client key as 32 hex digits. 0 on success.
 */
int config_save_bridge(const char *path, const ha_config *cfg, const char *client_hex,
                       char *err, size_t errlen);

/* Replaces the channel positions (from the bridge), keeping zone.<id> overrides. */
void config_set_channels(ha_config *cfg, const int *ids, const float (*xyz)[3], int count);

/* Parses "AB:CD:..." or "abcd..." (64 hex digits) into 32 bytes. */
int parse_hex_bytes(const char *text, uint8_t *out, size_t want);

#endif
