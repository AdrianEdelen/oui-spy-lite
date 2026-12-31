/* map_jpeg.cpp - map_jpeg.h. The ROM's TJpgDec (the one esp_jpg_decode wraps), called straight,
 * with the session in the caller's buffer instead of esp_jpg_decode's one static pool. */
#include "map_jpeg.h"

#include <string.h>

#include "esp32s3/rom/tjpgd.h"

namespace {

struct Session {
    const uint8_t *src;
    size_t n, at;
    uint16_t *img;
    int w, h;
    const uint8_t *lut;
};

static inline uint16_t swapped565(uint8_t r, uint8_t g, uint8_t b)
{
    const uint16_t c = (uint16_t)(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
    return (uint16_t)((c >> 8) | (c << 8));
}

/* The decoder's input: the next len bytes into buf, or skipped (buf null). */
static UINT input(JDEC *jd, BYTE *buf, UINT len)
{
    Session *s = (Session *)jd->device;
    if (s->at >= s->n) return 0;
    if (len > s->n - s->at) len = (UINT)(s->n - s->at);
    if (buf) memcpy(buf, s->src + s->at, len);
    s->at += len;
    return len;
}

/* A block of RGB888 out of the decoder: into the tile, clipped to it. */
static UINT output(JDEC *jd, void *bitmap, JRECT *rect)
{
    Session *s = (Session *)jd->device;
    const int bw = rect->right - rect->left + 1;
    const uint8_t *row = (const uint8_t *)bitmap;
    for (int y = rect->top; y <= rect->bottom; ++y, row += bw * 3) {
        if (y >= s->h) break;
        uint16_t *d = s->img + (size_t)y * s->w;
        const uint8_t *p = row;
        const int xe = rect->right < s->w - 1 ? rect->right : s->w - 1;
        if (s->lut)
            for (int x = rect->left; x <= xe; ++x, p += 3) d[x] = swapped565(s->lut[p[0]], s->lut[p[1]], s->lut[p[2]]);
        else
            for (int x = rect->left; x <= xe; ++x, p += 3) d[x] = swapped565(p[0], p[1], p[2]);
    }
    return 1;
}

}  // namespace

bool map_jpeg_decode(const uint8_t *src, size_t n, uint16_t *img, int w, int h, const uint8_t *lut, void *work)
{
    if (!src || !n || !img || !work) return false;
    Session s = { src, n, 0, img, w, h, lut };
    JDEC jd;
    if (jd_prepare(&jd, input, work, MAP_JPEG_WORK, &s) != JDR_OK) return false;
    return jd_decomp(&jd, output, 0) == JDR_OK;
}
