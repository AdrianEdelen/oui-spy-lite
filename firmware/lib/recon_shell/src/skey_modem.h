/**
 * skey_modem.h - a short code by sound, buzzer to microphone: what a board plays on its piezo and a
 * Recon hears on its PDM microphone when one hands another the fleet key (skey_proto.h). The code
 * itself is public (anyone in earshot hears it); it only ties the radio exchange to the board that
 * made the noise. Nothing secret is ever played.
 *
 * Tones. One at a time (the buzzer is a square wave from LEDC, one pitch), near the piezo's
 * resonance: the Recon's Murata PKLCS1212E4001 peaks at 4.0 kHz. Sixteen tones 62.5 Hz apart,
 * 3500 to 4437.5 Hz, in two banks of eight: bank 0 the low eight, bank 1 the high eight. A symbol
 * is 20 ms of one tone; its first 4 ms are not read (the switch, and the room's echo of the tone
 * before), its last 16 ms (512 samples at 32 kHz) are, so the tones are a DFT bin apart and
 * orthogonal. Symbols take the banks in turn, so the room's ringing of the last tone always lies
 * in the other bank. Each carries 3 bits (8-FSK, Gray coded).
 *
 * Frame (1.64 s): a preamble of 8 symbols whose banks go 0 0 1 1 0 0 1 1 (data symbols always
 * alternate, so data never looks like it: at most 4 of its 8 symbols fall in the right bank),
 * then 74 data symbols: 11 bytes of payload and a CRC-16 (CCITT), coded with the K=7 rate 1/2
 * convolutional code (171, 133 octal) and spread by a 222-bit interleaver, read back with soft
 * decisions (each bit's likelihood from the tones' energies, non-coherent 8-FSK) and Viterbi.
 * 88 payload bits in 1.64 s: 150 bit/s on the air, 75 after the code, 54 net.
 *
 * Receiver. PCM at 32 kHz, any block size. Each tone's DFT is summed per 2 ms sub-block against a
 * 512-entry table (absolute phase), so every window of 8 sub-blocks is a 512-point DFT of the 16
 * tones, one every 2 ms: about 0.5 M multiply-adds a second. The preamble is looked for at every
 * sub-block (a log likelihood ratio per symbol, summed, against SKEY_SYNC_MIN), the best of the
 * peak's neighbourhood taken, and up to SKEY_DEC frames read at once (a false start never hides a
 * real one). A frame comes out only when its CRC holds; with it its tones' level (dBFS, a full
 * scale sine 0) and their SNR in a 62.5 Hz bin, which the protocol checks against a floor (a board
 * held next to this one is loud).
 *
 * Plain C99 and float, no allocation and no static RAM (skey_rx_t is about 23 KB, the decoder's
 * working space in it: on a board, the heap, while something listens, and the caller's stack, a
 * board's loop, never holds a frame's soft bits or the Viterbi's paths): the boards and the host
 * run the same code (test/host/skey_modem_test.cpp writes frames to WAV through a model of the
 * piezo and a room, adds noise, reads the WAV back and decodes it).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SKEY_RATE        32000
#define SKEY_SUB         64                                    /* samples a sub-block: 2 ms */
#define SKEY_SLOT_SUBS   10                                    /* a symbol: 20 ms */
#define SKEY_GUARD_SUBS  2                                     /* its first 4 ms not read */
#define SKEY_WIN_SUBS    8                                     /* its last 16 ms read */
#define SKEY_WIN         (SKEY_SUB * SKEY_WIN_SUBS)            /* 512: 62.5 Hz bins */
#define SKEY_SYM_MS      20
#define SKEY_BIN0        56                                    /* the lowest tone's bin: 3500 Hz */
#define SKEY_TONES       16
#define SKEY_BANK        8                                     /* tones a bank: 3 bits a symbol */
#define SKEY_PRE         8                                     /* preamble symbols */
#define SKEY_PAYLOAD     11                                    /* bytes a frame carries */
#define SKEY_INFO_BITS   ((SKEY_PAYLOAD + 2) * 8)              /* 104 with the CRC */
#define SKEY_CODED_BITS  (2 * (SKEY_INFO_BITS + 6))            /* 220 with the tail */
#define SKEY_DATA_SYMS   ((SKEY_CODED_BITS + 2) / 3)           /* 74 (222 bits, 2 of them pad) */
#define SKEY_SYMS        (SKEY_PRE + SKEY_DATA_SYMS)           /* 82 */
#define SKEY_FRAME_MS    (SKEY_SYMS * SKEY_SYM_MS)             /* 1640 */

