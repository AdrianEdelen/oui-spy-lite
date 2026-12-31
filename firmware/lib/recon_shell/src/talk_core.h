/**
 * talk_core.h - TALK's arithmetic (talk.cpp runs it on the Recon and the OUI SPY): plain C, no
 * hardware, tested on the host (test/host/talk_test.cpp). What is heard plays on the Recon's own
 * beeper (piezo_voice_core.h), or on the phone or the Mac (the app's own jitter buffer and player).
 *
 *   the voice      in frames of 40 ms, one sent every 40 ms: Opus, 16 kHz (640 samples; a Recon's own
 *                  microphone by talk_opus.h, an app's by the app), or IMA ADPCM, 8 kHz (320)
 *   IMA ADPCM      4 bits a sample (32 kbps); each frame carries the decoder's state, so a lost
 *                  frame costs only itself
 *   the frame      MESH_T_VOICE's body after the node id (talk_frame_build / _parse): 168 bytes
 *                  for a whole ADPCM frame, 210 sealed with the mesh's header (its 250-byte size);
 *                  165 at most for an Opus one, about 115 as a rule
 *   the decimator  the microphone's 32 kHz to 8 kHz: a 96-tap low-pass (Kaiser), every 4th output;
 *                  to 16 kHz: a half-band of 63, every 2nd
 *   the TX chain   decimated, 300 Hz high-pass, the Recon's microphone voiced (its boom about 450 Hz
 *                  down 3 dB, the consonants' 2 to 3.4 kHz lifted by a shelf up to 6 dB: in the
 *                  case it sounds muffled),
 *                  levelled (AGC with a gate, so a quiet room stays quiet), held under full scale;
 *                  for Opus the same at 16 kHz, its gate by the room it is in
 *   the floor      one side talks at a time: a press while another talks is refused (BUSY); two
 *                  pressing at once, the one who started later gives way (the lower node id on a tie)
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------ the voice */
#define TALK_RATE       8000
#define TALK_FRAME_MS   40
#define TALK_FRAME_N    (TALK_RATE * TALK_FRAME_MS / 1000)   /* 320 samples */
#define TALK_WIDE_RATE  16000                                /* ... and as Opus has it */
#define TALK_WIDE_N     (TALK_WIDE_RATE * TALK_FRAME_MS / 1000)   /* 640 samples */
#define TALK_RX_TIMEOUT_MS 500                               /* nothing for this long: the over is over */
#define TALK_MIC_RATE   32000                                /* what the microphone gives (mic.h) */

/* ------------------------------------------------------------ IMA ADPCM */
/* The decoder's state: the last sample and the step index (0..88). */
typedef struct {
    int16_t pred;
    uint8_t index;
} talk_adpcm_t;

void talk_adpcm_init(talk_adpcm_t *s);
/* n samples (even) to n / 2 bytes, the first sample of each pair in the low nibble (the WAV
 * convention); s moves on as the decoder's will. */
void talk_adpcm_encode(talk_adpcm_t *s, const int16_t *pcm, int n, uint8_t *out);
/* n samples (even) from n / 2 bytes. */
void talk_adpcm_decode(talk_adpcm_t *s, const uint8_t *in, int n, int16_t *pcm);

/* ------------------------------------------------------------ the frame */
/* MESH_T_VOICE's body after the node id:
 *   0  vc      version (high 4 bits, TALK_WIRE_VER) and codec (low 4 bits)
 *   1  sess    the over (one press of the button), from a counter that starts at random
 *   2  seq     u16 le, the frame's number in the over (0 first)
 *   4  flags   TALK_F_END: the over's last frame
 *   5  codec data; for TALK_CODEC_ADPCM: i16 le pred, u8 index (the state before the first
 *      sample), then the samples, two a byte (320 a full frame, fewer in an over's last one,
 *      none in an END that carries no audio)
 * A codec this does not know is not played (TALK_CODEC_TEST: the airtime test's frames). */
#define TALK_WIRE_VER    1
#define TALK_CODEC_ADPCM 1          /* IMA ADPCM, 4 bits, 8 kHz */
#define TALK_CODEC_OPUS  2          /* Opus, 16 kHz, one packet a frame (none in an END alone): the apps'
                                     * microphones and a Recon's own (talk_opus.h); a board carries it as
                                     * it is, and a Recon plays it (piezo_voice.h) */
