/**
 * wolf_data.c - wolf_data.h.
 *
 * Wolfenstein 3D, (C) 1992 Id Software, Inc.; Wolf4SDL (C) 2007-2011 Moritz "Ripper" Kroll; Intenseflow (C) 2010-2026
 * Fabian Greffrath. GPL, version 2 or any later one (LICENSE).
 */
#include "wolf_data.h"

#include <string.h>

const char *const wolf_file[WOLF_FILES] = {
    "VSWAP.WL1", "VGAGRAPH.WL1", "GAMEMAPS.WL1", "AUDIOT.WL1", "VGAHEAD.WL1", "VGADICT.WL1", "MAPHEAD.WL1", "AUDIOHED.WL1",
};

static uint32_t u16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

#define SIZE(f)             d->io.size(d->io.ctx, f)
#define READ(f, off, to, n) d->io.read(d->io.ctx, f, off, to, n)

void wolf_data_close(wolf_data_t *d) {
    if (d->swap) d->io.mem_free(d->io.ctx, d->swap);
    d->swap = NULL;
}

int wolf_data_open(wolf_data_t *d, const wolf_io_t *io, int *which) {
    uint8_t b[1156 + 4];
    memset(d, 0, sizeof *d);
    d->io = *io;
#define BAD(f, why) do { *which = (f); return (why); } while (0)
    static const uint8_t order[WOLF_FILES] = { WOLF_VSWAP, WOLF_VGAGRAPH, WOLF_GAMEMAPS, WOLF_AUDIOT, WOLF_VGAHEAD, WOLF_VGADICT, WOLF_MAPHEAD, WOLF_AUDIOHED };
    for (int i = 0; i < WOLF_FILES; i++) if (!SIZE(order[i])) BAD(order[i], WOLF_DATA_GONE);

    /* pictures */
    if (SIZE(WOLF_VGADICT) != 1024) BAD(WOLF_VGADICT, WOLF_DATA_NOT);
    if (!READ(WOLF_VGADICT, 0, b, 1020)) BAD(WOLF_VGADICT, WOLF_DATA_READ);
    for (int i = 0; i < 255; i++) for (int k = 0; k < 2; k++) {
        d->node[i][k] = (uint16_t)u16(b + i * 4 + k * 2);
        if (d->node[i][k] >= 256 + 255) BAD(WOLF_VGADICT, WOLF_DATA_NOT);
    }
    const uint32_t gfx = SIZE(WOLF_VGAGRAPH);
    if (SIZE(WOLF_VGAHEAD) < (WOLF_CHUNKS + 1) * 3) BAD(WOLF_VGAHEAD, WOLF_DATA_NOT);
    if (!READ(WOLF_VGAHEAD, 0, b, (WOLF_CHUNKS + 1) * 3)) BAD(WOLF_VGAHEAD, WOLF_DATA_READ);
    for (int i = 0; i <= WOLF_CHUNKS; i++) {
        d->chunk[i] = b[i * 3] | (uint32_t)b[i * 3 + 1] << 8 | (uint32_t)b[i * 3 + 2] << 16;
        if (d->chunk[i] > gfx && d->chunk[i] != 0xffffff) BAD(WOLF_VGAGRAPH, WOLF_DATA_GONE);
    }
    uint32_t n;
    uint8_t *table = wolf_chunk(d, 0, &n);
    if (!table) BAD(WOLF_VGAGRAPH, WOLF_DATA_READ);
    d->pics = (uint16_t)(n / 4 < 148 ? n / 4 : 148);
    for (int i = 0; i < d->pics; i++) { d->pic[i][0] = (uint16_t)u16(table + i * 4); d->pic[i][1] = (uint16_t)u16(table + i * 4 + 2); }
    d->io.mem_free(d->io.ctx, table);
    if (d->pics < 144 || d->pic[99 - 3][0] != 320 || d->pic[99 - 3][1] != 200 || d->pic[98 - 3][0] != 320 || d->pic[98 - 3][1] != 40)
        BAD(WOLF_VGAGRAPH, WOLF_DATA_NOT);              /* its title and its status bar are not where this game has them */

    /* levels */
    const uint32_t maps = SIZE(WOLF_GAMEMAPS);
    if (!READ(WOLF_MAPHEAD, 0, b, 2 + WOLF_MAPS * 4)) BAD(WOLF_MAPHEAD, WOLF_DATA_READ);
    d->rlew = (uint16_t)u16(b);
    for (int i = 0; i < WOLF_MAPS; i++) {
        uint8_t h[38];
        const uint32_t at = u32(b + 2 + i * 4);
        if (at > maps || maps - at < sizeof h) BAD(WOLF_MAPHEAD, WOLF_DATA_NOT);
        if (!READ(WOLF_GAMEMAPS, at, h, sizeof h)) BAD(WOLF_GAMEMAPS, WOLF_DATA_READ);
        d->map[i][0] = u32(h);
        d->map[i][1] = u32(h + 4);
        d->map[i][2] = u16(h + 12) | u16(h + 14) << 16;
        if (d->map[i][0] > maps || d->map[i][1] > maps || u16(h + 18) != 64 || u16(h + 20) != 64) BAD(WOLF_GAMEMAPS, WOLF_DATA_NOT);
        memcpy(d->name[i], h + 22, 15);
    }

    /* sound */
    const uint32_t audio = SIZE(WOLF_AUDIOT);
    if (SIZE(WOLF_AUDIOHED) < (WOLF_AUDIO + 1) * 4) BAD(WOLF_AUDIOHED, WOLF_DATA_NOT);
    if (!READ(WOLF_AUDIOHED, 0, b, (WOLF_AUDIO + 1) * 4)) BAD(WOLF_AUDIOHED, WOLF_DATA_READ);
    for (int i = 0; i <= WOLF_AUDIO; i++) {
        d->audio[i] = u32(b + i * 4);
        if (d->audio[i] > audio || (i && d->audio[i] < d->audio[i - 1])) BAD(WOLF_AUDIOHED, WOLF_DATA_NOT);
    }

    /* walls, figures */
    if (!READ(WOLF_VSWAP, 0, b, 6)) BAD(WOLF_VSWAP, WOLF_DATA_READ);
    d->pages = (uint16_t)u16(b);
    d->sprites = (uint16_t)u16(b + 2);
    d->sounds = (uint16_t)u16(b + 4);
    d->swapSize = SIZE(WOLF_VSWAP);
    if (d->sprites != 106 || d->sounds < d->sprites + 436 || d->pages <= d->sounds || d->swapSize < 6u + d->pages * 6u || d->swapSize > 2000000)
        BAD(WOLF_VSWAP, WOLF_DATA_NOT);
    /* its last piece ends where the file does: one that was cut off is not all there */
    uint8_t at[4], len[2];
    if (!READ(WOLF_VSWAP, 6u + (d->pages - 1u) * 4u, at, 4) || !READ(WOLF_VSWAP, 6u + d->pages * 4u + (d->pages - 1u) * 2u, len, 2)) BAD(WOLF_VSWAP, WOLF_DATA_READ);
    if (u32(at) + u16(len) > d->swapSize) BAD(WOLF_VSWAP, WOLF_DATA_GONE);
    return WOLF_DATA_OK;
#undef BAD
}

