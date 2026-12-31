/*
 * tracker_core.h - the motion tracker screen: a radar on the Grove port (the Seeed MR60BHA2 kit, sensors.h
 * sensors_radar) drawn as the user's motion tracker picture (their words: "mimic exactly, meteres have to
 * show right where it says meteres"): navy, light blue line art (two rings with brackets, spokes, joints, a
 * baseline), a wave going out from the tracker, the people it sees as soft white blobs, the metres to the
 * nearest one in coral in the base bar's notch, and real data in the bar's two fields (heart rate, breathing).
 *
 * Drawn to the reference picture's own measures (1566 x 984, its fan centred at (781, 781)), scaled by the
 * canvas height; the base bar and the baseline reach the canvas's edges, so a wider canvas shows more navy at
 * the sides. Plain C for the host tests (test/host/tracker_test.cpp renders it to pictures).
 *
 * Pixels are RGB565 byte-swapped, as the panel takes them (shell.h rgb565_swapped).
 */
#ifndef TRACKER_CORE_H
#define TRACKER_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TRACKER_BLOBS 4

typedef struct {
    float x, y;      /* metres: across the radar's face (+ to its right), out from it */
    float lit;       /* 0..1: full as the wave passes it, fading after */
} tracker_blob_t;

typedef struct {
    int nblob;
    tracker_blob_t blob[TRACKER_BLOBS];
    float wave;          /* the wave front's radius from the tracker, reference pixels; < 0: none out */
    float range_m;       /* metres to the far ring (the radar's reach) */
    float dist_m;        /* the notch's metres; < 0: none ("--") */
    const char *left;    /* the bar's fields: "H.R. 72", "B.R. 14" */
    const char *right;
} tracker_t;

/* The canvas's own pixel arrays for the cached art: the picture without what moves (w x h pixels), and
 * how much line art covers each pixel (w x h bytes, 0..255), so the wave can pass under the lines. */
void tracker_draw_bg(uint16_t *bg, uint8_t *lines, int w, int h);

/* One frame into px (w x h): a copy of bg, then the wave, the blobs, the metres and the fields. */
void tracker_draw(uint16_t *px, const uint16_t *bg, const uint8_t *lines, int w, int h, const tracker_t *t);

/* Only what changes, so a frame costs a fraction of the whole (the user: the motion tracker "has to be
 * realtime"; the whole picture takes the Recon's screen about 35 ms to send). A part of the canvas: */
typedef struct {
    int16_t x, y, w, h;
} tracker_rect_t;

#define TRACKER_RECTS 96   /* the most tracker_dirty gives: more, the whole canvas */

/* What changes on the canvas (w x h) from frame a to frame b: the wave's band where it was and where it is
 * (in bands of rows), each blob that moved, lit or faded (where it was and where it is), the metres and
 * the fields whose text changed. Into r, at most max: how many; -1 the whole canvas (no frame a, another
 * range, or more than max). Frame b drawn in just those (tracker_draw_rects) over frame a's pixels is
 * frame b, pixel for pixel. */
int tracker_dirty(const tracker_t *a, const tracker_t *b, int w, int h, tracker_rect_t *r, int max);

/* Frame t drawn into px within the n rectangles only: each bg there, then all of the frame that lies in it. */
void tracker_draw_rects(uint16_t *px, const uint16_t *bg, const uint8_t *lines, int w, int h, const tracker_t *t,
                        const tracker_rect_t *r, int n);

/* The people as the tracker shows them between the radar's readings: each reading's people matched to
 * those shown (the closest pairs first, within TRACKER_FOLLOW_GATE_M of where the last reading put them;
 * the rest new, put straight where they are), and each one shown eased toward where the newest reading
 * puts them, most of the way within TRACKER_FOLLOW_TAU_MS. With readings ten a second each blob is where
 * they are now, and never jumps. One a reading no longer has stays TRACKER_FOLLOW_HOLD_MS at its last place
 * (a radar loses someone for a reading or two), then goes. Each keeps its id while it follows the same
 * person, so the tracker keeps the wave's light on them. */
#define TRACKER_FOLLOW_GATE_M  1.5f
#define TRACKER_FOLLOW_TAU_MS  60.0f
#define TRACKER_FOLLOW_HOLD_MS 400u

typedef struct {
    uint16_t id;          /* new with each person taken up; 0: no one here */
    float x, y;           /* where they are shown, metres */
    float tx, ty;         /* where the newest reading with them put them */
    uint32_t seen_ms;     /* that reading's time */
} tracker_slot_t;

typedef struct {
    tracker_slot_t s[TRACKER_BLOBS];
    uint16_t ids;         /* the last id given */
} tracker_follow_t;

void tracker_follow_clear(tracker_follow_t *f);                                   /* nobody */
void tracker_follow_read(tracker_follow_t *f, const float *xy, int n, uint32_t now_ms);   /* a reading: n people, x y each */
void tracker_follow_step(tracker_follow_t *f, uint32_t dt_ms);                     /* dt_ms on: each eased toward its reading */
/* Each placed last by a reading more than max_ms before now: gone, every frame, whether readings come or not (a
 * radar gone quiet: no one is shown from an old reading, whatever the caller says). How many it still follows. */
