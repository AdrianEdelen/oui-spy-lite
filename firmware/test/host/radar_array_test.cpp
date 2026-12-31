// radar_array_test: radar arrays (lib/recon_shell/src/radar_array_core.c): each radar's placings turned by
// its facing into the array's frame, one person placed by two radars at once one dot, never two of one
// radar's people in one; the arrays' lines (`rarray set`) read and written; their NVS block packed and read
// back, anything else refused with the arrays left as they were.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "array_tracker_core.h"
#include "radar_array_core.h"

static int g_pass, g_fail;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        if (c) g_pass++;                                                                                               \
        else {                                                                                                         \
            g_fail++;                                                                                                  \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static bool near(float a, float b, float e = 1e-4f) { return fabsf(a - b) <= e; }

/* A person at array bearing deg (clockwise from its front), m metres out, as a radar facing f places them. */
static void placed_by(float f, float deg, float m, float *x, float *y)
{
    float b = (deg - f) * (float)M_PI / 180;
    *x = m * sinf(b);
    *y = m * cosf(b);
}

static void rotation(void)
{
    float X, Y;
    ra_rotate(0, 0.4f, 2.0f, &X, &Y);
    CHECK(near(X, 0.4f) && near(Y, 2.0f), "facing 0 leaves it: %f %f", X, Y);
    ra_rotate(90, 0, 1, &X, &Y);
    CHECK(near(X, 1) && near(Y, 0), "facing 90, straight out: to the array's right: %f %f", X, Y);
    ra_rotate(180, 0, 1, &X, &Y);
    CHECK(near(X, 0) && near(Y, -1), "facing 180, straight out: behind: %f %f", X, Y);
    ra_rotate(270, 0, 1, &X, &Y);
    CHECK(near(X, -1) && near(Y, 0), "facing 270, straight out: to its left: %f %f", X, Y);
    ra_rotate(90, 1, 0, &X, &Y);
    CHECK(near(X, 0) && near(Y, -1), "facing 90, to the radar's right: behind the array: %f %f", X, Y);
    ra_rotate(120, 0, 2, &X, &Y);
    CHECK(near(X, 2 * sinf(120 * (float)M_PI / 180)) && near(Y, 2 * cosf(120 * (float)M_PI / 180)), "facing 120: %f %f", X, Y);
    /* every facing, every place: the same range, the bearing turned by the facing */
    srand(7);
    int bad = 0;
    for (int i = 0; i < 20000; i++) {
        float f = (float)(rand() % 360), x = (rand() % 1200 - 600) / 100.0f, y = (rand() % 600) / 100.0f;
        ra_rotate(f, x, y, &X, &Y);
        float r0 = hypotf(x, y), r1 = hypotf(X, Y);
        float b0 = atan2f(x, y) * 180 / (float)M_PI, b1 = atan2f(X, Y) * 180 / (float)M_PI;
        float db = fmodf(b1 - b0 - f + 720 + 180, 360) - 180;
        if (!near(r0, r1, 1e-3f) || (r0 > 0.05f && fabsf(db) > 0.05f)) bad++;
    }
    CHECK(bad == 0, "20000 placings turned: %d off", bad);
    /* round the array: a person at bearing b seen by a radar facing f lands at bearing b */
    for (int f = 0; f < 360; f += 30)
        for (int b = -60; b <= 60; b += 15) {
            float x, y;
            placed_by((float)f, (float)(f + b), 3, &x, &y);
            ra_rotate((float)f, x, y, &X, &Y);
            float want = (float)(f + b) * (float)M_PI / 180;
            CHECK(near(X, 3 * sinf(want), 1e-3f) && near(Y, 3 * cosf(want), 1e-3f), "f %d b %d: %f %f", f, b, X, Y);
        }
}

static ra_pt_t pt(float x, float y, int radar, uint32_t at)
{
    ra_pt_t p;
    p.x = x;
    p.y = y;
    p.radar = (uint8_t)radar;
    p.at = at;
    return p;
}

/* A person at array bearing deg, m out, placed by a radar facing f (with an error of ex, ey in its frame), in the array's frame. */
static ra_pt_t seen(int radar, float f, float deg, float m, uint32_t at, float ex = 0, float ey = 0)
{
    float x, y, X, Y;
    placed_by(f, deg, m, &x, &y);
    ra_rotate(f, x + ex, y + ey, &X, &Y);
    return pt(X, Y, radar, at);
}

static void merge(void)
{
    ra_dot_t d[RA_PTS];
    /* four radars at 0, 90, 180, 270 (120 degrees each: their cones overlap 30 degrees); someone at 45 degrees, 3 m:
     * the front one and the right one both place them */
    ra_pt_t p[RA_PTS];
    int n = 0;
    p[n++] = seen(0, 0, 45, 3, 1000, 0.08f, -0.05f);
    p[n++] = seen(1, 90, 45, 3, 1080, -0.1f, 0.12f);
    int m = ra_merge(p, n, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS);
    CHECK(m == 1 && d[0].n == 2 && d[0].radars == 3, "one person seen by two radars: one dot (%d, n %d, radars %x)", m, m ? d[0].n : 0,
          m ? d[0].radars : 0);
    if (m == 1) {
        float want = 45 * (float)M_PI / 180;
        CHECK(hypotf(d[0].x - 3 * sinf(want), d[0].y - 3 * cosf(want)) < 0.2f, "the dot where they are: %f %f", d[0].x, d[0].y);
    }
    /* the same two placings a second and a half apart: two moments, two dots */
    p[1].at = 2600;
    m = ra_merge(p, n, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS);
    CHECK(m == 2, "placed 1.6 s apart: not one (%d)", m);
    /* two people, one each side of the array: two dots */
    n = 0;
    p[n++] = seen(0, 0, 10, 2, 0);
    p[n++] = seen(2, 180, 190, 2, 0);
    m = ra_merge(p, n, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS);
    CHECK(m == 2 && d[0].n == 1 && d[1].n == 1, "two people, two dots (%d)", m);
    /* one radar's two people side by side (0.3 m): its own word that they are two */
    n = 0;
    p[n++] = pt(0.0f, 2.0f, 0, 0);
    p[n++] = pt(0.3f, 2.0f, 0, 0);
    m = ra_merge(p, n, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS);
    CHECK(m == 2, "one radar's two people never one (%d)", m);
    /* those two in the overlap, each placed by the second radar too: two dots of two */
    n = 0;
    p[n++] = pt(0.0f, 2.0f, 0, 0);
    p[n++] = pt(0.3f, 2.0f, 0, 0);
    p[n++] = pt(0.32f, 2.05f, 1, 50);
    p[n++] = pt(-0.02f, 1.97f, 1, 50);
    m = ra_merge(p, n, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS);
    CHECK(m == 2 && d[0].n == 2 && d[1].n == 2 && d[0].radars == 3 && d[1].radars == 3, "two people placed by two radars: two dots of two (%d)", m);
    if (m == 2) CHECK(near(d[0].x, -0.01f, 0.02f) && near(d[1].x, 0.31f, 0.02f), "each the nearest pair: %f %f", d[0].x, d[1].x);
    /* three radars on one person (a wide mount): one dot of three */
    n = 0;
    p[n++] = pt(1.0f, 1.0f, 0, 0);
    p[n++] = pt(1.1f, 0.95f, 1, 100);
    p[n++] = pt(0.95f, 1.1f, 2, 200);
    m = ra_merge(p, n, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS);
    CHECK(m == 1 && d[0].n == 3 && d[0].radars == 7, "three radars, one person: one dot (%d)", m);
    /* a chain: placings 0.6 m apart in a row from three radars never run into one */
    n = 0;
    p[n++] = pt(0.0f, 2.0f, 0, 0);
    p[n++] = pt(0.6f, 2.0f, 1, 0);
    p[n++] = pt(1.2f, 2.0f, 2, 0);
    m = ra_merge(p, n, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS);
    CHECK(m == 2, "a chain of three: two dots, never one (%d)", m);
    /* too far apart: two */
    n = 0;
    p[n++] = pt(0.0f, 2.0f, 0, 0);
    p[n++] = pt(0.75f, 2.0f, 1, 0);
    m = ra_merge(p, n, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS);
    CHECK(m == 2, "0.75 m apart: two (%d)", m);
    /* a NAN placing never merges, never takes another with it */
    n = 0;
    p[n++] = pt(NAN, 2.0f, 0, 0);
    p[n++] = pt(0.1f, 2.0f, 1, 0);
    m = ra_merge(p, n, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS);
    CHECK(m == 2, "a NAN placing alone (%d)", m);
    /* nothing, and a full array: no more out than room for */
    CHECK(ra_merge(p, 0, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS) == 0, "no placings, no dots");
    ra_pt_t full[RA_PTS + 4];
    for (int i = 0; i < RA_PTS + 4; i++) full[i] = pt((float)i * 2, 0, i % RA_RADARS, 0);
    CHECK(ra_merge(full, RA_PTS + 4, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS) == RA_PTS, "more placings than an array has: kept to RA_PTS");
    CHECK(ra_merge(full, RA_PTS, RA_MERGE_M, RA_MERGE_MS, d, 5) == 5, "no more dots than room for");
    /* a walk through every overlap of a four-radar mount, each radar placing within 0.25 m: one dot all the way */
    srand(3);
    int bad = 0, steps = 0;
    const float face[4] = { 0, 90, 180, 270 };
    for (float b = 0; b < 360; b += 0.5f)
        for (float r = 0.8f; r <= 5.5f; r += 0.7f) {
            n = 0;
            for (int k = 0; k < 4; k++) {
                float off = fmodf(b - face[k] + 540, 360) - 180;
                if (fabsf(off) > 60) continue;   /* outside its cone */
                float ex = (rand() % 50 - 25) / 100.0f * 0.7f, ey = (rand() % 50 - 25) / 100.0f * 0.7f;
                p[n++] = seen(k, face[k], b, r, (uint32_t)(rand() % 500), ex, ey);
            }
            steps++;
            if (ra_merge(p, n, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS) != 1) bad++;
        }
    CHECK(bad == 0, "one person walked round a four-radar mount: %d of %d moments not one dot", bad, steps);
    /* two people 1.5 m apart walked round it, each placed by every radar that sees them: always two */
    bad = steps = 0;
    for (float b = 0; b < 360; b += 1.0f) {
        n = 0;
        for (int who = 0; who < 2; who++) {
            float pb = b + who * 40, pr = 3.0f;   /* 40 degrees apart at 3 m: about 2 m between them */
            for (int k = 0; k < 4; k++) {
                float off = fmodf(pb - face[k] + 540, 360) - 180;
                if (fabsf(off) > 60) continue;
                p[n++] = seen(k, face[k], pb, pr, 0, (rand() % 20 - 10) / 100.0f, (rand() % 20 - 10) / 100.0f);
            }
        }
        steps++;
        if (ra_merge(p, n, RA_MERGE_M, RA_MERGE_MS, d, RA_PTS) != 2) bad++;
    }
    CHECK(bad == 0, "two people round the mount: %d of %d moments not two dots", bad, steps);
}

static void table(void)
{
    ra_clear();
    ra_array_t a;
    CHECK(ra_parse("6BF500:0,770904:120,6BBC88:240 Back porch", &a) == 1, "a three-radar line read");
    CHECK(a.n == 3 && a.r[1].id[0] == 0x77 && a.r[1].id[2] == 0x04 && a.r[2].facing == 240 && !strcmp(a.name, "Back porch"), "its radars, facings and name");
    char line[160];
    ra_line(&a, line, sizeof line);
    CHECK(!strcmp(line, "6BF500:0,770904:120,6BBC88:240 Back porch"), "its line: %s", line);
    ra_array_t b;
    CHECK(ra_parse(line, &b) == 1 && b.n == 3 && !strcmp(b.name, a.name), "read back");
    CHECK(ra_parse("6bf500:90  lower case  ", &b) == 1 && b.r[0].id[0] == 0x6B && b.r[0].facing == 90 && !strcmp(b.name, "lower case"),
          "lower-case ids, spaces round the name: '%s'", b.name);
    const char *badl[] = {
        "",
        "Back porch",
        "6BF500:0",                                 /* no name */
        "6BF500:360 A",                             /* past 359 */
        "6BF500:-5 A",
        "6BF50:0 A",                                /* five digits */
        "6BF5G0:0 A",
        "6BF500:0,6BF500:90 A",                     /* the same radar twice */
        "6BF500:0, 770904:90 A",
        "6BF500 A",
        "6BF500:0,770904 A",
        "6BF500:0 has \"quote\"",
        "6BF500:0 back\\slash",
        "6BF500:0 a name far longer than any mount",
        "000001:0,000002:0,000003:0,000004:0,000005:0,000006:0,000007:0,000008:0,000009:0 nine",
        "6BF500:0 caf\xc3\xa9",
    };
    for (const char *l : badl) CHECK(ra_parse(l, &b) == 0, "not read: '%s'", l);
    CHECK(ra_parse("000001:0,000002:45,000003:90,000004:135,000005:180,000006:225,000007:270,000008:315 eight", &b) == 1 && b.n == 8,
          "eight radars");

    uint32_t g = ra_gen();
    CHECK(ra_set(0, &a) == 1 && ra_count() == 1 && ra_gen() != g, "set: added");
    g = ra_gen();
    CHECK(ra_set(0, &a) == 0 && ra_gen() == g, "the same again: no change");
    CHECK(ra_set(2, &a) == -1, "past the end: refused");
    CHECK(ra_set(1, &b) == 1 && ra_count() == 2, "a second");
    ra_array_t c = a;
    c.r[0].facing = 10;
    CHECK(ra_set(0, &c) == 1 && ra_at(0)->r[0].facing == 10, "changed in place");
    ra_array_t bad = a;
    bad.r[1].facing = 400;
    CHECK(ra_set(0, &bad) == -1 && ra_at(0)->r[1].facing == 120, "a facing past 359 refused");
    CHECK(ra_set(2, &a) == 1 && ra_set(3, &a) == 1 && ra_set(4, &a) == -1 && ra_count() == RA_ARRAYS, "four kept, no fifth");

    uint8_t blob[RA_PACK_MAX];
    size_t len = ra_pack(blob, sizeof blob);
    CHECK(len > 2, "packed: %zu bytes", len);
    ra_array_t before[RA_ARRAYS];
    for (int i = 0; i < RA_ARRAYS; i++) before[i] = *ra_at(i);
    ra_clear();
    CHECK(ra_count() == 0, "cleared");
    CHECK(ra_unpack(blob, len) == 1 && ra_count() == RA_ARRAYS, "read back from the block");
    int diff = 0;
    for (int i = 0; i < RA_ARRAYS; i++)
        if (memcmp(&before[i], ra_at(i), sizeof before[i])) diff++;
    CHECK(diff == 0, "every array as it was (%d differ)", diff);
    /* a short or spoilt block: nothing changes */
    g = ra_gen();
    for (size_t cut = 0; cut < len; cut++) CHECK(ra_unpack(blob, cut) == 0, "cut at %zu: refused", cut);
    uint8_t big[RA_PACK_MAX + 1];
    memcpy(big, blob, len);
    big[len] = 0;
    CHECK(ra_unpack(big, len + 1) == 0, "a byte too many: refused");
    srand(11);
    int took = 0;
    for (int i = 0; i < 50000; i++) {
        uint8_t junk[RA_PACK_MAX];
        size_t jl = (size_t)(rand() % (int)sizeof junk);
        for (size_t k = 0; k < jl; k++) junk[k] = (uint8_t)rand();
        if (jl) junk[0] = (uint8_t)(rand() % 3);
        if (ra_unpack(junk, jl)) {
            took++;
            for (int k = 0; k < ra_count(); k++) {
                char t[200];
                ra_array_t r2;
                ra_line(ra_at(k), t, sizeof t);
                if (!ra_parse(t, &r2)) took += 1000;   /* whatever it took must be an array a line says */
            }
            ra_unpack(blob, len);
        }
    }
    CHECK(took < 1000, "50000 junk blocks: none taken that is not an array (%d)", took);
    CHECK(ra_count() == RA_ARRAYS && !memcmp(&before[0], ra_at(0), sizeof before[0]), "the arrays still as they were");
    CHECK(ra_del(1) == 1 && ra_count() == 3 && !memcmp(ra_at(1), &before[2], sizeof before[2]), "deleted: the rest move up");
    CHECK(ra_del(5) == 0, "no such to delete");
    ra_clear();
    CHECK(ra_pack(blob, sizeof blob) == 2 && ra_unpack(blob, 2) == 1 && ra_count() == 0, "none packed and read back");
}

/* ---------------------------------------------------------------- the round tracker (array_tracker_core.c) */
static void rgb(uint16_t p, int *r, int *g, int *b)
{
    uint16_t c = (uint16_t)((p >> 8) | (p << 8));
    *r = (c >> 11) << 3, *g = ((c >> 5) & 0x3f) << 2, *b = (c & 0x1f) << 3;
}

static void ppm(const char *name, const uint16_t *px, int w, int h)
{
    const char *dir = getenv("ARRAY_TRACKER_PNG_DIR");
    if (!dir) return;
    char path[512];
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        int r, g, b;
        rgb(px[i], &r, &g, &b);
        fputc(r, f), fputc(g, f), fputc(b, f);
    }
    fclose(f);
}

