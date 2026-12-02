#ifndef HA_HUE_REST_H
#define HA_HUE_REST_H

#include <stddef.h>

#include <stdint.h>

#include "config.h"

/* Negative results of the calls below. */
#define HUE_ERR_NET  (-1)   /* no connection, TLS or I/O failure: maybe the IP changed */
#define HUE_ERR_PIN  (-2)   /* something answered, but not the paired bridge */
#define HUE_ERR_HTTP (-3)   /* the bridge answered with an error status */

/*
 * One HTTPS request to the bridge's CLIP v2 API. Sends the
 * hue-application-key header. When the config has a pinned certificate,
 * the bridge's certificate must match it. Returns the HTTP status (>0), or
 * -1 with err filled. The response body (truncated to body_cap - 1) goes to
 * body when given.
 */
int hue_rest(const ha_config *cfg, const char *method, const char *path,
             const char *json, char *body, size_t body_cap, char *err, size_t errlen);

/*
 * Same, with the connect timeout chosen by the caller, and the SHA-256 of
 * the bridge certificate copied to cert_out (32 bytes) when given. The
 * hue-application-key header is only sent when cfg->app_key is set.
 */
int hue_rest_ex(const ha_config *cfg, const char *method, const char *path, const char *json,
                char *body, size_t body_cap, uint8_t *cert_out, int timeout_ms,
                char *err, size_t errlen);

/* PUT {"action":"start"|"stop"} on the entertainment area. 0, or a HUE_ERR_*. */
int hue_area_action(const ha_config *cfg, const char *action, char *err, size_t errlen);

/* 1 if the area reports "status": "active", 0 if not, -1 if unknown. */
int hue_area_active(const ha_config *cfg, char *err, size_t errlen);

#endif
