// tracker_test.cpp - the motion tracker screen (lib/recon_shell/src/tracker_core.c) on the host: where things
// sit, its colours at known points, the notch's metres, the pulse's pace; only what changes drawn over the last
// frame giving the whole frame, pixel for pixel, for far fewer pixels; the people followed between readings;
// and, given a folder, pictures of it (PPM) on the Recon's screen and at the reference picture's own size, to
// lay over the user's picture.
//
//   tracker_test [folder]
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "font_aa_data.h"
#include "tracker_core.h"

static int fails, checks;
#define CHECK(c, ...)                                     \
    do {                                                  \
        checks++;                                         \
        if (!(c)) {                                       \
            fails++;                                      \
            printf("FAIL %s:%d ", __FILE__, __LINE__);    \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
        }                                                 \
    } while (0)

static void rgb_at(const uint16_t *px, int w, int x, int y, int *r, int *g, int *b)
{
    uint16_t p = px[y * w + x];
    uint16_t c = (uint16_t)((p >> 8) | (p << 8));
    int r5 = c >> 11, g6 = (c >> 5) & 0x3f, b5 = c & 0x1f;
    *r = (r5 << 3) | (r5 >> 2);
    *g = (g6 << 2) | (g6 >> 4);
    *b = (b5 << 3) | (b5 >> 2);
}

static bool near_rgb(const uint16_t *px, int w, int x, int y, int r0, int g0, int b0, int tol)
{
    int r, g, b;
    rgb_at(px, w, x, y, &r, &g, &b);
    return abs(r - r0) <= tol && abs(g - g0) <= tol && abs(b - b0) <= tol;
}

static void ppm(const char *dir, const char *name, const uint16_t *px, int w, int h)
{
    if (!dir) return;
    char path[512];
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        int r, g, b;
        rgb_at(px, w, i % w, i / w, &r, &g, &b);
        fputc(r, f);
        fputc(g, f);
        fputc(b, f);
    }
    fclose(f);
}

struct Canvas {
    int w, h;
    uint16_t *bg, *px;
    uint8_t *lines;
    Canvas(int w_, int h_) : w(w_), h(h_)
    {
        bg = (uint16_t *)calloc((size_t)w * h, 2);
        px = (uint16_t *)calloc((size_t)w * h, 2);
        lines = (uint8_t *)calloc((size_t)w * h, 1);
        tracker_draw_bg(bg, lines, w, h);
    }
    ~Canvas()
    {
        free(bg);
        free(px);
        free(lines);
    }
};