#define SKEY_RING        96      /* window energies kept, a sub-block each (the preamble spans 80) */
#define SKEY_DEC         3       /* frames read at once */
#define SKEY_SYNC_MIN    10.0f   /* the preamble's score to start reading (noise alone: about -4) */

/* Tone t (0..15) in Hz: (SKEY_BIN0 + t) * 62.5. */
float skey_tone_hz(int tone);

/* The SKEY_SYMS tones (0..15) of the frame carrying payload, each SKEY_SYM_MS long. */
void skey_encode(const uint8_t payload[SKEY_PAYLOAD], uint8_t tones[SKEY_SYMS]);

/* CRC-16/CCITT-FALSE (0x1021, from 0xFFFF): the frame's check, exposed for the tests. */
uint16_t skey_crc16(const uint8_t *p, int n);

/* The coding alone (for the tests): payload into the 222 interleaved bits, and LLRs (positive: a 0)
 * of those 222 back into a payload (false: its CRC does not hold); *fixed: coded bits put right.
 * skey_fec_decode keeps its working space (skey_work_t) on the stack: the receiver uses its own. */
void skey_fec_encode(const uint8_t payload[SKEY_PAYLOAD], uint8_t bits[SKEY_DATA_SYMS * 3]);
bool skey_fec_decode(const float llr[SKEY_DATA_SYMS * 3], uint8_t payload[SKEY_PAYLOAD], int *fixed);

typedef struct {
    uint8_t payload[SKEY_PAYLOAD];
    float level_db;              /* the tones' amplitude, dBFS (a full-scale sine is 0) */
    float snr_db;                /* tone over the noise in its 62.5 Hz bin, the frame's median */
    float sync;                  /* the preamble's score */
    int fixed;                   /* coded bits the code put right (of 220) */
    uint32_t end;                /* samples in since skey_rx_init, at the frame's last symbol's end */
} skey_frame_t;

typedef struct {
    bool used;
    uint32_t m0;                 /* the preamble's first sub-block */
    float sync;
    int got;                     /* data symbols in */
    float e[SKEY_DATA_SYMS][SKEY_BANK];
} skey_dec_t;

/* The decoder's working space: a frame's noise, signal and soft bits, the code's bits and the
 * Viterbi's path metrics and decisions (about 4.4 KB). */
typedef struct {
    float nz[SKEY_DATA_SYMS], sig[SKEY_DATA_SYMS], tmp[SKEY_DATA_SYMS];
    float llr[SKEY_DATA_SYMS * 3];
    float cl[SKEY_CODED_BITS];
    float pm[64], np[64];
    uint64_t dec[SKEY_INFO_BITS + 6];
    uint8_t info[SKEY_INFO_BITS + 6];
    uint8_t again[SKEY_DATA_SYMS * 3];
} skey_work_t;

typedef struct {
    uint32_t n;                  /* samples in */
    uint32_t sub;                /* sub-blocks complete */
    int fill;                    /* samples into this sub-block */
    float acc[SKEY_TONES][2];
    float s[SKEY_WIN_SUBS][SKEY_TONES][2];   /* the last 8 sub-blocks' sums (by sub % 8) */
    float e[SKEY_RING][SKEY_TONES];          /* window energies, by their first sub-block % SKEY_RING */
    /* the preamble's peak being followed: from its first score over SKEY_SYNC_MIN */
    bool peak;
    uint32_t peakM0;             /* the first hypothesis over */
    int peakN;
    float peakScore[8];
    uint32_t quietUntil;         /* no new start before this hypothesis (the one just taken) */
    skey_dec_t dec[SKEY_DEC];
    uint32_t syncs, frames, bad; /* starts, frames out, starts whose CRC failed */
    float syncMin;               /* SKEY_SYNC_MIN unless the caller changes it */
    float tw[SKEY_WIN][2];       /* the DFT's table, e^{-i 2 pi m / 512} */
    skey_work_t w;               /* the decoder's (a frame read whole) */
} skey_rx_t;

void skey_rx_init(skey_rx_t *rx);

/* n samples at SKEY_RATE in: frames read whole (CRC good) into out, max at most; how many. Any n,
 * any block size; samples are counted from skey_rx_init (frame.end). */
int skey_rx_feed(skey_rx_t *rx, const int16_t *pcm, int n, skey_frame_t *out, int max);

/* A frame being read (a preamble found, its data still coming): the caller keeps listening. */
bool skey_rx_busy(const skey_rx_t *rx);

#ifdef __cplusplus
}
#endif
