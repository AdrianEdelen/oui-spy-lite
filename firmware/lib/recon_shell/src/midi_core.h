#pragma once
/**
 * midi_core.h - MIDI on the Recon's Grove port: M5Stack's Unit Synth (U178: a SAM2695 General MIDI
 * synthesizer with its own amplifier and speaker) and Unit MIDI (U187: the same chip with a MIDI IN, a
 * MIDI OUT and an audio jack). The C5 talks to them through its RMT (sky-spy-c5/src/grove_uart.cpp, at
 * MIDI_BAUD) and keeps what is set (sky-spy-c5/src/grove.cpp); the Recon's SENSORS screen and the app
 * have the names. In plain C so the host tests drive it (test/host/midi_core_test.cpp).
 *
 * What is here: the bytes heard as whole messages (midi_byte: running status, real-time bytes in the
 * middle of another message, system exclusive), the messages sent (midi_note, midi_cc, midi_prog,
 * midi_volume), one in words (midi_words), and the names of notes, General MIDI's instruments and their
 * families, its drums, and the SAM2695's reverbs. The chip never answers, so everything sent is sent blind.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MIDI_BAUD      31250u
#define MIDI_MSG_MAX   32       /* a message kept whole; a system exclusive one longer than this is let go */
#define MIDI_DRUMS     9        /* channel 10, counted from 0: the drums */
#define MIDI_PROGS     128
#define MIDI_REVERBS   8        /* the SAM2695's reverb programs; the Recon says 0 for none, 1-8 for these */

/* ------------------------------------------------------------------ hearing */
typedef struct {
    uint8_t status;              /* the status byte the next data bytes belong to; 0 none (a channel message's
                                    stays after it: running status) */
    uint8_t need;                /* data bytes that message takes */
    uint8_t n;                   /* ... and how many came */
    uint8_t d[2];
    bool syx;                    /* in a system exclusive message */
    bool syxLong;                /* ... one too long to keep */
    uint8_t syxN;
    uint8_t syxB[MIDI_MSG_MAX];
    uint32_t msgs, chan, stray;  /* messages whole; channel messages among them; data bytes with no status */
} midi_rx_t;

static inline void midi_init(midi_rx_t *r) { memset(r, 0, sizeof *r); }

/* The data bytes a status byte's message takes; -1 for one that takes none of a fixed number (F0 begins a
 * system exclusive message, F7 ends one, F4 and F5 mean nothing). */
static inline int midi_data(uint8_t status)
{
    switch (status >> 4) {
    case 0x8: case 0x9: case 0xA: case 0xB: case 0xE: return 2;
    case 0xC: case 0xD: return 1;
    default: break;
    }
    switch (status) {
    case 0xF1: case 0xF3: return 1;
    case 0xF2: return 2;
    case 0xF6: return 0;
    default: return status >= 0xF8 ? 0 : -1;
    }
}

/* One byte heard. Returns the length of a message it made whole, in out with its status byte first (running
 * status written out: it can be sent on as it is, between two others), else 0. A real-time byte (F8-FF) is a
 * message of its own wherever it comes, and the message it came in the middle of goes on. */
static inline int midi_byte(midi_rx_t *r, uint8_t c, uint8_t out[MIDI_MSG_MAX])
{
    if (c >= 0xF8) {
        out[0] = c;
        r->msgs++;
        return 1;
    }
    if (r->syx) {
        if (c < 0x80 || c == 0xF7) {
            if (r->syxN < MIDI_MSG_MAX) r->syxB[r->syxN++] = c;
            else r->syxLong = true;
            if (c != 0xF7) return 0;
            r->syx = false;
            if (r->syxLong) return 0;
            memcpy(out, r->syxB, r->syxN);
            r->msgs++;
            return r->syxN;
        }
        r->syx = false;          /* cut short by another status byte: that one counts */
    }
    if (c >= 0x80) {
        int need = midi_data(c);
        r->n = 0;
        r->status = need > 0 ? c : 0;
        r->need = (uint8_t)(need > 0 ? need : 0);
        if (c == 0xF0) {
            r->syx = true;
            r->syxLong = false;
            r->syxN = 0;
            r->syxB[r->syxN++] = c;
            return 0;
        }
        if (need == 0) {         /* F6: whole as it is */
            out[0] = c;
            r->msgs++;
            return 1;
        }
        return 0;
    }
    if (!r->status) {
        r->stray++;
        return 0;
    }
    r->d[r->n++] = c;
    if (r->n < r->need) return 0;
    int len = 1 + r->need;
    out[0] = r->status;
    memcpy(out + 1, r->d, r->need);
    r->n = 0;
    r->msgs++;
    if (r->status < 0xF0) r->chan++;
    else r->status = 0;          /* a system message has no running status */
    return len;
}