#define TALK_CODEC_TEST  15         /* `talk air`: filler, never played */
#define TALK_F_END       0x01
#define TALK_HDR_LEN     5
#define TALK_ADPCM_HDR   3
#define TALK_BODY_MAX    (TALK_HDR_LEN + TALK_ADPCM_HDR + TALK_FRAME_N / 2)   /* 168 */
#define TALK_OPUS_MAX    160        /* a packet's most, the apps' too: a group's, sealed twice, is under 250 */

typedef struct {
    uint8_t codec, sess, flags;
    uint16_t seq;
    talk_adpcm_t st;                 /* ADPCM: the state before the first sample */
    const uint8_t *data;             /* the codec's bytes (samples), ndata of them */
    int ndata;
} talk_frame_t;

/* The body into out (cap bytes); its length, 0 when it does not fit or is not one. */
int talk_frame_build(const talk_frame_t *f, uint8_t *out, int cap);
/* A received body; false when it is not a voice frame of this version (short, a codec's
 * lengths wrong). f->data points into in. */
bool talk_frame_parse(const uint8_t *in, int n, talk_frame_t *f);
/* The samples an ADPCM frame carries (0: another codec's). */
int talk_frame_samples(const talk_frame_t *f);

/* ------------------------------------------------------------ a conversation's voice (version 2) */
/* An over in a direct message or a group goes as version 2, sealed under the conversation's own key
 * (chat_core.h, chat_voice_seal). A board from before it reads none (talk_frame_parse: another
 * version), and a voice frame never goes past one hop, so no other part of the mesh sees them.
 * The plain body (what a board hands its app, once opened):
 *   0..4  as version 1's: vc (version 2, the codec), sess, seq, flags
 *   5     ck: TALK_CK_DM or TALK_CK_GRP
 *   6..8  to: the node a direct message is for, or the group's id
 *   9..   the codec's bytes, as version 1's from its byte 5
 * On the air: the same 9 bytes, a group's key epoch (u16 le), 4 random bytes, the codec's bytes
 * sealed, a 12-byte tag (chat_core.h). */
#define TALK_WIRE_VER2   2
#define TALK_CK_DM       1
#define TALK_CK_GRP      2
#define TALK_V2_HDR      9
#define TALK_BODY2_MAX   (TALK_V2_HDR + TALK_ADPCM_HDR + TALK_FRAME_N / 2)   /* 172 */
/* A version 1 body (talk_frame_build's) as the plain version 2 body of conversation (ck, to), into
 * out (cap bytes): its length, 0 when it is not one or does not fit. */
int talk_frame_to_conv(const uint8_t *v1, int n, uint8_t ck, const uint8_t to[3], uint8_t *out, int cap);
/* A plain version 2 body read: f as talk_frame_parse makes it (f->data points into in), its
 * conversation; false when it is not one. */
bool talk_frame2_parse(const uint8_t *in, int n, talk_frame_t *f, uint8_t *ck, uint8_t to[3]);

/* ------------------------------------------------------------ filters */
typedef struct {
    float b0, b1, b2, a1, a2, z1, z2;
} talk_bq_t;

/* Second-order sections (the RBJ cookbook's), transposed direct form II. */
void talk_bq_hpf(talk_bq_t *f, float fs, float fc, float q);
void talk_bq_lpf(talk_bq_t *f, float fs, float fc, float q);
void talk_bq_peak(talk_bq_t *f, float fs, float fc, float q, float gain_db);
/* A high shelf: gain_db above fc, s its slope (1 the steepest without a bump). */
void talk_bq_hshelf(talk_bq_t *f, float fs, float fc, float s, float gain_db);
static inline float talk_bq_run(talk_bq_t *f, float x)
{
    float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y;
    return y;
}
/* Its gain at hz (for the tests and the console). */
float talk_bq_gain_db(const talk_bq_t *f, float fs, float hz);

