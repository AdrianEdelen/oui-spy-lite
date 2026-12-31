/**
 * wolf_view.c - wolf_view.h.
 *
 * Wolfenstein 3D, (C) 1992 Id Software, Inc.; Wolf4SDL (C) 2007-2011 Moritz "Ripper" Kroll; Intenseflow (C) 2010-2026
 * Fabian Greffrath. GPL, version 2 or any later one (LICENSE).
 */
#include "wolf_view.h"

#include <string.h>

#include "wolf_gfx.h"

static inline uint32_t u16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static inline int32_t mul(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b + 0x8000) >> 16); }

/* ------------------------------------------------------------------ pictures, letters */

void wolf_art_free(wolf_art_t *a) {
    for (int i = 0; i < WOLF_CHUNKS; i++) if (a->at[i]) { a->d->io.mem_free(a->d->io.ctx, a->at[i]); a->at[i] = NULL; }
}

const uint8_t *wolf_pic(wolf_art_t *a, int chunk, int *wide, int *tall) {
    if (chunk < WOLF_PICS || chunk >= WOLF_PICS + a->d->pics) return NULL;
    const int w = a->d->pic[chunk - WOLF_PICS][0], h = a->d->pic[chunk - WOLF_PICS][1];
    *wide = w;
    *tall = h;
    if (a->at[chunk]) return a->at[chunk];
    uint32_t n;
    uint8_t *in = wolf_chunk(a->d, chunk, &n);
    uint8_t *out = in && w > 0 && !(w & 3) && h > 0 && n == (uint32_t)w * (uint32_t)h ? a->d->io.mem(a->d->io.ctx, n) : NULL;
    if (!out) {
        if (in) a->d->io.mem_free(a->d->io.ctx, in);
        a->failed = true;
        return NULL;
    }
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)                 /* (four planes, as a VGA card wanted them) */
        out[y * w + x] = in[(x & 3) * (w / 4 * h) + y * (w / 4) + (x >> 2)];
    a->d->io.mem_free(a->d->io.ctx, in);
    return a->at[chunk] = out;
}

void wolf_put(wolf_art_t *a, const wolf_sheet_t *s, int chunk, int x, int y, int clear) {
    int w, h;
    const uint8_t *p = wolf_pic(a, chunk, &w, &h);
    if (!p) return;
    const int x0 = x < 0 ? -x : 0, x1 = x + w > WOLF_W ? WOLF_W - x : w;
    if (x1 <= x0) return;
    for (int i = 0; i < h; i++) {
        if (y + i < 0 || y + i >= s->tall) continue;
        const uint8_t *from = p + i * w;
        uint8_t *to = s->at + (y + i) * WOLF_W + x;
        if (clear < 0) memcpy(to + x0, from + x0, (size_t)(x1 - x0));
        else for (int k = x0; k < x1; k++) if (from[k] != clear) to[k] = from[k];
    }
}

void wolf_fill(const wolf_sheet_t *s, int x, int y, int wide, int tall, uint8_t colour) {
    if (x < 0) { wide += x; x = 0; }
    if (y < 0) { tall += y; y = 0; }
    if (x + wide > WOLF_W) wide = WOLF_W - x;
    if (y + tall > s->tall) tall = s->tall - y;
    if (wide <= 0) return;
    for (; tall > 0; tall--, y++) memset(s->at + y * WOLF_W + x, colour, (size_t)wide);
}

/* A font: its height, where each of 256 letters is, how wide each is, then they: a byte a pixel. */
static const uint8_t *font(wolf_art_t *a, int which) {
    if (which < 1 || which > 2) return NULL;
    if (!a->at[which]) {
        uint32_t n;
        uint8_t *f = wolf_chunk(a->d, which, &n);
        bool ok = f && n >= 2 + 512 + 256;
        for (int i = 0; ok && i < 256; i++) ok = u16(f + 2 + i * 2) + (uint32_t)f[514 + i] * u16(f) <= n;
        if (!ok) {
            if (f) a->d->io.mem_free(a->d->io.ctx, f);
            a->failed = true;
            return NULL;
        }
        a->at[which] = f;
    }
    return a->at[which];
}

int wolf_text_tall(wolf_art_t *a, int which) {
    const uint8_t *f = font(a, which);
    return f ? (int)u16(f) : 0;
}

int wolf_text_wide(wolf_art_t *a, int which, const char *text) {
    const uint8_t *f = font(a, which);
    int w = 0;
    if (f) for (; *text; text++) w += f[514 + (uint8_t)*text];
    return w;
}

