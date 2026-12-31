// link_frame_test: the C5's FPV video as the display takes it in (lib/recon_shell/src/
// link_frame_core.h). A frame whole, then several in one pass (the newest whole frame shown, never
// part of the next); an INFO lost (the next frame's first row completes the frame); rows lost and
// rows that would not decode (the row shown before stays, as with one buffer); an INFO that counts
// no rows; one buffer only (rows straight into the picture, as before); no picture at all; the
// frame counter's wrap. The INFOs: each in turn, oldest first; a full queue pushing out the oldest;
// ones that waited over a second behind a newer one passed by, the newest never. Then 20000 packets
// of a link that loses rows, INFOs and whole stretches, checked against a model of what the screen
// should show, and that the picture never changes between two completed frames.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "link_frame_core.h"

static int checks = 0, fails = 0;
static void check(bool c, const char *what, long a = 0, long b = 0)
{
    checks++;
    if (c) return;
    fails++;
    if (fails <= 30) printf("FAIL %s (%ld, %ld)\n", what, a, b);
}

/* A row's pixels name its frame and its row, so the picture says where each row came from. */
static uint16_t tag(int frame, int y) { return (uint16_t)(((frame & 0xff) << 8) | (y & 0xff)); }

static void put_row(lf_t *f, int frame, int y, uint32_t now, bool decodes = true)
{
    uint16_t *d = lf_row_place(f, (uint8_t)frame, y, now);
    if (!d || !decodes) return;          /* a row that would not decode: nothing written, not done */
    for (int x = 0; x < LINK_W; ++x) d[x] = tag(frame, y);
    lf_row_done(f, y);
}

static bool info(lf_t *f, int frame, int rows, uint32_t now, uint8_t mark = 0)
{
    uint8_t b[LINK_INFO_LEN] = {};
    b[LINK_INFO_ROWS] = (uint8_t)rows;
    b[LINK_INFO_CHANNEL] = mark;         /* which INFO this is, for the queue's order */
    (void)frame;
    return lf_info(f, b, now);
}

/* Row y of the picture shown: the frame it came from (-1: rows disagree within it). */
static int shown_frame(const lf_t *f, int y)
{
    const uint16_t *r = f->shown + (size_t)y * LINK_W;
    for (int x = 1; x < LINK_W; ++x)
        if (r[x] != r[0]) return -1;
    if ((r[0] & 0xff) != (y & 0xff)) return -1;
    return r[0] >> 8;
}

static void frame_whole(lf_t *f, int frame, uint32_t now)
{
    for (int y = 0; y < LINK_H; ++y) put_row(f, frame, y, now);
}