/* 32 kHz to 8 kHz. */
#define TALK_DEC_TAPS 96
typedef struct {
    float h[TALK_DEC_TAPS];
    float x[2 * TALK_DEC_TAPS];      /* the newest TALK_DEC_TAPS inputs, twice, so a window is one run */
    int pos, phase;
} talk_dec_t;
void talk_dec_init(talk_dec_t *d);
/* n inputs (full scale 32768) in; the outputs (full scale 1.0) into out, about n / 4 of them. */
int talk_dec_run(talk_dec_t *d, const int16_t *in, int n, float *out);

/* A rate halved: 63 taps, every other one of them nothing. 32 to 16 kHz: flat to 7 kHz, and what is over 9 gone;
 * 16 to 8 kHz: to 3.5 and from 4.5 (an over packed as Opus that has to go on as ADPCM, talk.cpp). */
#define TALK_HALF_SIDE 16            /* the taps that are something, on either side of the middle one */
typedef struct {
    float mid, h[TALK_HALF_SIDE];
    float x[4 * 2 * TALK_HALF_SIDE]; /* the newest 64 inputs, twice, so a window is one run */
    int pos;
    bool odd;
} talk_half_t;
void talk_half_init(talk_half_t *d);
/* n inputs (full scale 32768) in; n / 2 outputs (full scale 1.0). */
int talk_half_run(talk_half_t *d, const int16_t *in, int n, float *out);

/* ------------------------------------------------------------ the TX chain */
/* Decimated, high-passed, levelled: speech from a hand's length to a mouth's comes out near
 * TALK_TX_TARGET; under the gate (a room, the gaps between words) the gain falls back to unity. */
#define TALK_TX_TARGET   0.16f       /* RMS, about -16 dBFS */
#define TALK_TX_GMAX     40.0f       /* +32 dB: a voice at arm's length (about -48 dBFS here) */
#define TALK_TX_GATE     0.0016f     /* about -56 dBFS after the high-pass */
typedef struct {
    talk_dec_t dec;
    talk_bq_t hpf;
    talk_bq_t boom, pres;            /* the microphone voiced: -3 dB about 450 Hz, a shelf up 6 dB from 2.2 kHz */
    float e2;                        /* the level's envelope (power), slow: what the gain follows */
    float fenv;                      /* a fast peak envelope: what the gate opens on */
    float gain;                      /* the level's gain, eased; held while the gate is shut */
    float xg;                        /* the gate's own gain: 1 open, 0.1 shut, eased */
    bool open;                       /* the gate open now */
    float level, peak;               /* the last run's input RMS and peak after the high-pass (0..1) */
} talk_tx_t;
void talk_tx_init(talk_tx_t *t);
/* Microphone samples (32 kHz) in, the voice (8 kHz) out as int16; how many (n / 4 for a multiple
 * of 4). */
int talk_tx_run(talk_tx_t *t, const int16_t *mic, int n, int16_t *out);

/* The same at 16 kHz, for Opus: the same voicing, target and gains, the band to 7 kHz, and a gate that goes by the
 * room. (The other one's opens at a level of its own: a room over that, one with a fan in it, holds it open, and the
 * gain that a voice at arm's length needs is then the room's in every pause.) The room is the quietest the last two
 * seconds have been, over all of the band and over 1.8 kHz alone, where an s stands out that is little of the whole;
 * a voice is what stands over it in either. Under it the gain stays what it was and up to 20 dB come off: the gate is
 * open in 6 ms, the voice 8 ms behind what it goes by, so a word's first sound is whole; held 60 ms, shut in 40 more.
 * Nothing is taken out of the voice itself. */
#define TALK_WIDE_BLK    32          /* 2 ms: the levels go by these */
#define TALK_WIDE_LATE   128         /* 8 ms */
#define TALK_WIDE_PART   250         /* blocks, half a second: the room is the quietest of the last four and this one */
typedef struct {
    float env;                       /* the band's level (power) */
    float now, low[4];               /* its quietest in this half second, and in the four before */
    float quiet;                     /* the room's: the least of them */
} talk_room_t;
typedef struct {
    talk_half_t dec;
    talk_bq_t hpf, boom, pres, high;
    talk_room_t room[3];             /* the whole band, over 1.8 kHz, and the whole one's level over 50 ms */
    int blocks, part;
    float y[TALK_WIDE_BLK];          /* the block being filled, its power so far, and what of it is over 1.8 kHz */
    int ny;
    float p, ph;
    float late[TALK_WIDE_LATE];      /* the voice on its way through */
    int at;
    float e2, gain, xg;              /* as the other's */
    float g;                         /* the two together, at the last sample: from here to the next block's in a line */
    int held;                        /* blocks the gate stays open yet */
    bool open;
    float level, peak;
} talk_wide_t;
void talk_wide_init(talk_wide_t *t);
/* Microphone samples (32 kHz) in, the voice (16 kHz) out as int16, 32 at a time; how many (n / 2 for a multiple of
 * 64, and never more than n / 2 + 32). */