int tracker_follow_expire(tracker_follow_t *f, uint32_t now_ms, uint32_t max_ms);

/* The place (x, y) metres with its bearing turned deg about the tracker (clockwise, right +): tracker_turn(x, y, -deg),
 * nothing left out behind. */
void tracker_rotate(float *x, float *y, float deg);

/* Where a person at (x, y) metres sits, in reference pixels (the far ring range_m out), and how far the
 * wave has to travel to reach them. */
void tracker_spot(float x, float y, float range_m, float *rx, float *ry);
float tracker_reach(float x, float y, float range_m);

/* A person at (x, y) metres as they would be after the tracker turned turn_deg (clockwise, right +) since the
 * radar placed them: they swing the other way about it. 1 still ahead of it (within 90 degrees either side),
 * 0 behind (left as they were). The IMU's help between the radar's reports (app_sensors.cpp). */
int tracker_turn(float *x, float *y, float turn_deg);

/* The wave's farthest reach (reference pixels): past the far ring at the top. */
#define TRACKER_WAVE_END 900.0f

/* The shell's smooth font (font_aa_data.h: its pixels, its sizes' offsets, the sizes it has), before the
 * first frame: its one copy lives in shell.cpp. */
void tracker_font(const uint8_t *px, const uint32_t *off, int smin, int smax);

/* The notch's text: whole metres big, the two decimals small ("0" and ".84"); "--" for none. */
void tracker_metres(float d, char *big, size_t nbig, char *small, size_t nsmall);

/* Its beat (the app's the same: tracker_sound.dart): a knock every TRACKER_KNOCK_US whoever is there and
 * however near, the waves going out on it; while someone is, the contact tone from the knock after they
 * came, at the nearest's pitch and as often as they are close, over the radar's own range (the user:
 * "remapping the detection sound to the exact detection distance that the device has ... slow at end of
 * detection range"): every TRACKER_TONE_US and low at its edge, as the user's reference has it,
 * quickening to every knock and climbing inside half a metre. Each tone sets when the next comes by how
 * close they are as it starts, so it drifts against the knocks, as there. */
#define TRACKER_KNOCK_US 704500u
#define TRACKER_TONE_US 1415000u
#define TRACKER_TONE_LEN_US 900000u   /* a tone: up to its loudest 0.22 s in, gone by 0.9 s */

/* How close someone d metres away is, for a radar that sees range_m out (none or under half a metre: 6):
 * 0 at the edge of what it sees, or farther, or nobody placed (d < 0 or NAN); 1 inside half a metre
 * (the app's trackerClose, the same). */
float tracker_close(float d, float range_m);
/* The contact tone's pitch by it: the reference's own, 1733 Hz at the edge up to 2250 Hz close in (the
 * app's trackerToneHz). */
uint16_t tracker_tone_hz(float d, float range_m);
/* The time from one tone to the next by it: TRACKER_TONE_US at the edge, quickening to every knock
 * (TRACKER_KNOCK_US) close in (the app's trackerToneEvery). */
uint32_t tracker_tone_every_us(float d, float range_m);

/* What the buzzer plays at a moment, since_knock_us after the last knock and since_tone_us after the
 * last tone began (< 0: none), its pitch tone_hz: the knock first (seven 8 ms notes of a click train,
 * 185 a second held, then falling to 104, as loud as the reference's knock in the piezo's band), else the
 * tone (10 ms steps, the reference's own envelope), else nothing. Out: the pitch (0: silent) and its loudness (tracker_vol); returns the us until
 * it changes of itself (UINT32_MAX: silent until the next knock or tone). */
uint32_t tracker_sound_note(uint32_t since_knock_us, int32_t since_tone_us, uint16_t tone_hz, uint16_t *hz, uint8_t *vol);

/* The beat at now (us, on esp_timer's clock): knocks every TRACKER_KNOCK_US from k0; the tone's round,
 * *t_cur the start of the tone sounding (< 0: none) and *t_next the next's (< 0: nobody), none starting
 * from t_stop (they went; the one sounding plays out). A tone due starts now: *t_cur takes it, *t_next
 * moves on by every_us (tracker_tone_every_us, by how close they are now) and *t_hz holds its pitch,
 * tone_hz now, for the whole of it (the app's tone, one sample, the same). Out: the note it plays
 * (tracker_sound_note's), the time since the last knock, and when it next changes (its note's end, the
 * next knock or the next tone): shell.cpp's buzzer timer steps to it. */
void tracker_beat(int64_t now, int64_t k0, int64_t *t_cur, int64_t *t_next, uint16_t *t_hz, uint32_t every_us,
                  int64_t t_stop, uint16_t tone_hz, uint16_t *hz, uint8_t *vol, uint32_t *since_knock_us, int64_t *next);

/* The buzzer's loudness (1..255, its pulse width: duty = asin(vol / 255) / pi) at which its 4 kHz piezo
 * sounds at L (0..1) of its loudest at hz: a pulse w wide rings it as sin(pi 4000 w), so w = asin(L) /
 * (pi 4000), its duty w hz, half at most. By duty alone, below 4 kHz its loudness rises and falls. */
uint8_t tracker_vol(uint16_t hz, float L);

#ifdef __cplusplus
}
#endif

#endif