/* A message that strikes or lets go a key: 1 struck, 0 let go (a note on with velocity 0 is one), -1 neither. */
static inline int midi_key(const uint8_t *m, int n)
{
    if (n != 3) return -1;
    if ((m[0] & 0xF0) == 0x90) return m[2] ? 1 : 0;
    return (m[0] & 0xF0) == 0x80 ? 0 : -1;
}

/* Whether a message heard is passed on to the unit's own synthesizer and its MIDI OUT (THRU). All but the
 * two that would do harm there: active sensing (FE: what hears it once goes silent when it stops coming, and
 * a cable pulled out stops it), and a reset (FF: the sound set from the Recon gone). */
static inline bool midi_thru(const uint8_t *m, int n) { return n > 0 && m[0] != 0xFE && m[0] != 0xFF; }

/* ------------------------------------------------------------------ the tempo of a MIDI clock */
/* F8 comes 24 times a beat. The time over MIDI_BEATS beats says the tempo; a gap of half a second and more
 * starts it again. */
#define MIDI_CLOCKS 24
typedef struct {
    uint32_t from;               /* the first clock of this count */
    uint32_t last;
    uint8_t n;                   /* clocks since it */
    uint16_t bpm;                /* 0: none yet */
} midi_tempo_t;

static inline void midi_clock(midi_tempo_t *t, uint32_t now)
{
    if (!t->last || now - t->last > 500u) {
        t->n = 0;
        t->bpm = 0;
        t->from = now;
    } else if (++t->n >= MIDI_CLOCKS) {
        uint32_t ms = now - t->from;
        if (ms) t->bpm = (uint16_t)((60000u + ms / 2) / ms);
        t->n = 0;
        t->from = now;
    }
    t->last = now ? now : 1;
}

/* The tempo now: 0 once the clock has stopped. */
static inline int midi_bpm(const midi_tempo_t *t, uint32_t now) { return t->last && now - t->last <= 500u ? t->bpm : 0; }

/* ------------------------------------------------------------------ sending */
/* Each writes one message at b and returns its length. */
static inline uint8_t midi_7(int v) { return (uint8_t)(v < 0 ? 0 : v > 127 ? 127 : v); }

static inline int midi_note(uint8_t *b, int ch, int note, int vel)   /* vel 0: let go */
{
    b[0] = (uint8_t)((vel > 0 ? 0x90 : 0x80) | (ch & 15));
    b[1] = midi_7(note);
    b[2] = midi_7(vel);
    return 3;
}

static inline int midi_cc(uint8_t *b, int ch, int ctl, int v)
{
    b[0] = (uint8_t)(0xB0 | (ch & 15));
    b[1] = midi_7(ctl);
    b[2] = midi_7(v);
    return 3;
}

static inline int midi_prog(uint8_t *b, int ch, int prog)            /* prog 0-127 */
{
    b[0] = (uint8_t)(0xC0 | (ch & 15));
    b[1] = midi_7(prog);
    return 2;
}

static inline int midi_volume(uint8_t *b, int v)                     /* the whole synthesizer's, 0-127 */
{
    static const uint8_t k[8] = { 0xF0, 0x7F, 0x7F, 0x04, 0x01, 0x00, 0x00, 0xF7 };
    memcpy(b, k, sizeof k);
    b[6] = midi_7(v);
    return (int)sizeof k;
}

#define MIDI_CC_SOUND_OFF   120  /* every sound on the channel stopped */
#define MIDI_CC_NOTES_OFF   123  /* every note on it let go */
#define MIDI_CC_REVERB_PROG 80   /* the SAM2695's own: its reverb, 0-7 */
#define MIDI_CC_REVERB_SEND 91   /* how much of the channel goes through it */

