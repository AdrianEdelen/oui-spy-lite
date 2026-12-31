/**
 * piezo_voice_core.h - a voice out of the Recon's own beeper: the arithmetic (piezo_voice.cpp runs it on the
 * board). Plain C, no hardware, tested on the host (test/host/piezo_voice_test.cpp).
 *
 *   the frames   TALK's (talk_core.h), 40 ms each, put in order by their numbers. An over starts once 130 ms of
 *                it are here, so one that comes late is still in time. One that does not come at all (one in
 *                eight, measured over the air) is made from its neighbours: each frame carries its decoder's
 *                state, so the one after the hole is there too, and the hole is bridged from both sides, a
 *                vowel's pitch led from the one to the other. With nothing after it yet, the last sound is held
 *                and fades, and time stands still until there is more. What that (or a notice) put behind is
 *                caught up with in the pauses, a quiet frame left out at a time
 *   the voice up a low voice is moved up, pitch and all, by `up` percent: read faster than it comes, and from time to
 *                time back by whole periods of it, so that it takes no longer. What tells its vowels apart is at 700 to
 *                2300 Hz, and the beeper begins where that ends; a high voice has it a sixth further up and stays as it
 *                is (moved, it reads worse). Which of the two it is, its pitch says (PVC_LIFT_LOW, _HIGH), listened to
 *                a tenth of a second ahead, so that the first word is moved as well; s and t go up with the rest (left
 *                where they are, the words read worse too)
 *   the path     at 16 kHz (TALK's 8 doubled; Opus has 16), for the beeper as another Recon's microphone hears it through
 *                the air: loudest at 4.1 to 4.4 kHz, 5 to 7 dB less at 3 to 3.8, 16 at 2.6, 24 at 2.3, 29 at 2, 39 at
 *                1.6, and 14 again at 5.3 to 5.8. The battery's voltage is all the swing there is, and a voice's peaks are
 *                ten times its middle
 *                  the net  125 times a second, what of the voice the beeper is to say, and how loud (voice_net.h)
 *                  the cut  what is over the pin's ends goes, and its trace to where the beeper is deaf (voice_net.h)
 *                Filters that stand still, the best that were found, leave a speech recognizer 60 words of 100 in the room
 *                it was measured in, and no more for being finer: this is for that
 *                TALK's sender levels a voice already (talk_core.h TALK_TX_TARGET, the apps the same), and the net was
 *                taught on such: only a talker who is far off his level is helped, slowly
 *   the pin      on or off, 3.07 million bits a second: two pulses a sample of 48 kHz, 0 to 32 bits long, what
 *                each rounds off put into the next ones, which moves it up over what the piezo can do
 *   the turn     what the Recon itself has to say comes first: a notice has the beeper at once, the voice waits
 *                and goes on where it was, no word lost. The pin is taken and given back only while it is low
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "talk_core.h"
#include "voice_net.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PVC_HZ      48000            /* the pin's samples, 64 bits each */
#define PVC_IN      64               /* a block: 4 ms, 64 samples of 16 kHz */
#define PVC_OUT     (3 * PVC_IN)     /* ... 192 of 48 */
#define PVC_WORDS   (2 * PVC_OUT)    /* ... in 32-bit words, the top bit first */
#define PVC_BLOCK_US 4000
#define PVC_WAY     6                /* blocks on their way to the pin (the port's buffers) */
#define PVC_FRAME   (TALK_FRAME_N * 2)   /* a frame at 16 kHz: 640 samples, 10 blocks */
#define PVC_SLOTS   32               /* frames ahead kept: 1.28 s (a notice in the middle of an over) */
#define PVC_BACK    (48 * PVC_IN)    /* samples said kept: a notice, and some of them are said again (what was on its way, what the
                                      * net had of it), after what the voice up wants of those before */
#define PVC_TAIL    (37 * PVC_IN)    /* ... and said after an over's last one, nothing in them: the path is that much behind */
#define PVC_ROOM    (PVC_TAIL > 2 * PVC_FRAME ? PVC_TAIL : 2 * PVC_FRAME)      /* put down at a time, at the most */
#define PVC_UP      16               /* 8 to 16 kHz: a sample in between from 16 on either side */
#define PVC_BYTES   160              /* the most of a frame, either codec */

/* ------------------------------------------------------------ the path */
typedef struct {
    float up;                        /* percent a low voice is moved up (0: none is) */
    float net;                       /* 1 the net; 0 the voice as it comes, for the bench */
    float drive;                     /* dB more than that: louder, and more of it cut */
    float warm;                      /* dB added below 3.3 kHz before the cut */
} pvc_set_t;
#define PVC_SET { 25, 1, 1.5f, 2.6f }

/* the voice up */
#define PVC_LIFT_LOW   140           /* Hz: a talker with a third of his pitches under this is moved up (a man begins a sentence high
                                      * and comes down; a woman comes down there at its end), */
