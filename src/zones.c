#include "zones.h"

#include <math.h>
#include <string.h>

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

void zones_init(ha_zones *z, const ha_config *cfg)
{
    memset(z, 0, sizeof(*z));
    float half = cfg->zone_size * 0.5f;
    for (int i = 0; i < cfg->channel_count; i++) {
        const ha_channel *c = &cfg->channels[i];
        z->channel[i] = c->id;
        if (c->has_zone) {
            z->u0[i] = c->u0; z->v0[i] = c->v0;
            z->u1[i] = c->u1; z->v1[i] = c->v1;
            continue;
        }
        float a = cfg->vertical_axis == 'y' ? c->y : c->z;
        float u = (clampf(c->x, -1, 1) + 1) * 0.5f;
        float v = (1 - clampf(a, -1, 1)) * 0.5f;
        /* Keep the full box size by sliding it inside the frame. */
        float cu = clampf(u, half, 1 - half), cv = clampf(v, half, 1 - half);
        z->u0[i] = clampf(cu - half, 0, 1); z->u1[i] = clampf(cu + half, 0, 1);
        z->v0[i] = clampf(cv - half, 0, 1); z->v1[i] = clampf(cv + half, 0, 1);
    }
    z->count = cfg->channel_count;
}

static float g_crop_top = 0, g_crop_bottom = 1;

void zones_last_crop(float *top, float *bottom)
{
    *top = g_crop_top;
    *bottom = g_crop_bottom;
}

/* Rows that are not black bars. Looks at a sparse grid of the luma plane. */
static void find_picture_rows(const ha_frame *f, int *top, int *bottom)
{
    int black = f->full_range ? 12 : 26;
    int step_x = f->width / 64 > 0 ? f->width / 64 : 1;
    int limit = f->height / 4;  /* bars thicker than this are picture, not bars */

    *top = 0;
    *bottom = f->height;
    for (int y = 0; y < limit; y += 2) {
        const uint8_t *row = f->y + (size_t)y * (size_t)f->y_stride;
        int bright = 0, n = 0;
        for (int x = step_x / 2; x < f->width; x += step_x, n++) bright += row[x] > black;
        if (bright * 20 > n) break;  /* more than 5% of the row is lit */
        *top = y + 2;
    }
    for (int y = f->height - 1; y >= f->height - limit; y -= 2) {
        const uint8_t *row = f->y + (size_t)y * (size_t)f->y_stride;
        int bright = 0, n = 0;
        for (int x = step_x / 2; x < f->width; x += step_x, n++) bright += row[x] > black;
        if (bright * 20 > n) break;
        *bottom = y - 1;
    }
    if (*bottom - *top < f->height / 4) {  /* a dark scene, not bars */
        *top = 0;
        *bottom = f->height;
    }
}

void zones_measure(const ha_zones *z, const ha_frame *f, int letterbox, float rgb[][3])
{
    int top = 0, bottom = f->height;
    if (letterbox) find_picture_rows(f, &top, &bottom);
    g_crop_top = (float)top / (float)f->height;
    g_crop_bottom = (float)bottom / (float)f->height;
    float rows = (float)(bottom - top);

    /* Roughly 240 samples across the full width, whatever the resolution. */
    int step = f->width / 240;
    if (step < 2) step = 2;
    step &= ~1;  /* even, so luma and chroma samples line up */

    /* BT.709 (the encoder's colour space for HD); video or full range. */
    const float ky = f->full_range ? 1.0f : 255.0f / 219.0f;
    const float kc = f->full_range ? 1.0f : 255.0f / 224.0f;
    const float yoff = f->full_range ? 0.0f : 16.0f;

    for (int i = 0; i < z->count; i++) {
        int x0 = (int)(z->u0[i] * (float)f->width), x1 = (int)(z->u1[i] * (float)f->width);
        int y0 = top + (int)(z->v0[i] * rows), y1 = top + (int)(z->v1[i] * rows);
        x0 &= ~1; y0 &= ~1;
        double sr = 0, sg = 0, sb = 0, sw = 0;
        for (int y = y0; y < y1; y += step) {
            const uint8_t *yr = f->y + (size_t)y * (size_t)f->y_stride;
            const uint8_t *ur = f->u + (size_t)(y / 2) * (size_t)f->u_stride;
            const uint8_t *vr = f->v + (size_t)(y / 2) * (size_t)f->v_stride;
            for (int x = x0; x < x1; x += step) {
                float Y = ((float)yr[x] - yoff) * ky;
                float U = ((float)ur[x / 2] - 128.0f) * kc;
                float V = ((float)vr[x / 2] - 128.0f) * kc;
                float r = clampf((Y + 1.5748f * V) / 255.0f, 0, 1);
                float g = clampf((Y - 0.1873f * U - 0.4681f * V) / 255.0f, 0, 1);
                float b = clampf((Y + 1.8556f * U) / 255.0f, 0, 1);
                float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b));
                /* Colourful pixels weigh up to 5x a grey one. */
                float w = 0.25f + (mx - mn);
                sr += r * w; sg += g * w; sb += b * w; sw += w;
            }
        }
        if (sw > 0) {
            rgb[i][0] = (float)(sr / sw);
            rgb[i][1] = (float)(sg / sw);
            rgb[i][2] = (float)(sb / sw);
        } else {
            rgb[i][0] = rgb[i][1] = rgb[i][2] = 0;
        }
    }
}
