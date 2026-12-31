/*
 * grove_radar.h - a mesh radar kit (the Seeed MR60BHA2 kit, sensor-node) on a Recon's Grove port: what it says
 * there and how. Header only: the kit packs it (sensor-node/src/main.cpp), the Recon's C5 reads it
 * (sky-spy-c5/src/grove.cpp), the host tests check both ends (test/host/sense_test.cpp).
 *
 * The kit's Grove connector carries its D0 and D10 (yellow, white) and its 5 V rail on the red wire, which
 * must never meet the Recon's 3.3 V: a three-wire cable, the red wire out, and the kit on its own USB-C.
 * On it the kit answers as an I2C unit at GROVE_RADAR_ADDR (SDA white D10, SCL yellow D0, as Seeed's Grove
 * has them; the C5 tries both wirings anyway), and any read gets its newest GROVE_RADAR_LEN-byte block:
 *
 *   0..3   "MR60"
 *   4      version (1)
 *   5      what is known: 1 someone-there known, 2 someone there, 4 distance, 8 heart rate, 16 breathing,
 *          32 light, 64 people count
 *   6      people it tracks
 *   7      people placed in the block (0..3)
 *   8..9   sequence, up by one with every new reading
 *   10..11 distance to the nearest, cm
 *   12     heart rate per minute
 *   13     breathing per minute
 *   14..15 the room's light, lx
 *   16..18 its mesh node id
 *   19     its field of view, degrees across
 *   20     how far it sees, decimetres
 *   21     how far it reads vitals, decimetres
 *   22..39 each placed person: x (cm across its face, + to its right), y (cm out from it), v (cm/s, + away),
 *          int16 each
 *   40     0
 *   41     CRC-8 (polynomial 0x31, start 0xFF, Sensirion's) over bytes 0..40
 *
 * Every number little-endian.
 */
#ifndef GROVE_RADAR_H
#define GROVE_RADAR_H

#include <math.h>
#include <stdint.h>
#include <string.h>

#define GROVE_RADAR_ADDR 0x6E
#define GROVE_RADAR_LEN  42
#define GROVE_RADAR_VER  1
#define GROVE_RADAR_TG   3
#define GROVE_RADAR_UNIT "MR60BHA2"   /* the C5's name for the unit on the port */

#define GROVE_RADAR_F_PRESK 1
#define GROVE_RADAR_F_PRES  2
#define GROVE_RADAR_F_DIST  4
#define GROVE_RADAR_F_HR    8
#define GROVE_RADAR_F_BR    16
#define GROVE_RADAR_F_LUX   32
#define GROVE_RADAR_F_N     64

typedef struct {
    uint16_t seq;
    int8_t pres;                    /* someone there 1, nobody 0, not known -1 */
    float dist, hr, br;             /* metres, per minute, per minute; NAN not known */
    int n;                          /* people it tracks; -1 not known */
    int32_t lux;                    /* -1 not known */
    int ntg;                        /* people placed */
    float tg[GROVE_RADAR_TG][3];    /* metres across its face, metres out, m/s */
    float fov, rng, vr;             /* degrees, metres, metres */
    uint8_t id[3];
} grove_radar_t;

static inline uint8_t grove_radar_crc(const uint8_t *b, int n)
{
    uint8_t c = 0xFF;
    for (int i = 0; i < n; i++) {
        c ^= b[i];
        for (int k = 0; k < 8; k++) c = c & 0x80 ? (uint8_t)(c << 1 ^ 0x31) : (uint8_t)(c << 1);
    }
    return c;
}

