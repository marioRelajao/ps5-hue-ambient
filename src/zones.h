#ifndef HA_ZONES_H
#define HA_ZONES_H

#include "capture.h"
#include "config.h"

/*
 * One screen rectangle per entertainment channel. By default it comes from
 * the channel's position in the room: x (left/right) picks the column and
 * z (height, or y if vertical_axis = y) picks the row, so a lamp to the left
 * of the TV follows the left edge of the picture. zone.<id> in config.ini
 * overrides it.
 */
typedef struct ha_zones {
    int   count;
    int   channel[HA_MAX_CHANNELS];
    float u0[HA_MAX_CHANNELS], v0[HA_MAX_CHANNELS];
    float u1[HA_MAX_CHANNELS], v1[HA_MAX_CHANNELS];
} ha_zones;

void zones_init(ha_zones *z, const ha_config *cfg);

/*
 * Averages each zone of the frame into rgb[i] (0..1, display-referred).
 * Saturated pixels count more than grey ones, so a red car on a grey road
 * still reads as red. When letterbox is set, black bars at top and bottom
 * are detected and left out.
 */
void zones_measure(const ha_zones *z, const ha_frame *f, int letterbox, float rgb[][3]);

/* Last detected picture rows (for the log): top and bottom, 0..1. */
void zones_last_crop(float *top, float *bottom);

#endif