#define PVC_LIFT_HIGH  160           /* ... and no more with half of them over this */
#define PVC_VOICE_LOW  1
#define PVC_VOICE_HIGH 2
#define PVC_VOICE_HZ   148           /* between the two, by the middle one of an over's pitches */
#define PVC_LIFT_AHEAD (24 * PVC_IN) /* samples the pitch is listened to before they are read: 96 ms */
#define PVC_LIFT_PAST  512           /* samples before the block that are kept: it reads up to 22 ms behind, and looks back from there */
#define PVC_LIFT_TAPS  16
#define PVC_LIFT_PART  32            /* places between two samples */
#define PVC_LIFT_LO    224           /* the same at 4 kHz, for the pitch: 56 ms */
#define PVC_LIFT_HEARD 32            /* pitches kept: a second of vowels */
typedef struct {
    float wait[PVC_LIFT_AHEAD];      /* what came and is not read yet, round and round: the oldest at `turn` */
    int turn;
    float x[PVC_LIFT_PAST + PVC_IN]; /* the voice as it is read, the newest last */
    float at;                        /* where in it the next sample is read, */
    float rate;                      /* ... and how far on from there the one after that: 1 leaves it as it is */
    float fir[PVC_LIFT_PART + 1][PVC_LIFT_TAPS];
    float lo[PVC_LIFT_LO];
    float heard[PVC_LIFT_HEARD];     /* Hz */
    float pitch;                     /* the talker's: the middle one of those; 0: none yet */
    float deep;                      /* a third of them are under this */
    bool low;                        /* he is moved up */
    uint32_t n;                      /* pitches heard, of this over */
    uint32_t blocks;                 /* since the last look at the pitch */
    uint32_t backs;                  /* times it went back */
} pvc_lift_t;

#define PVC_TAPS 16
typedef struct {
    pvc_set_t set;
    pvc_lift_t lift;
    float gain;                      /* what the talker's level is off by */
    float lev;                       /* that level (RMS of what is speech), slow */
    vnet_t net;
    float drive;
    float hist[PVC_TAPS + PVC_IN];
    float fir[3][PVC_TAPS];          /* 16 to 48 kHz */
    vcut_t cut;
    float fade;                      /* the voice in or out, 0 .. 1 */
    float mid;                       /* 0 the pin is low, 1 it stands in the middle */
    int32_t e1, e2;                  /* what the last pulses rounded off */
} pvc_path_t;

void pvc_path_init(pvc_path_t *p, const pvc_set_t *set);
void pvc_path_set(pvc_path_t *p, const pvc_set_t *set);      /* while it plays */
/* An over begins: the talker's level and pitch are to be found again, and the net has heard nothing yet. voice: his,
 * PVC_VOICE_LOW or _HIGH, until he says otherwise; 0: not known, whoever spoke last speaks on. */
void pvc_path_over(pvc_path_t *p, int voice);
/* What comes next is not what comes after the last block (a notice: some of it is said again): the n samples before it.
 * pvc_path_held: samples the net and the cut have and have not said, to go back by as well. */
void pvc_path_back(pvc_path_t *p, const float *past, int n);
static inline int pvc_path_held(const pvc_path_t *p) { return (p->set.net > 0 ? VNET_LATE : 0) + PVC_IN; }
/* PVC_IN samples (full scale 1) to PVC_OUT of 48 kHz, -1 .. 1, the pin's whole swing. */
void pvc_path_wave(pvc_path_t *p, const float *in, float *wave);
/* ... and those to the pin's bits. PVC_OFF: it goes low, in 20 ms; PVC_REST: up to the middle, the same, and the
 * voice out (4 ms); PVC_ON: the voice in. Returns whether all of the block is low. */
enum { PVC_OFF, PVC_REST, PVC_ON };
bool pvc_path_bits(pvc_path_t *p, const float *wave, uint32_t *bits, int how);

/* ------------------------------------------------------------ a hole bridged (8 kHz) */
#define PVC_PAST 336                 /* samples before the hole looked at: 42 ms */
#define PVC_WORK 544                 /* ... and room to work in */
/* n samples (TALK_FRAME_N, or two of them) between past (PVC_PAST samples, the newest last) and next (the frame
 * after it, TALK_FRAME_N samples; NULL: not here yet). dip: a longer hole, not to be filled, only its edges.
 * Returns how: 0 as noise, 1 a vowel of one side held, 2 led over from the one to the other. */
int pvc_bridge(const float *past, const float *next, float *out, int n, bool dip, float *work);

/* ------------------------------------------------------------ the voice */
/* A frame as the loop hands it over. over: which one it is of, counted by the loop; voice is the loop's to say too
 * (pvc_frame leaves it 0). */