int wolf_data_swap(wolf_data_t *d) {
    d->swap = d->io.mem(d->io.ctx, d->swapSize);
    if (!d->swap) return WOLF_DATA_MEMORY;
    if (!READ(WOLF_VSWAP, 0, d->swap, d->swapSize)) { wolf_data_close(d); return WOLF_DATA_READ; }
    return WOLF_DATA_OK;
}

const uint8_t *wolf_page(const wolf_data_t *d, int page, int *len) {
    if (!d->swap || page < 0 || page >= d->pages) return NULL;
    const uint32_t at = u32(d->swap + 6 + page * 4), n = u16(d->swap + 6 + d->pages * 4 + page * 2);
    if (!at || at > d->swapSize || d->swapSize - at < n || !n) return NULL;
    if (len) *len = (int)n;
    else if (n < 4096) return NULL;                     /* (a wall: whole) */
    return d->swap + at;
}

uint8_t *wolf_chunk(wolf_data_t *d, int chunk, uint32_t *n) {
    if (chunk < 0 || chunk >= WOLF_CHUNKS || d->chunk[chunk] == 0xffffff) return NULL;
    int next = chunk + 1;
    while (next < WOLF_CHUNKS && d->chunk[next] == 0xffffff) next++;
    const uint32_t at = d->chunk[chunk], end = d->chunk[next];
    uint8_t in[512];
    if (end == 0xffffff || end < at + 4 || !READ(WOLF_VGAGRAPH, at, in, 4)) return NULL;
    const uint32_t want = u32(in);
    if (!want || want > 70000) return NULL;
    uint8_t *out = d->io.mem(d->io.ctx, want + 4);
    if (!out) return NULL;
    uint32_t got = 0, from = at + 4, have = 0, i = 0;
    unsigned node = 254;
    while (got < want) {
        if (i == have) {                                /* the next half KB of it */
            have = end - from < sizeof in ? end - from : (uint32_t)sizeof in;
            if (!have || !READ(WOLF_VGAGRAPH, from, in, have)) { d->io.mem_free(d->io.ctx, out); return NULL; }
            from += have;
            i = 0;
        }
        const unsigned byte = in[i++];
        for (int bit = 0; bit < 8 && got < want; bit++) {
            const unsigned to = d->node[node][(byte >> bit) & 1];
            if (to < 256) { out[got++] = (uint8_t)to; node = 254; }
            else node = to - 256;
        }
    }
    if (n) *n = want;
    return out;
}