int main()
{
    std::vector<uint16_t> a(LINK_W * LINK_H), b(LINK_W * LINK_H);
    lf_t f;

    /* -------------------------------------------------- one frame, then several in one pass */
    lf_init(&f, a.data(), b.data());
    check(!lf_frame_fresh(&f), "nothing fresh at the start");
    frame_whole(&f, 5, 100);
    check(!lf_frame_fresh(&f), "rows alone complete nothing");
    check(info(&f, 5, LINK_H, 101), "an INFO with rows completes the frame");
    check(lf_frame_fresh(&f), "fresh after the frame");
    check(!lf_frame_fresh(&f), "fresh once");
    {
        bool all = true;
        for (int y = 0; y < LINK_H; ++y) all = all && shown_frame(&f, y) == 5;
        check(all, "frame 5 shown whole");
        check(f.frame_ms == 101, "its time", (long)f.frame_ms, 101);
    }
    frame_whole(&f, 6, 140);
    check(info(&f, 6, LINK_H, 141), "frame 6 completed");
    for (int y = 0; y < 50; ++y) put_row(&f, 7, y, 150);      /* a third frame's start in the same pass */
    check(lf_frame_fresh(&f), "fresh after two frames in a pass");
    {
        bool all = true;
        for (int y = 0; y < LINK_H; ++y) all = all && shown_frame(&f, y) == 6;
        check(all, "frame 6 shown whole, none of frame 7's rows in it");
    }

    /* -------------------------------------------------- an INFO lost */
    for (int y = 50; y < LINK_H; ++y) put_row(&f, 7, y, 160);  /* frame 7's INFO never comes */
    put_row(&f, 8, 0, 180);
    check(lf_frame_fresh(&f), "the next frame's first row completes the one whose INFO was lost");
    {
        bool all = true;
        for (int y = 0; y < LINK_H; ++y) all = all && shown_frame(&f, y) == 7;
        check(all, "frame 7 shown whole");
    }
    for (int y = 1; y < LINK_H; ++y) put_row(&f, 8, y, 181);
    check(info(&f, 8, LINK_H, 182), "frame 8 completed");

    /* -------------------------------------------------- rows lost, rows that would not decode */
    for (int y = 0; y < LINK_H; ++y) {
        if (y >= 20 && y < 30) continue;                        /* lost */
        put_row(&f, 9, y, 200, y != 40 && y != 167);            /* 40 and 167 would not decode */
    }
    check(info(&f, 9, LINK_H, 201), "frame 9 completed");
    {
        bool ok = true;
        for (int y = 0; y < LINK_H; ++y) {
            const bool missing = (y >= 20 && y < 30) || y == 40 || y == 167;
            ok = ok && shown_frame(&f, y) == (missing ? 8 : 9);
        }
        check(ok, "a row the frame did not bring keeps the one shown before");
    }
    /* the next frame brings every row: none of the earlier frames' left */
    frame_whole(&f, 10, 220);
    check(info(&f, 10, LINK_H, 221), "frame 10 completed");
    {
        bool all = true;
        for (int y = 0; y < LINK_H; ++y) all = all && shown_frame(&f, y) == 10;
        check(all, "frame 10 shown whole after a frame with rows missing");
    }

    /* -------------------------------------------------- an INFO that counts no rows */
    for (int y = 0; y < 30; ++y) put_row(&f, 11, y, 240);
    check(!info(&f, 11, 0, 241), "an INFO counting no rows completes nothing");
    lf_frame_fresh(&f);
    for (int y = 30; y < LINK_H; ++y) put_row(&f, 12, y, 260);   /* the next frame brings rows 30 on */
    check(info(&f, 12, LINK_H, 261), "frame 12 completed");
    {
        bool ok = true;
        for (int y = 0; y < LINK_H; ++y) ok = ok && shown_frame(&f, y) == (y < 30 ? 10 : 12);
        check(ok, "rows the uncounted INFO closed are not the next frame's");
    }

    /* -------------------------------------------------- the frame counter wraps */
    frame_whole(&f, 255, 280);
    put_row(&f, 0, 0, 290);                                      /* 255's INFO lost, then 0 */
    {
        bool all = true;
        for (int y = 0; y < LINK_H; ++y) all = all && shown_frame(&f, y) == 255;
        check(all, "255 completed by frame 0's first row");
    }
    for (int y = 1; y < LINK_H; ++y) put_row(&f, 0, y, 291);
    check(info(&f, 0, LINK_H, 292), "frame 0 completed");
    check(shown_frame(&f, 100) == 0, "frame 0 shown", shown_frame(&f, 100), 0);

    /* -------------------------------------------------- rows out of range, no picture */
    check(lf_row_place(&f, 1, -1, 300) == NULL, "row -1: no place");
    check(lf_row_place(&f, 1, LINK_H, 300) == NULL, "row LINK_H: no place");
    {
        lf_t n;
        lf_init(&n, NULL, b.data());
        check(n.in == NULL, "no picture: no second buffer either");
        check(lf_row_place(&n, 1, 3, 10) == NULL, "no picture: no place for a row");
        check(!info(&n, 1, LINK_H, 11), "no picture: no frame completed");
        uint8_t o[LINK_INFO_LEN];
        check(lf_info_next(&n, 12, o), "no picture: the INFO still queued");
    }

    /* -------------------------------------------------- one buffer, as before */
    {
        std::vector<uint16_t> one(LINK_W * LINK_H);
        lf_t s;
        lf_init(&s, one.data(), NULL);
        frame_whole(&s, 1, 10);
        check(info(&s, 1, LINK_H, 11), "one buffer: frame 1 completed");
        check(s.shown == one.data(), "one buffer: the picture stays where it is");
        for (int y = 0; y < 10; ++y) put_row(&s, 2, y, 20);
        check(shown_frame(&s, 5) == 2 && shown_frame(&s, 50) == 1, "one buffer: rows straight into the picture",
              shown_frame(&s, 5), shown_frame(&s, 50));
    }

    /* -------------------------------------------------- the INFO queue */
    {
        lf_t q;
        lf_init(&q, a.data(), b.data());
        uint8_t o[LINK_INFO_LEN];
        check(!lf_info_next(&q, 0, o), "no INFO yet");
        for (int i = 0; i < 5; ++i) info(&q, i, 0, 1000 + (uint32_t)i, (uint8_t)i);
        bool order = true;
        for (int i = 0; i < 5; ++i) order = order && lf_info_next(&q, 1010, o) && o[LINK_INFO_CHANNEL] == i;
        check(order, "each INFO in turn, oldest first");
        check(!lf_info_next(&q, 1010, o), "then none");

        for (int i = 0; i < LF_INFO_Q + 4; ++i) info(&q, i, 0, 2000 + (uint32_t)i, (uint8_t)i);
        check(q.q_lost == 4, "a full queue: the 4 oldest pushed out", (long)q.q_lost, 4);
        bool kept = true;
        for (int i = 4; i < LF_INFO_Q + 4; ++i) kept = kept && lf_info_next(&q, 2030, o) && o[LINK_INFO_CHANNEL] == i;
        check(kept, "the newest LF_INFO_Q kept, in order");

        for (int i = 0; i < 6; ++i) info(&q, i, 0, 3000 + 100 * (uint32_t)i, (uint8_t)(10 + i));   /* 3000 .. 3500 */
        check(lf_info_next(&q, 4250, o) && o[LINK_INFO_CHANNEL] == 13, "over a second behind a newer one: passed by",
              o[LINK_INFO_CHANNEL], 13);
        check(lf_info_next(&q, 4250, o) && o[LINK_INFO_CHANNEL] == 14, "then the next", o[LINK_INFO_CHANNEL], 14);
        check(lf_info_next(&q, 4250, o) && o[LINK_INFO_CHANNEL] == 15, "then the newest", o[LINK_INFO_CHANNEL], 15);
        check(!lf_info_next(&q, 4250, o), "then none");

        info(&q, 0, 0, 5000, 42);
        check(lf_info_next(&q, 900000, o) && o[LINK_INFO_CHANNEL] == 42, "the newest never passed by, however old");
    }

    /* -------------------------------------------------- a lossy link, against a model */
    {
        lf_t r;
        std::vector<uint16_t> p0(LINK_W * LINK_H), p1(LINK_W * LINK_H);
        for (int y = 0; y < LINK_H; ++y)                /* the picture before: "frame 0" */
            for (int x = 0; x < LINK_W; ++x) p0[(size_t)y * LINK_W + x] = p1[(size_t)y * LINK_W + x] = tag(0, y);
        lf_init(&r, p0.data(), p1.data());
        int model[LINK_H];                  /* the frame each row of the picture should come from */
        int incoming[LINK_H];               /* the frame coming in's rows: its id, or -1 */
        for (int y = 0; y < LINK_H; ++y) model[y] = 0, incoming[y] = -1;
        int cur = -1, cur_rows = 0;         /* the model's frame coming in */
        std::vector<uint16_t> snap(LINK_W * LINK_H);
        bool have_snap = false;
        uint32_t now = 1000;
        unsigned seed = 12345;
        auto rnd = [&seed](unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; };
        auto complete = [&]() {
            for (int y = 0; y < LINK_H; ++y)
                if (incoming[y] >= 0) model[y] = incoming[y];
            for (int y = 0; y < LINK_H; ++y) incoming[y] = -1;
            cur_rows = 0;
        };
        int frame = 0, completed = 0, torn = 0, wrong = 0, moved = 0;
        for (int pkt = 0; pkt < 20000;) {
            frame = (frame + 1) & 0xff;
            const bool lose_info = rnd(8) == 0;
            const bool burst = rnd(16) == 0;           /* a stretch of the link gone: rows and maybe the INFO */
            const int burst_at = (int)rnd(LINK_H), burst_len = 1 + (int)rnd(60);
            for (int y = 0; y < LINK_H; ++y, ++pkt) {
                now += 1;
                if (rnd(50) == 0) continue;                                  /* a row lost */
                if (burst && y >= burst_at && y < burst_at + burst_len) continue;
                const bool decodes = rnd(80) != 0;
                /* the model: a new frame while rows of another came in completes that one */
                if (cur >= 0 && frame != cur && cur_rows > 0) complete();
                cur = frame;
                const uint32_t before = r.frames;
                put_row(&r, frame, y, now, decodes);
                if (r.frames != before) {
                    completed++;
                    have_snap = false;
                }
                if (decodes) {
                    incoming[y] = frame;
                    cur_rows++;
                }
                if (have_snap && memcmp(snap.data(), r.shown, snap.size() * 2)) moved++;
            }
            if (!lose_info && !(burst && burst_at + burst_len > LINK_H)) {
                now += 1;
                const bool done = info(&r, frame, LINK_H, now);
                const bool model_done = cur_rows > 0;
                if (model_done) complete();
                else for (int y = 0; y < LINK_H; ++y) incoming[y] = -1;
                cur = -1;
                cur_rows = 0;
                check(done == model_done, "an INFO completes a frame as the model says", done, model_done);
                if (done) completed++;
                pkt++;
            }
            /* the screen: the picture as the model has it, row by row, never two frames in one row */
            for (int y = 0; y < LINK_H; ++y) {
                const int s = shown_frame(&r, y);
                if (s < 0) torn++;
                else if (s != model[y]) wrong++;
            }
            memcpy(snap.data(), r.shown, snap.size() * 2);
            have_snap = true;
            uint8_t o[LINK_INFO_LEN];
            while (lf_info_next(&r, now, o)) {}
        }
        check(completed > 50, "frames completed on the lossy link", completed, 50);
        check(torn == 0, "no row of the picture part one frame, part another", torn, 0);
        check(wrong == 0, "every row of the picture the model's", wrong, 0);
        check(moved == 0, "the picture never changes between two completed frames", moved, 0);
        printf("lossy link: %d frames completed\n", completed);
    }

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
