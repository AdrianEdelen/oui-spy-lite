/**
 * wolf_cast.c - what a man sees: 320 rays from his eye through the level, tile by tile, until each runs into a wall.
 * The tiles they pass are the ones he sees, which the game itself asks for (wolf_sim.c); the walls they end at are the
 * picture (wolf_view.c).
 *
 * WL_DRAW's AsmRefresh, line by line, doors, moving walls and all. Wolfenstein 3D, (C) 1992 Id Software, Inc.;
 * Wolf4SDL (C) 2007-2011 Moritz "Ripper" Kroll; Intenseflow (C) 2010-2026 Fabian Greffrath. GPL, version 2 or any
 * later one (LICENSE).
 */
#include <string.h>

#include "wolf_sim.h"

#define FOCAL    0x5700
#define DOORS    98                     /* the doors' pictures, from this page on */

extern const int16_t wolf_ray[WOLF_WIDE], wolf_ray_demo[WOLF_WIDE_DEMO];

/* CalcProjection's sums for the two. */
const wolf_lens_t wolf_lens = { WOLF_WIDE, WOLF_WIDE / 2 - 1, WOLF_WIDE / 10, 218, 65536 * 218 / 64, wolf_ray };
const wolf_lens_t wolf_lens_demo = { WOLF_WIDE_DEMO, WOLF_WIDE_DEMO / 2 - 1, WOLF_WIDE_DEMO / 10, 207, 65536 * 207 / 64, wolf_ray_demo };

static inline int32_t mul(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b + 0x8000) >> 16); }

#define SEE(spot) (spots->is[(spot) >> 6][((spot) >> 5) & 1] |= 1u << ((spot) & 31))

