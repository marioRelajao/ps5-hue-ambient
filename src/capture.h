#ifndef HA_CAPTURE_H
#define HA_CAPTURE_H

#include <stddef.h>
#include <stdint.h>

#include "config.h"

/* One decoded picture, 8-bit planar YUV 4:2:0. Valid only during the callback. */
typedef struct ha_frame {
    int width, height;
    const uint8_t *y, *u, *v;
    int y_stride, u_stride, v_stride;
    int full_range;     /* 0: video range (16-235), 1: full range */
    uint64_t time_ms;
} ha_frame;

/* Called from the backend's thread for each new picture. */
typedef void (*ha_frame_cb)(const ha_frame *frame, void *user);

typedef struct ha_capture {
    const char *name;
    int  (*start)(const ha_config *cfg, ha_frame_cb cb, void *user);
    void (*stop)(void);
    int  (*failed)(void);   /* gave up for good (e.g. encoder locked until reboot) */
} ha_capture;

extern const ha_capture ha_capture_test;   /* synthetic colours, no decoder */
#ifdef HA_HAVE_DECODER
extern const ha_capture ha_capture_file;   /* loops an Annex-B .h264 through the decoder */
#endif
#ifdef HA_HAVE_GLINT
extern const ha_capture ha_capture_glint;  /* console encoder via Glint's backend */
#endif

const ha_capture *capture_by_name(const char *name);

/* Annex-B helpers shared by the H.264 backends. */
int h264_has_idr(const uint8_t *data, size_t len);

#endif