int wolf_text(wolf_art_t *a, const wolf_sheet_t *s, int which, int x, int y, uint8_t colour, const char *text) {
    const uint8_t *f = font(a, which);
    if (!f) return x;
    const int tall = (int)u16(f);
    for (; *text; text++) {
        const int c = (uint8_t)*text, w = f[514 + c];
        const uint8_t *p = f + u16(f + 2 + c * 2);
        for (int i = 0; i < tall; i++, p += w) {
            if (y + i < 0 || y + i >= s->tall) continue;
            uint8_t *to = s->at + (y + i) * WOLF_W;
            for (int k = 0; k < w; k++) if (p[k] && x + k >= 0 && x + k < WOLF_W) to[x + k] = colour;
        }
        x += w;
    }
    return x;
}

/* ------------------------------------------------------------------ figures */

/* A figure: its first and last column of 64, where each column's runs are, the runs: to this row (twice), its colours
 * from here on, from this row (twice); 0 ends them. */
bool wolf_figures_ok(const wolf_data_t *d) {
    for (int n = d->sprites; n < d->sounds; n++) {
        int len;
        const uint8_t *s = wolf_page(d, n, &len);
        if (!s) continue;                               /* (what the other episodes have and this one does not) */
        if (len < 8) return false;
        const int left = (int)u16(s), right = (int)u16(s + 2);
        if (left > right || right > 63 || 4 + (right - left + 1) * 2 > len) return false;
        for (int i = 0; i <= right - left; i++) {
            for (int at = (int)u16(s + 4 + i * 2);; at += 6) {
                if (at + 2 > len) return false;
                const int end = (int)u16(s + at) >> 1;
                if (!end) break;
                if (at + 6 > len) return false;
                const int from = (int16_t)u16(s + at + 2), start = (int)u16(s + at + 4) >> 1;
                if (start >= end || end > 64 || from + start < 0 || from + end > len) return false;
            }
        }
    }
    return true;
}

/* cx: its middle; half: half as wide and tall as it is, in pixels. height: what stands nearer than this hides it. */
static void __attribute__((optimize("O2"))) figure(const wolf_data_t *d, int n, int cx, int half, const wolf_post_t *posts, int height,
                                                   const uint8_t *tint, const wolf_sheet_t *sheet) {
    int len;
    const uint8_t *const s = wolf_page(d, d->sprites + n, &len);
    if (!s || half <= 0 || half > 2000) return;
    const int left = (int)u16(s), right = (int)u16(s + 2), size = half * 2, tall = sheet->tall, x0 = cx - half, up = tall / 2 - half;
    int x = x0 + ((left * size) >> 6), end = x0 + (((right + 1) * size) >> 6);
    if (x < 0) x = 0;
    if (end > WOLF_W) end = WOLF_W;
    const uint32_t step = (64u << 16) / (uint32_t)size;
    for (; x < end; x++) {
        if (posts && posts[x].height > height) continue;
        /* the column whose pixels these are: the last i with x0 + (i * size >> 6) <= x */
        const int i = ((x - x0 + 1) * 64 - 1) / size;
        if (i < left || i > right) continue;
        for (const uint8_t *run = s + u16(s + 4 + (i - left) * 2);; run += 6) {
            const int to = (int)u16(run) >> 1;
            if (!to) break;
            const uint8_t *from = s + (int16_t)u16(run + 2);
            const int start = (int)u16(run + 4) >> 1;
            int y = up + ((start * size) >> 6), ye = up + ((to * size) >> 6);
            uint32_t v = (uint32_t)start << 16;
            if (y < 0) { v += step * (uint32_t)-y; y = 0; }
            if (ye > tall) ye = tall;
            uint8_t *p = sheet->at + y * WOLF_W + x;
            if (tint) for (; y < ye; y++, v += step, p += WOLF_W) *p = tint[from[v >> 16 < (uint32_t)to ? v >> 16 : (uint32_t)to - 1]];
            else for (; y < ye; y++, v += step, p += WOLF_W) *p = from[v >> 16 < (uint32_t)to ? v >> 16 : (uint32_t)to - 1];
        }
    }
}

/* The SS man's blue as somebody else's: green, violet, yellow, red. */
static void tinted(int seat, uint8_t to[256]) {
    static const uint8_t first[4] = { 0x60, 0xa6, 0x45, 0x20 }, last[4] = { 0x6e, 0xae, 0x4e, 0x2e };
    const int a = first[seat & 3], b = last[seat & 3];
    for (int i = 0; i < 256; i++) to[i] = (uint8_t)i;
    for (int i = 0; i < 16; i++) to[0x90 + i] = (uint8_t)(a + (b - a) * i / 15);       /* (bright to dark) */
    to[0xe3] = to[0xe4] = to[0xe8] = (uint8_t)b;
}

void wolf_figure(const wolf_data_t *d, int n, int cx, int half, int seat, const wolf_sheet_t *s) {
    uint8_t tint[256];
    if (n < 0 || n >= d->sounds - d->sprites) return;
    if (seat >= 0) tinted(seat, tint);
    figure(d, n, cx, half, NULL, 0, seat >= 0 ? tint : NULL, s);
}