/* ------------------------------------------------------------------ words and names */
/* "C4" for 60 (middle C), "C-1" for 0, "G9" for 127. buf of 6. */
static inline const char *midi_note_name(int note, char *buf)
{
    static const char *const k[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    note = midi_7(note);
    snprintf(buf, 6, "%s%d", k[note % 12], note / 12 - 1);
    return buf;
}

/* A black key. */
static inline bool midi_black(int note) { return (0x54Au >> (((note % 12) + 12) % 12)) & 1u; }

/* A message in words: "C4 ON 100", "SUSTAIN ON", "BEND +1200". Its length; 0 for one that needs no words
 * (the clock, active sensing). */
static inline int midi_words(const uint8_t *m, int n, char *o, size_t cap)
{
    char nm[6];
    int k = 0;
    if (n <= 0 || !cap) return 0;
    o[0] = 0;
    const uint8_t s = m[0];
    switch (s >> 4) {
    case 0x8: k = snprintf(o, cap, "%s OFF", midi_note_name(m[1], nm)); break;
    case 0x9:
        k = m[2] ? snprintf(o, cap, "%s ON %u", midi_note_name(m[1], nm), m[2])
                 : snprintf(o, cap, "%s OFF", midi_note_name(m[1], nm));
        break;
    case 0xA: k = snprintf(o, cap, "%s PRESS %u", midi_note_name(m[1], nm), m[2]); break;
    case 0xB:
        switch (m[1]) {
        case 1: k = snprintf(o, cap, "WHEEL %u", m[2]); break;
        case 7: k = snprintf(o, cap, "VOLUME %u", m[2]); break;
        case 10: k = snprintf(o, cap, "PAN %u", m[2]); break;
        case 11: k = snprintf(o, cap, "EXPRESSION %u", m[2]); break;
        case 64: k = snprintf(o, cap, "SUSTAIN %s", m[2] >= 64 ? "ON" : "OFF"); break;
        case MIDI_CC_SOUND_OFF: case MIDI_CC_NOTES_OFF: k = snprintf(o, cap, "ALL OFF"); break;
        default: k = snprintf(o, cap, "CONTROL %u: %u", m[1], m[2]); break;
        }
        break;
    case 0xC: k = snprintf(o, cap, "PROGRAM %u", m[1] + 1u); break;
    case 0xD: k = snprintf(o, cap, "PRESSURE %u", m[1]); break;
    case 0xE: k = snprintf(o, cap, "BEND %+d", (int)(m[1] | m[2] << 7) - 8192); break;
    default:
        if (s == 0xF0) k = snprintf(o, cap, "SYSEX %d BYTES", n);
        else if (s == 0xFA) k = snprintf(o, cap, "START");
        else if (s == 0xFB) k = snprintf(o, cap, "CONTINUE");
        else if (s == 0xFC) k = snprintf(o, cap, "STOP");
        break;
    }
    return k > 0 && k < (int)cap ? k : 0;
}

/* General MIDI's instruments, 1-128 as a person counts them. "" for another number. */
static inline const char *midi_prog_name(int prog)
{
    static const char *const k[MIDI_PROGS] = {
        "GRAND PIANO", "BRIGHT PIANO", "ELECTRIC GRAND", "HONKY-TONK", "E-PIANO 1", "E-PIANO 2", "HARPSICHORD", "CLAVINET",
        "CELESTA", "GLOCKENSPIEL", "MUSIC BOX", "VIBRAPHONE", "MARIMBA", "XYLOPHONE", "TUBULAR BELLS", "DULCIMER",
        "DRAWBAR ORGAN", "PERC ORGAN", "ROCK ORGAN", "CHURCH ORGAN", "REED ORGAN", "ACCORDION", "HARMONICA", "BANDONEON",
        "NYLON GUITAR", "STEEL GUITAR", "JAZZ GUITAR", "CLEAN GUITAR", "MUTED GUITAR", "OVERDRIVE", "DISTORTION", "HARMONICS",
        "ACOUSTIC BASS", "FINGER BASS", "PICK BASS", "FRETLESS BASS", "SLAP BASS 1", "SLAP BASS 2", "SYNTH BASS 1", "SYNTH BASS 2",
        "VIOLIN", "VIOLA", "CELLO", "CONTRABASS", "TREMOLO", "PIZZICATO", "HARP", "TIMPANI",
        "STRINGS 1", "STRINGS 2", "SYN STRINGS 1", "SYN STRINGS 2", "CHOIR AAHS", "VOICE OOHS", "SYNTH VOICE", "ORCHESTRA HIT",
        "TRUMPET", "TROMBONE", "TUBA", "MUTED TRUMPET", "FRENCH HORN", "BRASS", "SYNTH BRASS 1", "SYNTH BRASS 2",
        "SOPRANO SAX", "ALTO SAX", "TENOR SAX", "BARITONE SAX", "OBOE", "ENGLISH HORN", "BASSOON", "CLARINET",
        "PICCOLO", "FLUTE", "RECORDER", "PAN FLUTE", "BLOWN BOTTLE", "SHAKUHACHI", "WHISTLE", "OCARINA",
        "SQUARE LEAD", "SAW LEAD", "CALLIOPE", "CHIFF LEAD", "CHARANG", "VOICE LEAD", "FIFTHS LEAD", "BASS + LEAD",
        "NEW AGE PAD", "WARM PAD", "POLYSYNTH", "CHOIR PAD", "BOWED PAD", "METAL PAD", "HALO PAD", "SWEEP PAD",
        "RAIN", "SOUNDTRACK", "CRYSTAL", "ATMOSPHERE", "BRIGHTNESS", "GOBLINS", "ECHOES", "SCI-FI",
        "SITAR", "BANJO", "SHAMISEN", "KOTO", "KALIMBA", "BAGPIPE", "FIDDLE", "SHANAI",
        "TINKLE BELL", "AGOGO", "STEEL DRUMS", "WOODBLOCK", "TAIKO", "MELODIC TOM", "SYNTH DRUM", "REVERSE CYMBAL",
        "FRET NOISE", "BREATH", "SEASHORE", "BIRD", "TELEPHONE", "HELICOPTER", "APPLAUSE", "GUNSHOT",
    };
    return prog >= 1 && prog <= MIDI_PROGS ? k[prog - 1] : "";
}

/* Its families of eight, in the same order: 0 the instruments 1-8, 1 9-16, ... 15 121-128. */
#define MIDI_FAMS      16
#define MIDI_FAM_PROGS 8
static inline const char *midi_fam_name(int fam)
{
    static const char *const k[MIDI_FAMS] = {
        "PIANO", "CHROMATIC PERCUSSION", "ORGAN", "GUITAR", "BASS", "STRINGS", "ENSEMBLE", "BRASS",
        "REED", "PIPE", "SYNTH LEAD", "SYNTH PAD", "SYNTH EFFECTS", "ETHNIC", "PERCUSSIVE", "SOUND EFFECTS",
    };
    return fam >= 0 && fam < MIDI_FAMS ? k[fam] : "";
}

/* The SAM2695's reverbs as the Recon counts them: 0 none, 1-8. "" for another number. */
static inline const char *midi_reverb_name(int r)
{
    static const char *const k[1 + MIDI_REVERBS] = { "OFF", "ROOM 1", "ROOM 2", "ROOM 3", "HALL 1", "HALL 2", "PLATE", "DELAY", "PAN DELAY" };
    return r >= 0 && r <= MIDI_REVERBS ? k[r] : "";
}

/* The drum pads the Recon and the app show, in their order: General MIDI's notes on channel 10. */
#define MIDI_PADS 8
typedef struct {
    uint8_t note;
    const char *name;
} midi_pad_t;
static inline const midi_pad_t *midi_pad(int i)
{
    static const midi_pad_t k[MIDI_PADS] = {
        { 36, "KICK" }, { 38, "SNARE" }, { 42, "HI-HAT" }, { 46, "OPEN HAT" },
        { 39, "CLAP" }, { 45, "TOM" },   { 49, "CRASH" },  { 56, "COWBELL" },
    };
    return i >= 0 && i < MIDI_PADS ? &k[i] : 0;
}