typedef struct {
    uint8_t over, codec, flags, n;
    uint16_t seq;
    talk_adpcm_t st;
    uint8_t data[PVC_BYTES];
    uint8_t voice;                   /* his, from what he said before: PVC_VOICE_LOW, _HIGH; 0: not known */
} pvc_frame_t;
/* A frame of TALK's into one of these: false when it cannot be played (another codec, too long). */
bool pvc_frame(pvc_frame_t *to, const talk_frame_t *f, uint8_t over);

/* Opus's decoder (piezo_voice.cpp's, lib/opus_dec): a frame of PVC_FRAME samples from n bytes of data. fec: the
 * frame before that one, from what it carries of it. data NULL: a stand-in for a lost one. pcm NULL: an over begins,
 * what went before it is forgotten. Samples made, or < 0. */
typedef int (*pvc_opus_t)(void *dec, const uint8_t *data, int n, int16_t *pcm, bool fec);

typedef struct {
    uint32_t frames;                 /* played as they came */
    uint32_t bridged;                /* made from both sides */
    uint32_t held;                   /* made from the one before, nothing after it here yet */
    uint32_t late;                   /* came after their turn */
    uint32_t copies;
    uint32_t skipped;                /* quiet ones left out, to catch up */
    uint32_t cut;                    /* left out with what they said: too far behind */
    uint32_t bad;                    /* could not be read, or is in the other codec than its over */
    uint32_t dry;                    /* blocks of silence, waiting for the next frame */
    uint32_t wait;                   /* blocks stood still for a notice */
    uint32_t notices;
} pvc_count_t;

typedef struct {
    pvc_path_t path;
    /* the frames */
    pvc_frame_t slot[PVC_SLOTS];
    bool here[PVC_SLOTS];
    uint8_t over;
    bool wide;                       /* ... an app's: Opus, 16 kHz */
    bool open;                       /* an over is on */
    bool playing;                    /* ... and has begun; false: it fills */
    bool dry;                        /* ... again: it had run out */
    bool ended;                      /* its last frame is `last`: nothing comes after it */
    bool held;                       /* the frame before was a stand-in, with nothing after it */
    bool quiet;                      /* the frame before was a pause */
    uint16_t play;                   /* the number that comes next */
    uint16_t newest;                 /* the highest one here; with none here, the one before play */
    uint16_t last;
    uint32_t first;                  /* when it began to fill, ms */
    float level;                     /* the talker's loudest lately: what a pause is measured by */
    /* the sound */
    float past[PVC_PAST];            /* 8 kHz: what went before */
    float half[PVC_UP];              /* 8 to 16 kHz: the samples in between, */
    float old[2 * PVC_UP];           /* ... and what they are made from */
    float pcm[PVC_BACK + PVC_IN + PVC_ROOM];         /* 16 kHz: what was said last, and after it what comes next */
    int at, end;                     /* the next sample to go, and where what there is ends */
    float one[2 * TALK_FRAME_N], next[TALK_FRAME_N], work[PVC_WORK];
    int16_t s16[PVC_FRAME];
    float wave[PVC_OUT];
    pvc_opus_t opus;
    void *dec;
    /* the turn: the blocks on their way, the newest the lowest bit */
    uint16_t high;                   /* 1: not all of it low */
    uint16_t said;                   /* 1: the voice is in it */
    bool own;                        /* a notice sounds, or did until just now: */
    uint32_t own_ms;                 /* ... then */
    uint16_t after;                  /* ... and how long after it the voice goes on (PVC_AFTER, PVC_SOON) */
    pvc_count_t n;
} pvc_t;

void pvc_init(pvc_t *v, const pvc_set_t *set, pvc_opus_t opus, void *dec);
/* A frame in. False: it is of a later over than the one that plays (which is cut short if it never ended):
 * hand it in again once pvc_idle. */
bool pvc_put(pvc_t *v, const pvc_frame_t *f, uint32_t now);
void pvc_stop(pvc_t *v);             /* the over is done, whatever came of it: what is here still plays */
void pvc_cut(pvc_t *v);              /* ... not even that */
static inline bool pvc_idle(const pvc_t *v) { return !v->open && v->at >= v->end; }

/* What the beeper is doing (rb_buzz.h's RB_BUZZ_*, in its order). */
enum { PVC_MUTED, PVC_NOTICE, PVC_FREE };
/* ms of nothing more before the voice goes on after a notice (v->after, pvc_init's the first): a mode's beeps have
 * rests between them; the shell's own say when the last note is over */
#define PVC_AFTER   90
#define PVC_SOON    12
/* The next block's bits; *pin: whether the pin is to be the voice's while it goes out (say so to the buzzer
 * before the next call). */
void pvc_run(pvc_t *v, int who, uint32_t now, bool *pin, uint32_t *bits);
/* Nothing to say, and all that is on its way to the pin is low: it can be given back for good. */
bool pvc_over(const pvc_t *v);
int pvc_behind(const pvc_t *v);      /* ms of voice here and not said yet */

#ifdef __cplusplus
}
#endif