/* From which of eight sides one sees him: CalcRotate. */
static int side(const wolf_man_t *m, const wolf_t *w, int viewx, int angle) {
    int a = w->ob[m->ob].angle + (WOLF_WIDE / 2 - 1 - viewx) / 8 - 180 - angle + WOLF_ANGLES / 16;
    while (a >= WOLF_ANGLES) a -= WOLF_ANGLES;
    while (a < 0) a += WOLF_ANGLES;
    return a / (WOLF_ANGLES / 8);
}

static int body(const wolf_t *w, const wolf_ob_t *o, const wolf_man_t *looks, int viewx) {      /* another player's picture */
    const wolf_man_t *m = &w->man[o->after];
    const int from = side(looks, w, viewx, o->angle);
    if (from == 0 || from == 7 || from == 1) {                                                  /* one sees his face: */
        if (m->damage > 8) return 178;                                                          /* hurt ... */
        if (m->attackframe) return m->weapon != WOLF_KNIFE && m->weaponframe == 3 ? 186 : 185;  /* ... he fires */
    }
    if (m->thrust < 1500) return 138 + from;
    return 146 + (int)(w->time / 10 & 3) * 8 + from;
}

/* His tile, or an open one beside it, is seen. */
static bool sees(const wolf_t *w, const wolf_spots_t *spots, const wolf_ob_t *a) {
    for (int x = a->tilex - 1; x <= a->tilex + 1; x++) for (int y = a->tiley - 1; y <= a->tiley + 1; y++) {
        if (x < 0 || y < 0 || x > 63 || y > 63 || !(spots->is[x][y >> 5] & (1u << (y & 31)))) continue;
        if ((x == a->tilex && y == a->tiley) || !w->tile[x][y]) return true;
    }
    return false;
}

#define WEAPONS 416                     /* the knife's first picture */

void __attribute__((optimize("O2"))) wolf_view(const wolf_t *w, const wolf_data_t *d, int me, const wolf_spots_t *spots, const wolf_post_t posts[WOLF_WIDE], const wolf_sheet_t *s, bool sign) {
    const wolf_man_t *const m = &w->man[me];
    const wolf_ob_t *const o = &w->ob[m->ob];
    const int tall = s->tall, mid = tall / 2;
    memset(s->at, w->map == 9 ? 0xbf : 0x1d, (size_t)(mid * WOLF_W));
    memset(s->at + mid * WOLF_W, 0x19, (size_t)((tall - mid) * WOLF_W));

    for (int x = 0; x < WOLF_WIDE; x++) {                                   /* walls */
        const int half = posts[x].height >> 3;
        if (!half) continue;
        const uint8_t *from = posts[x].page < 106 ? wolf_wall(d, posts[x].page) : NULL;
        const uint32_t step = (32u << 16) / (uint32_t)half;
        int y = mid - half, end = mid + half;
        uint32_t v = 0;
        if (y < 0) { v = step * (uint32_t)-y; y = 0; }
        if (end > tall) end = tall;
        uint8_t *p = s->at + y * WOLF_W + x;
        if (!from) { for (; y < end; y++, p += WOLF_W) *p = 0; continue; }
        from += posts[x].column * 64;
        for (; y < end; y++, v += step, p += WOLF_W) *p = from[v >> 16];
    }

    struct { int16_t viewx, shape; uint16_t height; uint8_t tint; } see[250];
    int n = 0;
    const int32_t c = wolf_sin[o->angle + 90], sn = wolf_sin[o->angle];
    const int32_t viewx = o->x - mul(0x5700, c), viewy = o->y + mul(0x5700, sn);
    for (const wolf_thing_t *t = w->thing; t < w->thing + w->things && n < 249; t++) {
        if (t->shape < 0 || t->shape >= WEAPONS || !(spots->is[t->x][t->y >> 5] & (1u << (t->y & 31))) || (t->has & (1 << me))) continue;
        const int32_t gx = (t->x << 16) + 0x8000 - viewx, gy = (t->y << 16) + 0x8000 - viewy;
        const int32_t nx = mul(gx, c) - mul(gy, sn) - 0x2000;
        if (nx < WOLF_MAN) continue;
        see[n].viewx = (int16_t)(wolf_lens.centre + (mul(gy, c) + mul(gx, sn)) * wolf_lens.scale / nx);
        see[n].height = (uint16_t)(wolf_lens.tall / (nx >> 8));
        see[n].shape = t->shape;
        see[n++].tint = 0;
    }
    for (uint16_t i = w->first; i != WOLF_NONE && n < 249; i = w->ob[i].next) {
        const wolf_ob_t *a = &w->ob[i];
        if (a == o || !sees(w, spots, a) || (a->is == WOLF_IS_MAN && w->man[a->after].health <= 0)) continue;
        const int32_t gx = a->x - viewx, gy = a->y - viewy, nx = mul(gx, c) - mul(gy, sn) - 0x4000;
        if (nx < WOLF_MAN) continue;
        const int at = (int16_t)(wolf_lens.centre + (mul(gy, c) + mul(gx, sn)) * wolf_lens.scale / nx);
        int turns = 0, shape;
        if (a->is == WOLF_IS_MAN) shape = body(w, a, m, at);
        else {
            static const int16_t dirangle[9] = { 0, 45, 90, 135, 180, 225, 270, 315, 360 };
            shape = wolf_shape(a, &turns);
            if (turns == 1) shape += side(m, w, at, dirangle[a->dir <= 8 ? a->dir : 8]);
        }
        if (!shape || shape >= WEAPONS) continue;
        see[n].viewx = (int16_t)at;
        see[n].height = (uint16_t)(wolf_lens.tall / (nx >> 8));
        see[n].shape = (int16_t)shape;
        see[n++].tint = w->seats > 1 && (a->is == WOLF_IS_MAN || (a->is == WOLF_IS_BODY && a->after < WOLF_SEATS && shape >= 178)) ? (uint8_t)(a->after + 1) : 0;
    }
    uint8_t order[250];                                                     /* the furthest first, those as far as each other as they came */
    for (int i = 0; i < n; i++) {
        int k = i;
        for (; k && see[order[k - 1]].height > see[i].height; k--) order[k] = order[k - 1];
        order[k] = (uint8_t)i;
    }
    uint8_t tint[256], has = 0;
    for (int k = 0; k < n; k++) {
        const int i = order[k];
        if (see[i].tint && see[i].tint != has) { has = see[i].tint; tinted(has - 1, tint); }
        figure(d, see[i].shape, see[i].viewx, see[i].height >> 3, posts, see[i].height, see[i].tint ? tint : NULL, s);
    }

    if (m->health > 0 && w->won == 255 && m->weapon <= WOLF_CHAIN)
        figure(d, WEAPONS + m->weapon * 5 + (m->weaponframe < 5 ? m->weaponframe : 0), WOLF_W / 2, (tall + 1) >> 1, NULL, 0, NULL, s);
    if (sign) figure(d, 0, WOLF_W / 2, (tall + 1) >> 1, NULL, 0, NULL, s);
}

