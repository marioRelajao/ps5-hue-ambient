#ifndef HA_HUESTREAM_H
#define HA_HUESTREAM_H

#include <stddef.h>
#include <stdint.h>

/*
 * HueStream v2 packet (Hue Entertainment API, CLIP v2):
 *
 *   "HueStream"            9 bytes, ASCII
 *   version                2 bytes, 0x02 0x00
 *   sequence id            1 byte (ignored by the bridge)
 *   reserved               2 bytes, 0
 *   color space            1 byte, 0x00 = RGB, 0x01 = XY + brightness
 *   reserved               1 byte, 0
 *   entertainment area id  36 bytes, ASCII UUID
 *   then per channel:      channel id (1 byte) + 3 x uint16 big-endian
 *
 * At most 20 channels per packet.
 */

#define HUESTREAM_HEADER_LEN   52
#define HUESTREAM_MAX_CHANNELS 20
#define HUESTREAM_MAX_LEN      (HUESTREAM_HEADER_LEN + 7 * HUESTREAM_MAX_CHANNELS)

typedef struct hs_color {
    uint8_t  channel;
    uint16_t r, g, b;
} hs_color;

/* Builds a packet into out. Returns its length, or 0 on bad input. */
size_t huestream_build(uint8_t *out, size_t cap, uint8_t seq, const char *area_id,
                       const hs_color *colors, int count);

#endif