void __attribute__((optimize("O2"))) wolf_cast(const wolf_t *w, const wolf_eye_t *eye, const wolf_lens_t *lens, wolf_spots_t *spots, wolf_post_t *posts) {
    const uint8_t *tile = &w->tile[0][0];
    const int32_t viewcos = wolf_sin[eye->angle + 90], viewsin = wolf_sin[eye->angle];
    const int32_t viewx = eye->x - mul(FOCAL, viewcos), viewy = eye->y + mul(FOCAL, viewsin);
    const int16_t focaltx = (int16_t)(viewx >> 16), focalty = (int16_t)(viewy >> 16);
    const int32_t xdown = viewx & 0xffff, xup = 0x10000 - xdown, ydown = viewy & 0xffff, yup = 0x10000 - ydown;
    const int mid = eye->angle * 10;
    const int dir = w->pwalldir, pos = w->pwallpos;
    const bool inside = focaltx >= 0 && focaltx < 64 && focalty >= 0 && focalty < 64 && w->tile[focaltx][focalty] == 64;

    memset(spots, 0, sizeof *spots);
    for (int pix = 0; pix < lens->wide; pix++) {
        int angl = mid + lens->ray[pix];
        if (angl < 0) angl += WOLF_FINE;
        if (angl >= WOLF_FINE) angl -= WOLF_FINE;
        int xt, yt;                     /* a tile further, each way */
        int32_t xstep, ystep, xpart, ypart;
        if (angl < 900) { xt = 1; yt = -1; xstep = wolf_tan[899 - angl]; ystep = -wolf_tan[angl]; xpart = xup; ypart = ydown; }
        else if (angl < 1800) { xt = -1; yt = -1; xstep = -wolf_tan[angl - 900]; ystep = -wolf_tan[1799 - angl]; xpart = xdown; ypart = ydown; }
        else if (angl < 2700) { xt = -1; yt = 1; xstep = -wolf_tan[2699 - angl]; ystep = wolf_tan[angl - 1800]; xpart = xdown; ypart = yup; }
        else { xt = 1; yt = 1; xstep = wolf_tan[angl - 2700]; ystep = wolf_tan[3599 - angl]; xpart = xup; ypart = yup; }

        int32_t yi = mul(ystep, xpart) + viewy, xi = mul(xstep, ypart) + viewx;
        int16_t xtile = (int16_t)(focaltx + xt), ytile = (int16_t)(focalty + yt);
        uint16_t xspot = (uint16_t)((xtile << 6) + ((uint32_t)yi >> 16));
        uint16_t yspot = (uint16_t)((((uint32_t)xi >> 16) << 6) + ytile);
        int32_t texdelta = 0;
        int hit = 0;
        enum { V_WALL, H_WALL, V_DOOR, H_DOOR, OPEN } what = OPEN;

        if (inside) {                   /* he stands where a pushed wall has just been: its back may be in front of him */
            if ((dir == WOLF_E && xt == 1) || (dir == WOLF_W && xt == -1)) {
                const int32_t b = yi - ((ystep * (64 - pos)) >> 6);
                if ((b >> 16) == focalty) {
                    xi = dir == WOLF_E ? (focaltx << 16) + (pos << 10) : (focaltx << 16) - WOLF_TILE + ((64 - pos) << 10);
                    yi = b; ytile = (int16_t)(yi >> 16); hit = w->pwalltile; what = V_WALL;
                    goto done;
                }
            } else if ((dir == WOLF_S && yt == 1) || (dir == WOLF_N && yt == -1)) {
                const int32_t b = xi - ((xstep * (64 - pos)) >> 6);
                if ((b >> 16) == focaltx) {
                    xi = b;
                    yi = dir == WOLF_S ? (focalty << 16) + (pos << 10) : (focalty << 16) - WOLF_TILE + ((64 - pos) << 10);
                    xtile = (int16_t)(xi >> 16); hit = w->pwalltile; what = H_WALL;
                    goto done;
                }
            }
        }

        for (;;) {                      /* the walls it passes to its side ... */
            if (yt == -1 && (yi >> 16) <= ytile) goto horiz;
            if (yt == 1 && (yi >> 16) >= ytile) goto horiz;
vert:
            if ((uint32_t)yi > WOLF_SIZE * 65536u - 1 || (uint16_t)xtile >= WOLF_SIZE) goto done;       /* out of the level */
            if (xspot >= WOLF_SIZE * WOLF_SIZE) goto done;
            hit = tile[xspot];
            if (hit) {
                if (hit & 0x80) {
                    const int32_t b = yi + (ystep >> 1);
                    if ((b >> 16) != (yi >> 16) || (uint16_t)b < w->doorpos[hit & 0x7f]) goto passvert;
                    yi = b; xi = (xtile << 16) | 0x8000; ytile = (int16_t)(yi >> 16); what = V_DOOR;
                } else if (hit != 64) {
                    xi = xtile << 16; ytile = (int16_t)(yi >> 16); what = V_WALL;
                } else if (dir == WOLF_W || dir == WOLF_E) {
                    const int norm = dir == WOLF_W ? 64 - pos : pos, inv = 64 - norm;
                    const bool first = xtile == w->pwallx && ((uint32_t)yi >> 16) == w->pwally;
                    const bool far = (dir == WOLF_E) == first;
                    const int32_t b = yi + ((ystep * (far ? norm : inv)) >> 6);
                    if ((b >> 16) != (yi >> 16)) goto passvert;
                    xi = (xtile << 16) + (far ? WOLF_TILE : 0) - (inv << 10);
                    yi = b; ytile = (int16_t)(yi >> 16); hit = w->pwalltile; what = V_WALL;
                } else {
                    const int32_t p = (dir == WOLF_N ? 64 - pos : pos) << 10, part = (uint16_t)yi;
                    const bool first = ((uint32_t)yi >> 16) == w->pwally && xtile == w->pwallx;
                    if ((dir == WOLF_S && part < p) || (dir == WOLF_N && part > p)) {
                        if (first) {
                            if ((dir == WOLF_S && part + ystep < p) || (dir == WOLF_N && part + ystep > p)) goto passvert;
                            yi = (int32_t)((uint32_t)yi & 0xffff0000u) + p - (dir == WOLF_S ? 0 : WOLF_TILE);
                            xi -= (xstep * (64 - pos)) >> 6; xtile = (int16_t)(xi >> 16); what = H_WALL;
                        } else {
                            texdelta = -p; xi = xtile << 16; ytile = (int16_t)(yi >> 16); what = V_WALL;
                        }
                    } else if (first) {
                        texdelta = -p; xi = xtile << 16; ytile = (int16_t)(yi >> 16); what = V_WALL;
                    } else {
                        if ((dir == WOLF_S && part + ystep > p) || (dir == WOLF_N && part + ystep < p)) goto passvert;
                        yi = (int32_t)((uint32_t)yi & 0xffff0000u) + ((dir == WOLF_S ? pos - 64 : 64 - pos) * 1024);
                        xi -= (xstep * pos) >> 6; xtile = (int16_t)(xi >> 16); what = H_WALL;
                    }
                    hit = w->pwalltile;
                }
                goto done;
            }
passvert:
            SEE(xspot);
            xtile += xt; yi += ystep;
            xspot = (uint16_t)((xtile << 6) + ((uint32_t)yi >> 16));
        }
        for (;;) {                      /* ... and the ones ahead */
            if (xt == -1 && (xi >> 16) <= xtile) goto vert;
            if (xt == 1 && (xi >> 16) >= xtile) goto vert;
horiz:
            if ((uint32_t)xi > WOLF_SIZE * 65536u - 1 || (uint16_t)ytile >= WOLF_SIZE) goto done;
            if (yspot >= WOLF_SIZE * WOLF_SIZE) goto done;
            hit = tile[yspot];
            if (hit) {
                if (hit & 0x80) {
                    const int32_t b = xi + (xstep >> 1);
                    if ((b >> 16) != (xi >> 16) || (uint16_t)b < w->doorpos[hit & 0x7f]) goto passhoriz;
                    xi = b; yi = (ytile << 16) + 0x8000; xtile = (int16_t)(xi >> 16); what = H_DOOR;
                } else if (hit != 64) {
                    yi = ytile << 16; xtile = (int16_t)(xi >> 16); what = H_WALL;
                } else if (dir == WOLF_N || dir == WOLF_S) {
                    const int norm = dir == WOLF_N ? 64 - pos : pos, inv = 64 - norm;
                    const bool first = ytile == w->pwally && ((uint32_t)xi >> 16) == w->pwallx;
                    const bool far = (dir == WOLF_S) == first;
                    const int32_t b = xi + ((xstep * (far ? norm : inv)) >> 6);
                    if ((b >> 16) != (xi >> 16)) goto passhoriz;
                    yi = (ytile << 16) + (far ? WOLF_TILE : 0) - (inv << 10);
                    xi = b; xtile = (int16_t)(xi >> 16); hit = w->pwalltile; what = H_WALL;
                } else {
                    const int32_t p = (dir == WOLF_W ? 64 - pos : pos) << 10, part = (uint16_t)xi;
                    const bool first = ((uint32_t)xi >> 16) == w->pwallx && ytile == w->pwally;
                    if ((dir == WOLF_E && part < p) || (dir == WOLF_W && part > p)) {
                        if (first) {
                            if ((dir == WOLF_E && part + xstep < p) || (dir == WOLF_W && part + xstep > p)) goto passhoriz;
                            xi = (int32_t)((uint32_t)xi & 0xffff0000u) + p - (dir == WOLF_E ? 0 : WOLF_TILE);
                            yi -= (ystep * (64 - pos)) >> 6; ytile = (int16_t)(yi >> 16); what = V_WALL;
                        } else {
                            texdelta = -p; yi = ytile << 16; xtile = (int16_t)(xi >> 16); what = H_WALL;
                        }
                    } else if (first) {
                        texdelta = -p; yi = ytile << 16; xtile = (int16_t)(xi >> 16); what = H_WALL;
                    } else {
                        if ((dir == WOLF_E && part + xstep > p) || (dir == WOLF_W && part + xstep < p)) goto passhoriz;
                        xi = (int32_t)((uint32_t)xi & 0xffff0000u) + ((dir == WOLF_E ? pos - 64 : 64 - pos) * 1024);
                        yi -= (ystep * pos) >> 6; ytile = (int16_t)(yi >> 16); what = V_WALL;
                    }
                    hit = w->pwalltile;
                }
                goto done;
            }
passhoriz:
            SEE(yspot);
            ytile += yt; xi += xstep;
            yspot = (uint16_t)((((uint32_t)xi >> 16) << 6) + ytile);
        }
done:
        if (!posts) continue;
        wolf_post_t *const post = &posts[pix];
        int page = 255, column = 0;
        switch (what) {
            case V_WALL:
                column = ((yi + texdelta) >> 10) & 63;
                if (xt == -1) { column = 63 - column; xi += WOLF_TILE; }
                if ((hit & 0x40) && (w->tile[(xtile - xt) & 63][(yi >> 16) & 63] & 0x80)) page = DOORS + 3;
                else page = ((hit & 0x3f) - 1) * 2 + 1;
                break;
            case H_WALL:
                column = ((xi + texdelta) >> 10) & 63;
                if (yt == -1) yi += WOLF_TILE; else column = 63 - column;
                if ((hit & 0x40) && (w->tile[(xi >> 16) & 63][(ytile - yt) & 63] & 0x80)) page = DOORS + 2;
                else page = ((hit & 0x3f) - 1) * 2;
                break;
            case V_DOOR:
            case H_DOOR: {
                const int d = hit & 0x3f, lock = w->door[d].lock;
                column = (((what == V_DOOR ? yi : xi) - w->doorpos[d]) >> 10) & 63;
                page = DOORS + (what == V_DOOR) + (lock == 0 ? 0 : lock <= 4 ? 6 : 4);
                break;
            }
            default: break;
        }
        int32_t z = mul(xi - viewx, viewcos) - mul(yi - viewy, viewsin);
        if (z < WOLF_MAN) z = WOLF_MAN;
        post->height = (uint16_t)(lens->tall / (z >> 8));
        post->page = (uint8_t)page;
        post->column = (uint8_t)column;
    }
}