/* ------------------------------------------------------------------ the status bar */

int wolf_face(const wolf_man_t *m) {
    if (m->health <= 0) return WOLF_PIC_DEADFACE;
    if (m->facetimes > 0) return WOLF_PIC_GOTGATLING;
    const int h = m->health > 100 ? 100 : m->health;
    return WOLF_PIC_FACES + 3 * ((100 - h) / 16) + (m->face < 3 ? m->face : 0);
}

static void number(wolf_art_t *a, const wolf_sheet_t *s, int x, int y, int digits, int32_t n) {       /* LatchNumber */
    char t[12];
    int len = 0;
    uint32_t v = n < 0 ? 0 : (uint32_t)n;
    do t[len++] = (char)(v % 10); while ((v /= 10) && len < 11);
    for (int i = digits - 1; i >= 0; i--, x += 8) wolf_put(a, s, i < len ? WOLF_PIC_N0 + t[i] : WOLF_PIC_NBLANK, x, y, -1);
}

void wolf_bar(wolf_art_t *a, const wolf_sheet_t *s, int y, const wolf_bar_t *b) {
    const wolf_sheet_t bar = { s->at + y * WOLF_W, WOLF_BAR_TALL < s->tall - y ? WOLF_BAR_TALL : s->tall - y };
    wolf_put(a, &bar, WOLF_PIC_STATUSBAR, 0, -4, -1);
    number(a, &bar, 2 * 8, 12, 2, b->floor);
    number(a, &bar, 6 * 8, 12, 6, b->score);
    if (b->lives >= 0) number(a, &bar, 14 * 8, 12, 1, b->lives); else wolf_put(a, &bar, WOLF_PIC_NBLANK, 14 * 8, 12, -1);
    wolf_put(a, &bar, b->face, 17 * 8, 0, -1);
    number(a, &bar, 21 * 8, 12, 3, b->health);
    number(a, &bar, 27 * 8, 12, 2, b->ammo);
    wolf_put(a, &bar, b->keys & 1 ? WOLF_PIC_GOLDKEY : WOLF_PIC_NOKEY, 30 * 8, 0, -1);
    wolf_put(a, &bar, b->keys & 2 ? WOLF_PIC_SILVERKEY : WOLF_PIC_NOKEY, 30 * 8, 16, -1);
    if (b->weapon <= WOLF_CHAIN) wolf_put(a, &bar, WOLF_PIC_KNIFE + b->weapon, 32 * 8, 4, -1);
}