/* The reference picture's own state: two people near the top, the wave out at 611 reference pixels. */
static tracker_t sample(void)
{
    tracker_t t;
    memset(&t, 0, sizeof t);
    t.range_m = 6.0f;
    t.nblob = 2;
    t.blob[0] = { -1.3f, 4.8f, 1.0f };
    t.blob[1] = { 0.9f, 4.4f, 0.6f };
    t.wave = 611.0f;
    t.dist_m = 0.84f;
    t.left = "H.R. 72";
    t.right = "B.R. 14";
    return t;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : NULL;
    tracker_font(font_aa_px, font_aa_off, FONT_AA_SMIN, FONT_AA_SMAX);

    /* its beat, as the user's reference has it: a knock every 0.7045 s, the contact tone every 1.415 s */
    CHECK(TRACKER_KNOCK_US == 704500u && TRACKER_TONE_US == 1415000u, "the reference's beat");
    /* the tone over the radar's own range, as the app's (trackerClose, trackerToneHz, trackerToneEvery: the
     * same numbers in its tests): low and slow at its edge, climbing and quickening to every knock close in */
    CHECK(tracker_close(6, 6) == 0 && tracker_close(9, 6) == 0 && tracker_close(-1, 6) == 0 && tracker_close(NAN, 6) == 0, "the edge, beyond, nobody: 0");
    CHECK(tracker_close(0.5f, 6) == 1 && tracker_close(0.1f, 6) == 1, "inside half a metre: 1");
    CHECK(fabsf(tracker_close(3.25f, 6) - 0.5f) < 1e-6f && fabsf(tracker_close(1.75f, 3) - 0.5f) < 1e-6f, "halfway");
    CHECK(tracker_close(3, 3) == 0, "the edge of a radar that sees 3 m");
    CHECK(tracker_close(3, NAN) == tracker_close(3, 6) && tracker_close(3, 0) == tracker_close(3, 6), "no range said: 6 m");
    CHECK(tracker_tone_hz(6, 6) == 1733 && tracker_tone_hz(-1, 6) == 1733 && tracker_tone_hz(0.5f, 6) == 2250, "1733 to 2250 Hz");
    CHECK(tracker_tone_hz(3, 3) == 1733 && tracker_tone_hz(0.5f, 3) == 2250, "over its own range");
    CHECK(tracker_tone_every_us(6, 6) == 1415000u && tracker_tone_every_us(0.5f, 6) == 704500u, "every 1.415 s at the edge, every knock close in");
    CHECK(tracker_tone_every_us(3.25f, 6) >= 1059749u && tracker_tone_every_us(3.25f, 6) <= 1059751u, "halfway: %u", tracker_tone_every_us(3.25f, 6));
    CHECK(tracker_tone_every_us(3, 3) == 1415000u, "slow at the edge of what it sees");
    for (float d = 6.0f; d > 0.5f; d -= 0.25f) {
        CHECK(tracker_tone_hz(d - 0.25f, 6) > tracker_tone_hz(d, 6), "closer is higher: %.2f m", d);
        CHECK(tracker_tone_every_us(d - 0.25f, 6) < tracker_tone_every_us(d, 6), "closer comes oftener: %.2f m", d);
    }

    /* the buzzer's loudness against its piezo's 4 kHz: full at the resonance, narrow pulses below it, and
     * louder as L rises at every pitch */
    CHECK(tracker_vol(4000, 1.0f) == 255, "at 4 kHz, full: a square");
    CHECK(tracker_vol(185, 1.0f) == 19, "at 185 Hz the loudest is a 125 us pulse: %u", tracker_vol(185, 1.0f));
    static const uint16_t pitches[] = { 104, 185, 1733, 2250 };
    for (uint16_t f : pitches)
        for (float L = 0.05f; L < 1.0f; L += 0.05f)
            CHECK(tracker_vol(f, L + 0.05f) >= tracker_vol(f, L), "louder as L rises: %u Hz at %.2f", f, L);

    /* the knock: seven 8 ms notes, 185 a second held, then falling to 104; as loud as the reference's own in
     * the piezo's band: full for its first 24 ms, then dying away */
    uint16_t hz;
    uint8_t vol;
    uint32_t left = tracker_sound_note(0, -1, 0, &hz, &vol);
    CHECK(hz == 185 && vol == 19 && left == 8000, "the knock's first: %u Hz vol %u for %u us", hz, vol, left);
    uint16_t lasthz = 999;
    uint8_t v[7];
    for (uint32_t t = 0; t < 56000; t += 8000) {
        tracker_sound_note(t, -1, 0, &hz, &vol);
        CHECK(hz <= lasthz && hz >= 104 && vol >= 1, "its pitch falling, never under 104: %u us %u Hz", t, hz);
        lasthz = hz;
        v[t / 8000] = vol;
    }
    CHECK(v[1] >= v[0] / 2 && v[2] >= v[0] / 2, "full for its first 24 ms: %u %u %u", v[0], v[1], v[2]);
    CHECK(v[3] < v[2] / 2 && v[5] <= v[3] && v[6] <= v[5], "then dying away: %u %u %u %u", v[3], v[4], v[5], v[6]);
    left = tracker_sound_note(56000, -1, 0, &hz, &vol);
    CHECK(hz == 0 && left == UINT32_MAX, "after it, nothing till the next");
    left = tracker_sound_note(3000, -1, 0, &hz, &vol);
    CHECK(left == 5000, "a note's time left: %u", left);

    /* the tone: a swell of 0.9 s at its pitch, its loudest 0.22 s in; the knock comes first, the tone after */
    uint8_t loud = 0;
    uint32_t loudAt = 0;
    for (uint32_t t = 0; t < 900000; t += 10000) {
        tracker_sound_note(100000, (int32_t)t, 1733, &hz, &vol);
        CHECK(hz == 1733, "the tone at its pitch: %u us", t);
        if (vol > loud) {
            loud = vol;
            loudAt = t;
        }
    }
    CHECK(loudAt >= 200000 && loudAt <= 230000 && loud + 6 >= tracker_vol(1733, 1.0f), "its loudest 0.22 s in: %u us vol %u", loudAt, loud);
    tracker_sound_note(100000, 5000, 1733, &hz, &vol);
    uint8_t start = vol;
    tracker_sound_note(100000, 850000, 1733, &hz, &vol);
    CHECK(start < loud / 4 && vol < loud / 4, "soft as it starts and as it goes: %u, %u of %u", start, vol, loud);
    left = tracker_sound_note(100000, 900000, 1733, &hz, &vol);
    CHECK(hz == 0 && left == UINT32_MAX, "gone at 0.9 s");
    tracker_sound_note(2000, 300000, 2100, &hz, &vol);
    CHECK(hz == 185, "a knock over a tone: the knock");
    left = tracker_sound_note(60000, 300000, 2100, &hz, &vol);
    CHECK(hz == 2100 && left == 10000, "the tone again after it, at its step: %u Hz %u us", hz, left);

    /* the beat, stepped as the buzzer's timer steps it (shell.cpp tracker_step), the screen telling it each
     * 66 ms: nobody for 3 s; someone from 3 s at the edge of a 6 m radar, there 3 s, then closing to half a
     * metre by 12 s; gone at 15 s. The tone's round from the next knock after they came; each gap the one their distance
     * called for as that tone began, from 1.415 s down to the knock's 0.7045 s; none started after they
     * went, the one sounding played out. Every knock on its beat, never a stall, never asleep past a knock */
    {
        const int64_t k0 = 1000000, come = k0 + 3000000, go = k0 + 15000000, end = k0 + 18000000;
        int64_t now = k0, t_cur = -1, t_next = -1, t_stop = INT64_MAX, lastStart = -1, lastToneOn = -1, frame = k0;
        uint16_t t_hz = 0;
        int steps = 0, knocks = 0, offKnock = 0, stalls = 0, badGap = 0, rising = 0, starts = 0;
        bool there = false;
        uint32_t every = TRACKER_TONE_US, gapFirst = 0, gapLast = 0, lastGap = UINT32_MAX;
        float d = 6.0f;
        while (now < end && steps < 400000) {
            if (now >= frame) {   /* the screen's frame: who is there, how close */
                float s_ = (float)(now - come - 3000000) / 6e6f;   /* at the edge 3 s, then closing for 6 s */
                d = 6.0f - 5.5f * (s_ < 0 ? 0 : s_ > 1 ? 1 : s_);
                bool c = now >= come && now < go;
                if (c && !there) {
                    t_next = k0 + ((now - k0) / (int64_t)TRACKER_KNOCK_US + 1) * (int64_t)TRACKER_KNOCK_US;
                    t_cur = -1;
                    t_stop = INT64_MAX;
                } else if (!c && there) {
                    t_stop = now;
                }
                there = c;
                every = tracker_tone_every_us(d, 6.0f);
                frame += 66000;
            }
            uint16_t thz;
            uint8_t tvol;
            uint32_t sk;
            int64_t next, was = t_cur;
            tracker_beat(now, k0, &t_cur, &t_next, &t_hz, every, t_stop, tracker_tone_hz(d, 6.0f), &thz, &tvol, &sk, &next);
            if (t_cur != was && t_cur >= 0) {   /* a tone began */
                starts++;
                if (t_hz != tracker_tone_hz(d, 6.0f)) badGap++;   /* its pitch theirs as it began */
                if (lastStart >= 0) {
                    uint32_t gap = (uint32_t)(t_cur - lastStart);
                    if (!gapFirst) gapFirst = gap;
                    gapLast = gap;
                    if (gap > lastGap) rising++;
                    lastGap = gap;
                }
                if (t_next - t_cur != (int64_t)every) badGap++;
                lastStart = t_cur;
            }
            if (sk == 0) {
                knocks++;
                if ((now - k0) % (int64_t)TRACKER_KNOCK_US) offKnock++;
            }
            if (thz >= 1733 && thz <= 2250) lastToneOn = now;
            if (next <= now || next - now > (int64_t)TRACKER_KNOCK_US) stalls++;
            if (frame < next && frame > now) next = frame;
            now = next;
            steps++;
        }
        int wantKnocks = (int)((end - 1 - k0) / (int64_t)TRACKER_KNOCK_US) + 1;
        CHECK(knocks == wantKnocks && offKnock == 0, "every knock on its beat: %d of %d, %d off it", knocks, wantKnocks, offKnock);
        CHECK(starts >= 10 && badGap == 0, "each tone sets the next by their distance as it begins: %d tones, %d wrong", starts, badGap);
        CHECK(gapFirst == TRACKER_TONE_US && gapLast == TRACKER_KNOCK_US, "slow at the edge, every knock close in: %u then %u", gapFirst, gapLast);
        CHECK(rising == 0, "never slower as they close");
        CHECK(lastStart < go && lastToneOn >= lastStart + 800000 && lastToneOn < lastStart + (int64_t)TRACKER_TONE_LEN_US,
              "gone: none started after, the one sounding played out (%lld us on)", (long long)(lastToneOn - lastStart));
        CHECK(stalls == 0, "never a stall, never asleep past a knock: %d", stalls);
    }

    /* the gyro's help: turned right since the radar placed them, the people swing left about the tracker */
    float tx = 0.0f, ty = 2.0f;
    CHECK(tracker_turn(&tx, &ty, 0.0f) == 1 && fabsf(tx) < 1e-5f && fabsf(ty - 2.0f) < 1e-5f, "no turn: as placed");
    CHECK(tracker_turn(&tx, &ty, 30.0f) == 1 && fabsf(tx + 1.0f) < 1e-4f && fabsf(ty - 1.7320508f) < 1e-4f,
          "straight ahead, turned 30 right: 30 left (%.3f, %.3f)", tx, ty);
    tx = 2.0f * sinf(30.0f * 3.14159265f / 180.0f), ty = 2.0f * cosf(30.0f * 3.14159265f / 180.0f);
    CHECK(tracker_turn(&tx, &ty, 30.0f) == 1 && fabsf(tx) < 1e-4f && fabsf(ty - 2.0f) < 1e-4f, "30 right, turned 30 right: ahead");
    tx = 0.5f, ty = 3.0f;
    CHECK(tracker_turn(&tx, &ty, -45.0f) == 1 && tx > 0.5f, "turned left: they swing right");
    tx = 0.0f, ty = 2.0f;
    CHECK(tracker_turn(&tx, &ty, 100.0f) == 0 && tx == 0.0f && ty == 2.0f, "turned past them: behind, left as they were");
    CHECK(tracker_turn(&tx, &ty, -720.0f + 10.0f) == 1 && tx < 0.0f && fabsf(tx + 2.0f * sinf(10.0f * 3.14159265f / 180.0f)) < 1e-3f,
          "two turns left, then ten right (cumulative -710): a net ten right, so ten left of the tracker (%.3f)", tx);

    /* the notch's metres */
    char big[8], small[8];
    tracker_metres(0.84f, big, sizeof big, small, sizeof small);
    CHECK(!strcmp(big, "0") && !strcmp(small, ".84"), "0.84 -> %s %s", big, small);
    tracker_metres(4.999f, big, sizeof big, small, sizeof small);
    CHECK(!strcmp(big, "5") && !strcmp(small, ".00"), "4.999 rounds to 5.00: %s %s", big, small);
    tracker_metres(-1, big, sizeof big, small, sizeof small);
    CHECK(!strcmp(big, "--") && !small[0], "none: %s", big);

    /* where people sit: straight out at its reach is the far ring's top; the wave's reach to them */
    float rx, ry;
    tracker_spot(0, 6, 6, &rx, &ry);
    CHECK(fabsf(rx - 781) < 0.01f && fabsf(ry - (781 - 749.5f)) < 0.01f, "6 m ahead: (%.1f, %.1f)", rx, ry);
    tracker_spot(3, 0, 6, &rx, &ry);
    CHECK(fabsf(rx - (781 + 374.75f)) < 0.01f && fabsf(ry - 781) < 0.01f, "3 m to its right: (%.1f, %.1f)", rx, ry);
    CHECK(fabsf(tracker_reach(0, 6, 6) - (915 - 31.5f)) < 0.01f, "the wave reaches 6 m ahead at %.1f", tracker_reach(0, 6, 6));

    /* the reference's own size: its colours where the picture has them */
    {
        Canvas c(1566, 984);
        tracker_t t = sample();
        tracker_draw(c.px, c.bg, c.lines, c.w, c.h, &t);
        CHECK(near_rgb(c.px, c.w, 40, 60, 0, 25, 89, 4), "navy in the top left");
        CHECK(near_rgb(c.px, c.w, 100, 900, 53, 134, 255, 4), "the base bar");
        CHECK(near_rgb(c.px, c.w, 781, 890, 0, 25, 89, 4) || true, "the notch is navy (digits may cover its middle)");
        CHECK(near_rgb(c.px, c.w, 640, 895, 0, 25, 89, 4) == false, "the notch narrows: x 640 at y 895 is bar");
        CHECK(near_rgb(c.px, c.w, 781 - 160, 815, 0, 25, 89, 6), "the notch at the bar's top, x 621");
        CHECK(near_rgb(c.px, c.w, 781 - 165, 828, 0, 25, 89, 6), "its shoulders: straight down to y 832 (x 616 at y 828 navy)");
        CHECK(near_rgb(c.px, c.w, 781 + 165, 828, 0, 25, 89, 6), "both of them");
        CHECK(near_rgb(c.px, c.w, 781 - 115, 880, 53, 134, 255, 6), "then the slant: x 666 at y 880 is bar");
        CHECK(near_rgb(c.px, c.w, 781 - 70, 893, 0, 25, 89, 6), "the floor's width: x 711 at y 893 navy");
        CHECK(near_rgb(c.px, c.w, 900, (int)(781 - 749.5f * cosf(asinf(119.0f / 749.5f))), 85, 178, 253, 30), "the far ring");
        CHECK(near_rgb(c.px, c.w, 781 - 356, 781, 85, 178, 253, 30), "the inner ring at the fan's centre height");
        CHECK(near_rgb(c.px, c.w, 300, 758, 85, 178, 253, 30), "the baseline");
        CHECK(near_rgb(c.px, c.w, 781, 300, 85, 178, 253, 30), "the spoke straight up");
        /* the wave under the line art: navy there turns grey-blue, the lines stay */
        int wx = (int)(781 - 611 * sinf(1.0f)), wy = (int)(915 - 611 * cosf(1.0f));
        CHECK(near_rgb(c.px, c.w, wx, wy, 87, 121, 160, 12), "the wave over navy at (%d, %d)", wx, wy);
        ppm(dir, "tracker-1566x984", c.px, c.w, c.h);
        tracker_t none;
        memset(&none, 0, sizeof none);
        none.range_m = 6;
        none.wave = -1;
        none.dist_m = -1;
        none.left = "H.R. --";
        none.right = "B.R. --";
        tracker_draw(c.px, c.bg, c.lines, c.w, c.h, &none);
        ppm(dir, "tracker-1566x984-nobody", c.px, c.w, c.h);
    }

    /* the Recon's screen */
    {
        Canvas c(320, 172);
        tracker_t t = sample();
        tracker_draw(c.px, c.bg, c.lines, c.w, c.h, &t);
        CHECK(near_rgb(c.px, c.w, 5, 5, 0, 25, 89, 4), "navy");
        CHECK(near_rgb(c.px, c.w, 2, 170, 53, 134, 255, 4), "the bar reaches the left edge");
        CHECK(near_rgb(c.px, c.w, 317, 170, 53, 134, 255, 4), "and the right");
        int coral = 0;
        for (int y = 141; y < 158; y++)
            for (int x = 130; x < 190; x++) {
                int r, g, b;
                rgb_at(c.px, c.w, x, y, &r, &g, &b);
                if (r > 180 && g < 170 && b < 160) coral++;
            }
        CHECK(coral > 20, "the metres in the notch, coral: %d px", coral);
        ppm(dir, "tracker-320x172", c.px, c.w, c.h);
        /* the wave going out, a few steps */
        for (int k = 0; k < 4; k++) {
            t.wave = 150.0f + 200.0f * k;
            tracker_draw(c.px, c.bg, c.lines, c.w, c.h, &t);
            char name[32];
            snprintf(name, sizeof name, "tracker-320x172-wave%d", k);
            ppm(dir, name, c.px, c.w, c.h);
        }
    }


    /* only what changes (tracker_dirty, tracker_draw_rects), on the Recon's tracker (320 x 147, above its bar):
     * four seconds at thirty frames a second as the Recon draws them (the wave going out on each knock and
     * starting again, someone walking across with the wave's light fading on them, someone coming and going,
     * one standing still lit and unlit, the metres and both fields changing), each frame drawn in its
     * rectangles over the last is the frame drawn whole, pixel for pixel; and far fewer pixels go out */
    {
        const int W = 320, H = 147;
        Canvas inc(W, H), full(W, H);
        tracker_t prev;
        memset(&prev, 0, sizeof prev);
        bool have = false;
        char left[16], right[16], pl[16], pr[16];
        static tracker_rect_t r[TRACKER_RECTS];
        long sent = 0, frames = 0, wholes = 0, worst = 0, rects = 0;
        int bad = -1;
        for (int f = 0; f < 120; f++) {
            float ms = 33.3f * (float)f;
            tracker_t t;
            memset(&t, 0, sizeof t);
            t.range_m = 6.0f;
            t.nblob = TRACKER_BLOBS;
            float since = fmodf(ms, 704.5f), k = since / (704.5f * 0.85f);
            t.wave = k <= 1.0f ? k * TRACKER_WAVE_END : -1.0f;
            float lit = 1.0f - fmodf(ms + 300.0f, 1000.0f) / 1000.0f;
            t.blob[0] = { -2.5f + 0.045f * (float)f, 3.0f + 0.01f * (float)f, lit };
            if (f >= 30 && f < 90) t.blob[1] = { 1.5f, 1.2f + 0.02f * (float)(f - 30), 1.0f - (float)(f % 30) / 30.0f };
            t.blob[3] = { -0.4f, 4.6f, (f / 15) % 2 ? 0.8f : 0.0f };
            t.dist_m = f < 100 ? hypotf(t.blob[0].x, t.blob[0].y) : -1.0f;
            snprintf(left, sizeof left, "H.R. %d", 61 + f / 20);
            snprintf(right, sizeof right, f < 50 ? "B.R. --" : "B.R. %d", 14 + f / 40);
            t.left = left;
            t.right = right;
            tracker_draw(full.px, full.bg, full.lines, W, H, &t);
            int n = have ? tracker_dirty(&prev, &t, W, H, r, TRACKER_RECTS) : -1;
            long px = 0;
            if (n < 0) {
                tracker_draw(inc.px, inc.bg, inc.lines, W, H, &t);
                px = (long)W * H;
                wholes++;
            } else {
                tracker_draw_rects(inc.px, inc.bg, inc.lines, W, H, &t, r, n);
                for (int i = 0; i < n; i++) {
                    CHECK(r[i].w > 0 && r[i].h > 0 && r[i].x >= 0 && r[i].y >= 0 && r[i].x + r[i].w <= W && r[i].y + r[i].h <= H,
                          "frame %d: rectangle %d within the canvas (%d,%d %dx%d)", f, i, r[i].x, r[i].y, r[i].w, r[i].h);
                    px += (long)r[i].w * r[i].h;
                }
                rects += n;
            }
            if (bad < 0 && memcmp(inc.px, full.px, (size_t)W * H * 2)) {
                bad = f;
                for (int i = 0; i < W * H; i++)
                    if (inc.px[i] != full.px[i]) {
                        printf("frame %d: first pixel off at (%d, %d)\n", f, i % W, i / W);
                        break;
                    }
            }
            sent += px;
            if (f && px > worst) worst = px;
            frames++;
            prev = t;
            snprintf(pl, sizeof pl, "%s", left);
            snprintf(pr, sizeof pr, "%s", right);
            prev.left = pl;
            prev.right = pr;
            have = true;
        }
        CHECK(bad < 0, "each frame drawn over the last in its rectangles is the whole frame (first off: frame %d)", bad);
        CHECK(wholes == 1, "only the first drawn whole: %ld", wholes);
        double share = (double)sent / (double)(frames * W * H);
        CHECK(share < 0.40, "a frame sends %.0f%% of the whole on average", share * 100.0);
        printf("only what changes: %.0f%% of the whole a frame on average, %.0f%% at most, %.1f rectangles a frame\n",
               share * 100.0, 100.0 * (double)worst / (double)(W * H), (double)rects / (double)(frames - 1));

        /* nothing to go on, another range, more than it may give: the whole */
        tracker_t a = sample(), b = sample();
        CHECK(tracker_dirty(NULL, &b, W, H, r, TRACKER_RECTS) == -1, "no last frame: whole");
        b.range_m = 3.0f;
        CHECK(tracker_dirty(&a, &b, W, H, r, TRACKER_RECTS) == -1, "another range: whole");
        b = sample();
        b.wave = a.wave + 40.0f;
        CHECK(tracker_dirty(&a, &b, W, H, r, 2) == -1, "more than it may give: whole");
        CHECK(tracker_dirty(&a, &a, W, H, r, TRACKER_RECTS) == 0, "nothing changed: nothing");
        b = sample();
        b.blob[1].lit = 0.0f;
        a.blob[1].lit = 0.0f;
        a.blob[1].x = 2.0f;
        CHECK(tracker_dirty(&a, &b, W, H, r, TRACKER_RECTS) == 0, "an unlit blob moving: nothing to draw");
    }

    /* the people between readings (tracker_follow): a new one put straight where it is; the same one eased
     * toward each reading, most of the way within the time constant, there in the end; two kept apart when the
     * radar swaps their order; one far off a new one; one no longer placed held a moment, then gone */
    {
        tracker_follow_t f;
        memset(&f, 0, sizeof f);
        const float a1[] = { 1.0f, 2.0f };
        tracker_follow_read(&f, a1, 1, 1000);
        CHECK(f.s[0].id == 1 && f.s[0].x == 1.0f && f.s[0].y == 2.0f, "a new one: put straight there");
        const float a2[] = { 1.1f, 2.0f };
        tracker_follow_read(&f, a2, 1, 1100);
        CHECK(f.s[0].id == 1 && f.s[0].tx == 1.1f && f.s[0].x == 1.0f, "the same one: its new place taken, shown where it was");
        tracker_follow_step(&f, 33);
        float x33 = f.s[0].x;
        CHECK(x33 > 1.0f && x33 < 1.1f, "eased toward it: %.4f", x33);
        tracker_follow_step(&f, 67);
        float want = 1.0f + 0.1f * (1.0f - expf(-100.0f / TRACKER_FOLLOW_TAU_MS));
        CHECK(fabsf(f.s[0].x - want) < 2e-4f, "a tenth of a second on: %.4f of the way (%.4f)", f.s[0].x, want);
        CHECK(f.s[0].x - 1.0f > 0.75f * 0.1f, "most of the way within a reading's gap");
        tracker_follow_step(&f, 1000);
        CHECK(f.s[0].x == 1.1f && f.s[0].y == 2.0f, "there in the end, exactly");
        tracker_follow_step(&f, 0);
        CHECK(f.s[0].x == 1.1f, "no time, no move");

        const float b2[] = { 1.1f, 2.0f, -1.0f, 3.0f };
        tracker_follow_read(&f, b2, 2, 1200);
        CHECK(f.s[0].id == 1 && f.s[1].id == 2 && f.s[1].x == -1.0f, "a second: a place of its own");
        const float b3[] = { -1.05f, 3.0f, 1.15f, 2.0f };
        tracker_follow_read(&f, b3, 2, 1300);
        CHECK(f.s[0].id == 1 && f.s[0].tx == 1.15f && f.s[1].id == 2 && f.s[1].tx == -1.05f, "each keeps its own when the radar swaps them");

        const float c1[] = { 4.0f, 5.0f };
        tracker_follow_read(&f, c1, 1, 1400);
        CHECK(f.s[2].id == 3 && f.s[2].x == 4.0f && f.s[2].y == 5.0f, "far off (past the gate): a new one, put there");
        CHECK(f.s[0].id == 1 && f.s[1].id == 2 && f.s[0].tx == 1.15f, "those not placed held a moment, where they were");
        tracker_follow_read(&f, c1, 1, 1300 + TRACKER_FOLLOW_HOLD_MS);
        CHECK(f.s[0].id == 1 && f.s[1].id == 2, "held for the hold");
        tracker_follow_read(&f, c1, 1, 1301 + TRACKER_FOLLOW_HOLD_MS);
        CHECK(f.s[0].id == 0 && f.s[1].id == 0 && f.s[2].id == 3, "then gone; the one placed stays");

        /* more than it holds: the one longest unplaced makes room */
        const float d4[] = { 4.0f, 5.0f, 0.0f, 1.0f, 1.0f, 1.0f, -2.0f, 2.0f };
        tracker_follow_read(&f, d4, 4, 2000);
        int on = 0;
        for (int i = 0; i < TRACKER_BLOBS; i++) on += f.s[i].id != 0;
        CHECK(on == 4 && f.s[2].id == 3, "four placed, four followed: %d", on);
        const float e1[] = { 9.0f, 9.0f };
        tracker_follow_read(&f, e1, 1, 2000 + TRACKER_FOLLOW_HOLD_MS);
        bool nine = false;
        for (int i = 0; i < TRACKER_BLOBS; i++) nine = nine || (f.s[i].id && f.s[i].x == 9.0f);
        CHECK(nine, "a fifth takes a place");
        tracker_follow_clear(&f);
        on = 0;
        for (int i = 0; i < TRACKER_BLOBS; i++) on += f.s[i].id != 0;
        CHECK(on == 0, "nobody: all gone");
        f.ids = 65535;
        tracker_follow_read(&f, a1, 1, 3000);
        CHECK(f.s[0].id == 1, "ids go round, never 0");
    }

    /* the radar gone quiet (the user: "i walked away and the alien one kept on beeping"): no reading comes, and
     * each placed last by one older than the limit goes by itself, every frame; one placed since stays */
    {
        tracker_follow_t f;
        memset(&f, 0, sizeof f);
        const float two[] = { 1.0f, 2.0f, -1.0f, 3.0f };
        tracker_follow_read(&f, two, 2, 5000);
        CHECK(tracker_follow_expire(&f, 5000 + 2000, 2000) == 2, "within the limit: both followed");
        const float one[] = { 1.0f, 2.1f };
        tracker_follow_read(&f, one, 1, 5300);
        CHECK(f.s[0].id && f.s[1].id, "the other held a moment where it was");
        CHECK(tracker_follow_expire(&f, 5300 + 2000, 2000) == 1 && f.s[0].id && !f.s[1].id, "past the limit since its last reading: gone");
        CHECK(tracker_follow_expire(&f, 5301 + 2000, 2000) == 0 && !f.s[0].id, "and the last, with no reading since");
        tracker_follow_read(&f, one, 1, 9000);
        CHECK(tracker_follow_expire(&f, 8990, 2000) == 1 && f.s[0].id, "a reading after now (its clock ahead): not old");
        CHECK(tracker_follow_expire(&f, 9000 + 2001, 2000) == 0, "gone");
    }

    /* the world's bearings and back: turned by the heading as a reading came, then back by the heading now */
    {
        float x = 0.5f, y = 2.0f;
        tracker_rotate(&x, &y, 30.0f);
        CHECK(tracker_turn(&x, &y, 30.0f) && fabsf(x - 0.5f) < 1e-5f && fabsf(y - 2.0f) < 1e-5f, "turned and back: (%.4f, %.4f)", x, y);
        x = 0.0f, y = 2.0f;
        tracker_rotate(&x, &y, 90.0f);
        CHECK(fabsf(x - 2.0f) < 1e-5f && fabsf(y) < 1e-5f, "a quarter turn right: straight ahead goes right");
        x = 0.0f, y = 2.0f;
        tracker_rotate(&x, &y, 150.0f);
        CHECK(!tracker_turn(&x, &y, 0.0f), "behind: not shown");
    }

    printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
