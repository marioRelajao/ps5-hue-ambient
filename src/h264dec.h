#ifndef HA_H264DEC_H
#define HA_H264DEC_H

#include <stddef.h>
#include <stdint.h>

#include "capture.h"

/*
 * Thin libavcodec wrapper tuned for "a few keyframes per second":
 * no loop filter, fast flags, low delay, so a picture comes out of
 * every IDR access unit that goes in.
 */
typedef struct h264dec h264dec;

h264dec *h264dec_open(int threads);

/*
 * Decodes one access unit (Annex-B, SPS/PPS included or sent earlier).
 * Returns 1 and fills *out when a picture is ready, 0 when not, -1 on error.
 * out's planes stay valid until the next call.
 */
int h264dec_decode(h264dec *d, const uint8_t *data, size_t len, ha_frame *out);

void h264dec_close(h264dec *d);

#endif
