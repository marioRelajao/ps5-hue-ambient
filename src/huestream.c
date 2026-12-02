#include "huestream.h"

#include <string.h>

size_t huestream_build(uint8_t *out, size_t cap, uint8_t seq, const char *area_id,
                       const hs_color *colors, int count)
{
    if (!out || !area_id || strlen(area_id) != 36) return 0;
    if (count < 0 || count > HUESTREAM_MAX_CHANNELS) return 0;
    size_t len = HUESTREAM_HEADER_LEN + 7u * (size_t)count;
    if (cap < len) return 0;

    memcpy(out, "HueStream", 9);
    out[9] = 0x02;   /* major */
    out[10] = 0x00;  /* minor */
    out[11] = seq;
    out[12] = 0x00;
    out[13] = 0x00;
    out[14] = 0x00;  /* RGB */
    out[15] = 0x00;
    memcpy(out + 16, area_id, 36);

    uint8_t *p = out + HUESTREAM_HEADER_LEN;
    for (int i = 0; i < count; i++) {
        p[0] = colors[i].channel;
        p[1] = (uint8_t)(colors[i].r >> 8);
        p[2] = (uint8_t)(colors[i].r);
        p[3] = (uint8_t)(colors[i].g >> 8);
        p[4] = (uint8_t)(colors[i].g);
        p[5] = (uint8_t)(colors[i].b >> 8);
        p[6] = (uint8_t)(colors[i].b);
        p += 7;
    }
    return len;
}
