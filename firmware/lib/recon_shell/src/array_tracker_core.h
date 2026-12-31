/*
 * array_tracker_core.h - a radar array (radar_array_core.h) as the motion tracker, round: the tracker's own
 * look (tracker_core.h: navy, light blue line art, a wave out on each knock, each person a soft white blob
 * lit as the wave reaches them, the metres in coral) drawn as a whole circle, the array in the middle and
 * its front up, for the radars of one mount that see all the way round (the user: "alien mode too but a
 * circle version"). Rings with brackets, eight spokes with joints, a mark outside the far ring where each
 * radar faces; the wave goes out from the middle every way.
 *
 * Only what changes is sent (the whole picture takes the screen about 35 ms): a frame is drawn whole into
 * a buffer of its own, then at_diff finds the rows and runs that differ from the frame before, a few
 * rectangles a frame.
 *
 * Plain C, no hardware: host-tested (test/host/array_tracker_test.cpp renders it to pictures). Pixels are
 * RGB565 byte-swapped, as the panel takes them.
 */
#ifndef ARRAY_TRACKER_CORE_H
#define ARRAY_TRACKER_CORE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AT_FACES 8

/* Where the circle is on the canvas and what goes round its rim. */
typedef struct {
    int cx, cy, R;                 /* its middle and the far ring's radius, px */
    int nface;
    int16_t face[AT_FACES];        /* each radar's facing, degrees clockwise from the array's front */
} at_geom_t;

typedef struct {
    float x, y;                    /* metres in the array's frame: + to its right, + ahead */
    float lit;                     /* 0..1: full as the wave passes them, fading after; 0 not drawn */
} at_blob_t;

typedef struct {
    int16_t x, y, w, h;
} at_rect_t;

/* Its colours (packed for the panel): navy, the line art, the bar's blue, coral, the fields' pale blue. */
enum { AT_NAVY, AT_LINE, AT_BAR, AT_CORAL, AT_FIELD };
uint16_t at_colour(int which);

/* The picture without what moves (w x h pixels), and how much line art covers each pixel (w x h bytes),
 * so the wave passes under the lines. */
void at_draw_bg(uint16_t *bg, uint8_t *lines, int w, int h, const at_geom_t *g);

/* One frame into px (w x h): bg, then the wave (wave: its radius over the far ring's, 0..AT_WAVE_END; < 0
 * none out), then the blobs, placed reach metres to the far ring. */
#define AT_WAVE_END 1.08f
void at_draw(uint16_t *px, const uint16_t *bg, const uint8_t *lines, int w, int h, const at_geom_t *g, float reach,
             float wave, const at_blob_t *b, int nb);

/* Where (x, y) metres sits on the canvas, reach metres to the far ring (past it: on it); and how far out
 * the wave must be to reach it (its radius over the far ring's). */
void at_spot(const at_geom_t *g, float reach, float x, float y, float *px, float *py);
float at_reach(float x, float y, float reach);

/* What differs between frames a and b (w x h), in bands of AT_BAND rows: each band's runs of changed
 * columns (runs closer than AT_JOIN px joined). Into r, at most max: how many; -1 too many (send it whole). */
#define AT_BAND 8
#define AT_JOIN 12
int at_diff(const uint16_t *a, const uint16_t *b, int w, int h, at_rect_t *r, int max);

#ifdef __cplusplus
}
#endif

#endif