int talk_wide_run(talk_wide_t *t, const int16_t *mic, int n, int16_t *out);

/* ------------------------------------------------------------ the floor */
/* IDLE free; TX this one talks; RX another does; BUSY another does and this one's button is held
 * (refused). A press refused stays refused until it is let go, even once the floor is free. */
enum { TALK_IDLE, TALK_TX, TALK_RX, TALK_BUSY };
enum { TALK_RX_PLAY, TALK_RX_IGNORE, TALK_RX_YIELD };
typedef struct {
    uint8_t self[3];
    uint8_t state;
    bool ptt;                        /* the button (or the screen's) held */
    bool refused;                    /* this press was refused: nothing goes out until it is let go */
    uint8_t tx_sess;
    uint16_t tx_seq;                 /* frames of this over sent so far (talk.cpp keeps it) */
    uint8_t rx_id[3];                /* who has the floor while RX / BUSY */
    uint8_t rx_sess;
    uint16_t rx_seq;
    uint32_t rx_last_ms;
    bool rx_ended;                   /* its END came */
    bool done;                       /* done_id / done_sess: the over that ended last, whose */
    uint8_t done_id[3];              /* stragglers (an END's copy) are not a new over */
    uint8_t done_sess;
} talk_floor_t;
void talk_floor_init(talk_floor_t *f, const uint8_t self[3], uint8_t sess0);
/* The button down or up. Down: TX (a new over in tx_sess) unless another has the floor (BUSY).
 * True when a new over starts. */
bool talk_floor_ptt(talk_floor_t *f, bool down, uint32_t now);
/* A frame heard from id: TALK_RX_PLAY (the floor's: play it), IGNORE (not the floor's, or ours is
 * on and goes on), YIELD (they started first: stop sending, they have the floor now). */
int talk_floor_rx(talk_floor_t *f, const uint8_t id[3], uint8_t sess, uint16_t seq, bool end, uint32_t now);
/* The floor's talker done (its END came) or silent for TALK_RX_TIMEOUT_MS: free again. */
void talk_floor_tick(talk_floor_t *f, uint32_t now);

/* ------------------------------------------------------------ the over's numbers */
/* The frames of the over coming in, by number: on the mesh's channel a Recon hears each one twice
 * (its own radio and its C5's), and one comes late when the C5's copy follows the next frame. The
 * number after the newest heard, and which of the 32 before it came. */
enum { TALK_SEEN_NEW, TALK_SEEN_LATE, TALK_SEEN_COPY };
typedef struct {
    uint16_t next;
    uint32_t bits;                   /* bit k: next - 1 - k heard */
} talk_seen_t;
/* The over's first frame: its number (talk_seen_add it next, as any other). */
void talk_seen_start(talk_seen_t *w, uint16_t seq);
/* A frame of the over: NEW, the newest now (*gap: the numbers it skipped, lost unless they come
 * late); LATE, one skipped before and here now; COPY, heard already or 32 or more behind (dropped). */
int talk_seen_add(talk_seen_t *w, uint16_t seq, int *gap);

/* ------------------------------------------------------------ airtime */
/* The ESP-NOW frame's time on the air at the LR rate (250 kbps): the 802.11 action frame's 43
 * bytes around the payload, and a preamble of pre_us. For the console's table; the Recon
 * measures the real one (talk.cpp). */
static inline uint32_t talk_air_us(int payload, uint32_t pre_us) { return (uint32_t)(payload + 43) * 32u + pre_us; }

#ifdef __cplusplus
}
#endif