static inline void grove_radar_put16(uint8_t *p, int v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static inline int grove_radar_s16(const uint8_t *p) { return (int16_t)(uint16_t)(p[0] | p[1] << 8); }

static inline int grove_radar_clamp(float v, float k, int lo, int hi)
{
    float x = v * k;
    int i = (int)(x < 0 ? x - 0.5f : x + 0.5f);
    return i < lo ? lo : i > hi ? hi : i;
}

static inline void grove_radar_pack(const grove_radar_t *r, uint8_t out[GROVE_RADAR_LEN])
{
    memset(out, 0, GROVE_RADAR_LEN);
    out[0] = 'M', out[1] = 'R', out[2] = '6', out[3] = '0';
    out[4] = GROVE_RADAR_VER;
    uint8_t f = 0;
    if (r->pres >= 0) f |= GROVE_RADAR_F_PRESK | (r->pres ? GROVE_RADAR_F_PRES : 0);
    if (!isnan(r->dist) && r->dist >= 0) f |= GROVE_RADAR_F_DIST;
    if (!isnan(r->hr) && r->hr > 0) f |= GROVE_RADAR_F_HR;
    if (!isnan(r->br) && r->br > 0) f |= GROVE_RADAR_F_BR;
    if (r->lux >= 0) f |= GROVE_RADAR_F_LUX;
    if (r->n >= 0) f |= GROVE_RADAR_F_N;
    out[5] = f;
    out[6] = (uint8_t)(r->n < 0 ? 0 : r->n > 255 ? 255 : r->n);
    int ntg = r->ntg < 0 ? 0 : r->ntg > GROVE_RADAR_TG ? GROVE_RADAR_TG : r->ntg;
    out[7] = (uint8_t)ntg;
    grove_radar_put16(out + 8, r->seq);
    if (f & GROVE_RADAR_F_DIST) grove_radar_put16(out + 10, grove_radar_clamp(r->dist, 100.0f, 0, 65535));
    if (f & GROVE_RADAR_F_HR) out[12] = (uint8_t)grove_radar_clamp(r->hr, 1.0f, 0, 255);
    if (f & GROVE_RADAR_F_BR) out[13] = (uint8_t)grove_radar_clamp(r->br, 1.0f, 0, 255);
    if (f & GROVE_RADAR_F_LUX) grove_radar_put16(out + 14, r->lux > 65535 ? 65535 : (int)r->lux);
    memcpy(out + 16, r->id, 3);
    out[19] = (uint8_t)grove_radar_clamp(r->fov, 1.0f, 0, 255);
    out[20] = (uint8_t)grove_radar_clamp(r->rng, 10.0f, 0, 255);
    out[21] = (uint8_t)grove_radar_clamp(r->vr, 10.0f, 0, 255);
    for (int i = 0; i < ntg; i++) {
        uint8_t *p = out + 22 + 6 * i;
        grove_radar_put16(p, grove_radar_clamp(r->tg[i][0], 100.0f, -32767, 32767));
        grove_radar_put16(p + 2, grove_radar_clamp(r->tg[i][1], 100.0f, -32767, 32767));
        grove_radar_put16(p + 4, grove_radar_clamp(r->tg[i][2], 100.0f, -32767, 32767));
    }
    out[GROVE_RADAR_LEN - 1] = grove_radar_crc(out, GROVE_RADAR_LEN - 1);
}

/* 1 when b is a whole, good block (its words, its version, its CRC), r filled; 0 otherwise. */
static inline int grove_radar_unpack(const uint8_t b[GROVE_RADAR_LEN], grove_radar_t *r)
{
    if (b[0] != 'M' || b[1] != 'R' || b[2] != '6' || b[3] != '0' || b[4] != GROVE_RADAR_VER) return 0;
    if (grove_radar_crc(b, GROVE_RADAR_LEN - 1) != b[GROVE_RADAR_LEN - 1]) return 0;
    uint8_t f = b[5];
    r->pres = (f & GROVE_RADAR_F_PRESK) ? (f & GROVE_RADAR_F_PRES ? 1 : 0) : -1;
    r->n = (f & GROVE_RADAR_F_N) ? b[6] : -1;
    r->ntg = b[7] > GROVE_RADAR_TG ? GROVE_RADAR_TG : b[7];
    r->seq = (uint16_t)(b[8] | b[9] << 8);
    r->dist = (f & GROVE_RADAR_F_DIST) ? (float)(b[10] | b[11] << 8) / 100.0f : NAN;
    r->hr = (f & GROVE_RADAR_F_HR) ? (float)b[12] : NAN;
    r->br = (f & GROVE_RADAR_F_BR) ? (float)b[13] : NAN;
    r->lux = (f & GROVE_RADAR_F_LUX) ? (int32_t)(b[14] | b[15] << 8) : -1;
    memcpy(r->id, b + 16, 3);
    r->fov = (float)b[19];
    r->rng = (float)b[20] / 10.0f;
    r->vr = (float)b[21] / 10.0f;
    for (int i = 0; i < r->ntg; i++) {
        const uint8_t *p = b + 22 + 6 * i;
        r->tg[i][0] = (float)grove_radar_s16(p) / 100.0f;
        r->tg[i][1] = (float)grove_radar_s16(p + 2) / 100.0f;
        r->tg[i][2] = (float)grove_radar_s16(p + 4) / 100.0f;
    }
    return 1;
}

#endif