static int bright(uint16_t p)
{
    int r, g, b;
    rgb(p, &r, &g, &b);
    return r + g + b;
}

static void round_tracker(void)
{
    const int W = 320, H = 147;
    static uint16_t bg[W * H], a[W * H], b[W * H], c[W * H];
    static uint8_t lines[W * H];
    at_geom_t g = { 160, 73, 64, 3, { 0, 120, 240 } };
    at_draw_bg(bg, lines, W, H, &g);
    uint16_t navy = at_colour(AT_NAVY);
    CHECK(bg[5 * W + 5] == navy, "navy in the corner");
    CHECK(lines[g.cy * W + g.cx + g.R] > 200 && lines[(g.cy - g.R) * W + g.cx] > 200, "the far ring at its radius, right and top");
    CHECK(lines[(g.cy + g.R) * W + g.cx] > 200 && lines[g.cy * W + g.cx - g.R] > 200, "and left and below: all round");
    /* each radar's mark outside the ring where it faces, none where none does */
    int marks = 0, stray = 0;
    for (int d = 0; d < 360; d += 60) {
        float x = g.cx + (g.R + 5.0f) * sinf(d * (float)M_PI / 180), y = g.cy - (g.R + 5.0f) * cosf(d * (float)M_PI / 180);
        uint16_t p = bg[(int)y * W + (int)x];
        int r, gg, bb;
        rgb(p, &r, &gg, &bb);
        bool blue = bb > 150 && r < 100;
        if (d % 120 == 0) marks += blue;
        else stray += blue && !lines[(int)y * W + (int)x];
    }
    CHECK(marks == 3 && stray == 0, "a mark at each facing (%d of 3), none between (%d)", marks, stray);

    /* nobody, no wave: the picture as it is */
    at_draw(a, bg, lines, W, H, &g, 6.0f, -1, NULL, 0);
    CHECK(!memcmp(a, bg, sizeof a), "nothing moving: the background");
    /* someone 3 m behind the array: a white blob half way down, below the middle */
    at_blob_t p = { 0.0f, -3.0f, 1.0f };
    at_draw(b, bg, lines, W, H, &g, 6.0f, -1, &p, 1);
    float sx, sy;
    at_spot(&g, 6.0f, 0.0f, -3.0f, &sx, &sy);
    CHECK(near(sx, 160.0f, 0.01f) && near(sy, 73.0f + 32.0f, 0.01f), "3 m behind, 6 m reach: half way down (%f %f)", sx, sy);
    CHECK(bright(b[(int)sy * W + (int)sx]) > 600, "white there: %d", bright(b[(int)sy * W + (int)sx]));
    at_spot(&g, 6.0f, 9.0f, 0.0f, &sx, &sy);
    CHECK(near(sx, 160.0f + 64.0f, 0.01f) && near(sy, 73.0f, 0.01f), "past the reach: on the rim (%f %f)", sx, sy);
    CHECK(near(at_reach(0, -3, 6), 0.5f) && near(at_reach(30, 0, 6), 1.0f), "the wave reaches them half way out, the rim at most");
    /* unlit: not drawn */
    p.lit = 0;
    at_draw(c, bg, lines, W, H, &g, 6.0f, -1, &p, 1);
    CHECK(!memcmp(c, bg, sizeof c), "unlit: not drawn");
    /* the wave half way out: lighter than navy on its ring all round, navy inside and out */
    at_draw(c, bg, lines, W, H, &g, 6.0f, 0.5f, NULL, 0);
    int on = 0;
    for (int d = 0; d < 360; d += 45) {
        if (d % 90 == 0) continue;   /* off the spokes */
        int x = (int)(g.cx + 32 * sinf((d + 10) * (float)M_PI / 180)), y = (int)(g.cy - 32 * cosf((d + 10) * (float)M_PI / 180));
        on += bright(c[y * W + x]) > bright(navy) + 60;
    }
    CHECK(on == 4, "the wave's ring all round (%d of 4)", on);
    CHECK(c[(g.cy - 16) * W + g.cx + 9] == bg[(g.cy - 16) * W + g.cx + 9], "inside it: untouched");
    ppm("array-tracker-wave", c, W, H);
    at_blob_t two[2] = { { 1.5f, 2.0f, 1.0f }, { -2.5f, -1.0f, 0.6f } };
    at_draw(c, bg, lines, W, H, &g, 6.0f, 0.7f, two, 2);
    ppm("array-tracker-two", c, W, H);

    /* what changed: those rectangles of frame b over frame a are frame b */
    static at_rect_t r[400];
    int n = at_diff(a, a, W, H, r, 400);
    CHECK(n == 0, "the same frame: nothing to send (%d)", n);
    for (int step = 0; step < 12; step++) {
        at_blob_t q = { 2.0f * sinf(step * 0.5f), 2.0f * cosf(step * 0.5f), 1.0f - step / 12.0f };
        at_draw(a, bg, lines, W, H, &g, 6.0f, step / 11.0f, &q, 1);
        at_blob_t q2 = { 2.0f * sinf(step * 0.5f + 0.1f), 2.0f * cosf(step * 0.5f + 0.1f), 1.0f - (step + 1) / 12.0f };
        at_draw(b, bg, lines, W, H, &g, 6.0f, (step + 1) / 11.0f, &q2, 1);
        n = at_diff(a, b, W, H, r, 400);
        CHECK(n > 0, "step %d: something changed", step);
        memcpy(c, a, sizeof c);
        long px = 0;
        for (int i = 0; i < n; i++) {
            CHECK(r[i].x >= 0 && r[i].y >= 0 && r[i].x + r[i].w <= W && r[i].y + r[i].h <= H && r[i].w > 0, "rect %d inside", i);
            for (int y = r[i].y; y < r[i].y + r[i].h; y++) memcpy(c + y * W + r[i].x, b + y * W + r[i].x, (size_t)r[i].w * 2);
            px += (long)r[i].w * r[i].h;
        }
        CHECK(!memcmp(c, b, sizeof c), "step %d: the rectangles make frame b", step);
        CHECK(px < (long)W * H / 2, "step %d: under half the screen sent (%ld px in %d)", step, px, n);
    }
    CHECK(at_diff(a, b, W, H, r, 2) == -1, "more than it may give: the whole");
    /* every pixel different: still exact */
    for (int i = 0; i < W * H; i++) c[i] = (uint16_t)~a[i];
    n = at_diff(a, c, W, H, r, 400);
    CHECK(n == (H + AT_BAND - 1) / AT_BAND, "all of it: a band each (%d)", n);
}

int main(void)
{
    rotation();
    merge();
    table();
    round_tracker();
    printf("%d of %d checks\n", g_pass, g_pass + g_fail);
    return g_fail ? 1 : 0;
}
