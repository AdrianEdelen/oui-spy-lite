#pragma once
/**
 * link_frame_core.h - the C5's FPV video as the display takes it in (shell.cpp, on_packet).
 *
 * The shell loop takes in all the link brought each pass (one 4 KB read a pass fell behind the
 * video's up to 400 KB a second as soon as passes averaged over 10 ms, and the UART's buffer
 * overflowed: rows and INFOs lost). A pass can then bring the end of one frame, the whole of the
 * next and the start of a third, so:
 *
 *   the picture   rows go into the frame coming in (`in`), which trades places with the one shown
 *                 (`shown`, the shell's shell_fb) when it is whole: its INFO, or the next frame's
 *                 first row when its INFO was lost. What is shown is never part one frame and part
 *                 the next. A row the frame did not bring (lost, or one that would not decode) keeps
 *                 the one shown before, as it did with one buffer. With no second buffer (`in`
 *                 NULL) rows go straight into `shown`, as they always did.
 *   the INFOs     every one in turn for the FPV screen (lf_info_next), which otherwise sees only the
 *                 last of a pass's (a survey's channels, a lock). Ones that waited over
 *                 LF_INFO_STALE_MS behind a newer one (nobody looking: FPV not on screen) are passed
 *                 by; the newest never is. LF_INFO_Q at most wait: a new one pushes out the oldest.
 *
 * A frame is LINK_W x LINK_H RGB565 (link_proto.h). C and C++, nothing beyond the C library:
 * host-tested (test/host/link_frame_test.cpp).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "link_proto.h"

#define LF_ROW_WORDS     ((LINK_H + 31) / 32)
#define LF_INFO_Q        16
#define LF_INFO_STALE_MS 1000u

typedef struct {
    uint16_t *shown;                    /* the newest whole frame; NULL: no picture at all */
    uint16_t *in;                       /* the frame coming in; NULL: rows straight into shown */
    uint32_t rows_in[LF_ROW_WORDS];     /* the rows the frame coming in has brought */
    int frame;                          /* the frame coming in, -1 none */
    int rows;                           /* how many rows it has brought */
    bool fresh;                         /* a frame was completed since lf_frame_fresh() */
    uint32_t frame_ms;                  /* when the last one was */
    uint32_t frames;                    /* frames completed */
    struct {
        uint8_t b[LINK_INFO_LEN];
        uint32_t ms;
    } q[LF_INFO_Q];                     /* INFOs waiting for the screen, oldest at qr */
    uint8_t qr, qn;
    uint32_t q_lost;                    /* pushed out unseen by a newer one (the queue full) */
} lf_t;

static inline void lf_init(lf_t *f, uint16_t *shown, uint16_t *in)
{
    memset(f, 0, sizeof *f);
    f->shown = shown;
    f->in = shown ? in : NULL;
    f->frame = -1;
}

/* The frame coming in is whole: shown from now on. */
static inline void lf_complete(lf_t *f, uint32_t now)
{
    if (f->in) {
        for (int y = 0; y < LINK_H; ++y)
            if (!(f->rows_in[y >> 5] & (1u << (y & 31))))
                memcpy(f->in + (size_t)y * LINK_W, f->shown + (size_t)y * LINK_W, LINK_W * sizeof *f->in);
        uint16_t *t = f->shown;
        f->shown = f->in;
        f->in = t;
    }
    memset(f->rows_in, 0, sizeof f->rows_in);
    f->rows = 0;
    f->fresh = true;
    f->frame_ms = now;
    f->frames++;
}

/* Where row y of frame `id` goes (LINK_W pixels), NULL for none. A new frame while rows of
 * another came in completes that one first (its INFO was lost). Then lf_row_done once the row is
 * written whole; a row that could not be decoded is left out (the one shown before stays). */
static inline uint16_t *lf_row_place(lf_t *f, uint8_t id, int y, uint32_t now)
{
    if (y < 0 || y >= LINK_H || !f->shown) return NULL;
    if (f->frame >= 0 && id != (uint8_t)f->frame && f->rows > 0) lf_complete(f, now);
    f->frame = id;
    return (f->in ? f->in : f->shown) + (size_t)y * LINK_W;
}

static inline void lf_row_done(lf_t *f, int y)
{
    if (y < 0 || y >= LINK_H) return;
    f->rows_in[y >> 5] |= 1u << (y & 31);
    f->rows++;
}

/* An INFO (LINK_INFO_LEN bytes): queued for the screen, and it closes the frame coming in, which
 * is complete when the INFO counts rows and some came. True: a frame was completed. */
static inline bool lf_info(lf_t *f, const uint8_t *info, uint32_t now)
{
    if (f->qn == LF_INFO_Q) {
        f->qr = (uint8_t)((f->qr + 1) % LF_INFO_Q);
        f->qn--;
        f->q_lost++;
    }
    const unsigned i = (f->qr + f->qn) % LF_INFO_Q;
    memcpy(f->q[i].b, info, LINK_INFO_LEN);
    f->q[i].ms = now;
    f->qn++;
    const bool done = info[LINK_INFO_ROWS] > 0 && f->rows > 0;
    if (done) lf_complete(f, now);
    else memset(f->rows_in, 0, sizeof f->rows_in);   /* rows the INFO does not count: not the next frame's */
    f->rows = 0;
    f->frame = -1;
    return done;
}

/* The next INFO for the screen, oldest first, into out (LINK_INFO_LEN bytes). False: none. */
static inline bool lf_info_next(lf_t *f, uint32_t now, uint8_t *out)
{
    while (f->qn) {
        const unsigned i = f->qr;
        f->qr = (uint8_t)((f->qr + 1) % LF_INFO_Q);
        f->qn--;
        if (f->qn && now - f->q[i].ms > LF_INFO_STALE_MS) continue;   /* waited behind a newer one */
        memcpy(out, f->q[i].b, LINK_INFO_LEN);
        return true;
    }
    return false;
}

/* True once after each completed frame (or several: the newest is shown). */
static inline bool lf_frame_fresh(lf_t *f)
{
    const bool r = f->fresh;
    f->fresh = false;
    return r;
}
