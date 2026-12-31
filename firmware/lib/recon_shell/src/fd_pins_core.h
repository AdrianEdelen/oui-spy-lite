#pragma once
/**
 * fd_pins_core.h - FREEDRIVER's networks on the map (freedriver_map.cpp): the mark each one gets, where
 * the marks go when several networks were checked at one place (a car parked while the check goes through
 * what it hears), where a name goes beside its mark, and which mark a tap or the hardware buttons are on.
 *
 * A network that was checked is a pin: a round head off its place, a line down to it, so the heads of one
 * place stand round it side by side and the place stays clear for this Recon's own mark. One only heard is
 * a dot on its place. Everything is in pixels at the map's zoom from one fixed place, so the marks keep
 * where they are to each other while the map moves, and are worked out again only when a network or the
 * zoom changes.
 *
 * Plain C, no allocation (host-tested: test/host/fd_pins_test.cpp).
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The best first: what is drawn last (on top), takes the spot nearest its place, and wins a tap. */
enum { FP_INET, FP_PORTAL, FP_FAIL, FP_OPEN, FP_KINDS };

#define FP_SPOTS 18          /* round one place: two rings, 18 and 36 px from it */
#define FP_GAP   2           /* px clear between two heads */
#define FP_REACH 9           /* a tap this far off a mark's edge is still on it */

typedef struct {
    uint8_t kind;            /* FP_* */
    uint32_t key;            /* keeps it in the same place among its kind from one layout to the next */
    double u, v;             /* where it is: 0..1 across and down the world (fp_world) */
} fp_net_t;

typedef struct {
    uint8_t net;             /* which of the networks */
    uint8_t kind;
    bool pin;                /* a head off its place; false: a dot on it */
    int x, y;                /* its place */
    int hx, hy;              /* its head's middle (a dot's: its place) */
} fp_mark_t;

typedef struct { int x, y, w, h; } fp_box_t;

/* The radius of a mark of that kind, its black edge not counted: a pin's head, or a dot. */
int fp_radius(int kind, bool pin);

/* A position on the world's square (Web Mercator, as the map's tiles). */
void fp_world(double lat, double lon, double *u, double *v);

/* The marks of n networks (255 at most) on a world world_px pixels wide, from the place u0, v0, into out
 * (room for n), the best first. Checked ones stand round their places, the best nearest; one whose place
 * has no spot left is a dot there. */
void fp_layout(const fp_net_t *nets, int n, double world_px, double u0, double v0, fp_mark_t *out);

/* The mark a tap at x, y is on: the nearest by its head's edge or its line, the better on a tie; -1 none
 * within FP_REACH. */
int fp_hit(const fp_mark_t *m, int n, int x, int y);

/* The mark after cur (-1: the first) whose head is inside `in`, round the end; -1 when none is. */
int fp_next(const fp_mark_t *m, int n, int cur, fp_box_t in);

/* Where a name w x h goes by mark i: beside its head, first the side it leans to, else over or under it, whole
 * inside `in`, clear of every other head, of every pin's line and of the nt boxes taken. false: no room
 * (the name is not shown). */
bool fp_label(const fp_mark_t *m, int n, int i, int w, int h, fp_box_t in, const fp_box_t *taken, int nt,
              fp_box_t *out);

#ifdef __cplusplus
}
#endif