/* Carmack's way: words, some of them "as many words as were there so far back" (0xA7), or "as at" (0xA8). */
static bool carmack(const uint8_t *in, uint32_t n, uint16_t *out, uint32_t words) {
    uint32_t i = 0, o = 0;
    while (o < words) {
        if (i + 2 > n) return false;
        uint32_t ch = u16(in + i);
        const uint32_t tag = ch >> 8, count = ch & 0xff;
        i += 2;
        if (tag != 0xa7 && tag != 0xa8) { out[o++] = (uint16_t)ch; continue; }
        if (i + 1 > n) return false;
        if (!count) { out[o++] = (uint16_t)(ch | in[i++]); continue; }     /* the tag itself is meant */
        uint32_t from;
        if (tag == 0xa7) {
            if (in[i] > o) return false;
            from = o - in[i++];
        } else {
            if (i + 2 > n) return false;
            from = u16(in + i);
            i += 2;
        }
        if (from >= o || count > words - o) return false;
        for (uint32_t k = 0; k < count; k++) out[o++] = out[from++];
    }
    return true;
}

static bool runs(const uint16_t *in, uint32_t n, uint16_t tag, uint16_t *out, uint32_t words) {
    uint32_t i = 0, o = 0;
    while (o < words) {
        if (i >= n) return false;
        if (in[i] != tag) { out[o++] = in[i++]; continue; }
        if (i + 3 > n || in[i + 1] > words - o) return false;
        for (uint32_t k = in[i + 1]; k; k--) out[o++] = in[i + 2];
        i += 3;
    }
    return true;
}

int wolf_map(wolf_data_t *d, int map, uint16_t *walls, uint16_t *things) {
    if (map < 0 || map >= WOLF_MAPS) return WOLF_DATA_NOT;
    for (int plane = 0; plane < 2; plane++) {
        const uint32_t len = d->map[map][2] >> (plane * 16) & 0xffff;
        uint8_t *in = d->io.mem(d->io.ctx, len + 4);
        if (!in) return WOLF_DATA_MEMORY;
        int r = WOLF_DATA_READ;
        uint16_t *mid = NULL;
        if (len > 4 && READ(WOLF_GAMEMAPS, d->map[map][plane], in, len)) {
            const uint32_t words = u16(in) / 2;         /* (its own length first, and after that the plane's) */
            r = WOLF_DATA_NOT;
            if (words > 1 && words < 3 * 4096) {
                mid = d->io.mem(d->io.ctx, words * 2);
                if (!mid) r = WOLF_DATA_MEMORY;
                else if (carmack(in + 2, len - 2, mid, words) && runs(mid + 1, words - 1, d->rlew, plane ? things : walls, 4096)) r = WOLF_DATA_OK;
            }
        }
        if (mid) d->io.mem_free(d->io.ctx, mid);
        d->io.mem_free(d->io.ctx, in);
        if (r != WOLF_DATA_OK) return r;
    }
    return WOLF_DATA_OK;
}
