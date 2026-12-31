/**
 * sdr_proto.c - ESP-SDR's serial protocol, the Recon's side. See sdr_proto.h.
 */
#include "sdr_proto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ CRC, rates */

/* zlib's CRC-32 (reflected 0xEDB88320), in flash. */
static const uint32_t k_crc[256] = {
    0x00000000u, 0x77073096u, 0xee0e612cu, 0x990951bau, 0x076dc419u, 0x706af48fu,
    0xe963a535u, 0x9e6495a3u, 0x0edb8832u, 0x79dcb8a4u, 0xe0d5e91eu, 0x97d2d988u,
    0x09b64c2bu, 0x7eb17cbdu, 0xe7b82d07u, 0x90bf1d91u, 0x1db71064u, 0x6ab020f2u,
    0xf3b97148u, 0x84be41deu, 0x1adad47du, 0x6ddde4ebu, 0xf4d4b551u, 0x83d385c7u,
    0x136c9856u, 0x646ba8c0u, 0xfd62f97au, 0x8a65c9ecu, 0x14015c4fu, 0x63066cd9u,
    0xfa0f3d63u, 0x8d080df5u, 0x3b6e20c8u, 0x4c69105eu, 0xd56041e4u, 0xa2677172u,
    0x3c03e4d1u, 0x4b04d447u, 0xd20d85fdu, 0xa50ab56bu, 0x35b5a8fau, 0x42b2986cu,
    0xdbbbc9d6u, 0xacbcf940u, 0x32d86ce3u, 0x45df5c75u, 0xdcd60dcfu, 0xabd13d59u,
    0x26d930acu, 0x51de003au, 0xc8d75180u, 0xbfd06116u, 0x21b4f4b5u, 0x56b3c423u,
    0xcfba9599u, 0xb8bda50fu, 0x2802b89eu, 0x5f058808u, 0xc60cd9b2u, 0xb10be924u,
    0x2f6f7c87u, 0x58684c11u, 0xc1611dabu, 0xb6662d3du, 0x76dc4190u, 0x01db7106u,
    0x98d220bcu, 0xefd5102au, 0x71b18589u, 0x06b6b51fu, 0x9fbfe4a5u, 0xe8b8d433u,
    0x7807c9a2u, 0x0f00f934u, 0x9609a88eu, 0xe10e9818u, 0x7f6a0dbbu, 0x086d3d2du,
    0x91646c97u, 0xe6635c01u, 0x6b6b51f4u, 0x1c6c6162u, 0x856530d8u, 0xf262004eu,
    0x6c0695edu, 0x1b01a57bu, 0x8208f4c1u, 0xf50fc457u, 0x65b0d9c6u, 0x12b7e950u,
    0x8bbeb8eau, 0xfcb9887cu, 0x62dd1ddfu, 0x15da2d49u, 0x8cd37cf3u, 0xfbd44c65u,
    0x4db26158u, 0x3ab551ceu, 0xa3bc0074u, 0xd4bb30e2u, 0x4adfa541u, 0x3dd895d7u,
    0xa4d1c46du, 0xd3d6f4fbu, 0x4369e96au, 0x346ed9fcu, 0xad678846u, 0xda60b8d0u,
    0x44042d73u, 0x33031de5u, 0xaa0a4c5fu, 0xdd0d7cc9u, 0x5005713cu, 0x270241aau,
    0xbe0b1010u, 0xc90c2086u, 0x5768b525u, 0x206f85b3u, 0xb966d409u, 0xce61e49fu,
    0x5edef90eu, 0x29d9c998u, 0xb0d09822u, 0xc7d7a8b4u, 0x59b33d17u, 0x2eb40d81u,
    0xb7bd5c3bu, 0xc0ba6cadu, 0xedb88320u, 0x9abfb3b6u, 0x03b6e20cu, 0x74b1d29au,
    0xead54739u, 0x9dd277afu, 0x04db2615u, 0x73dc1683u, 0xe3630b12u, 0x94643b84u,
    0x0d6d6a3eu, 0x7a6a5aa8u, 0xe40ecf0bu, 0x9309ff9du, 0x0a00ae27u, 0x7d079eb1u,
    0xf00f9344u, 0x8708a3d2u, 0x1e01f268u, 0x6906c2feu, 0xf762575du, 0x806567cbu,
    0x196c3671u, 0x6e6b06e7u, 0xfed41b76u, 0x89d32be0u, 0x10da7a5au, 0x67dd4accu,
    0xf9b9df6fu, 0x8ebeeff9u, 0x17b7be43u, 0x60b08ed5u, 0xd6d6a3e8u, 0xa1d1937eu,
    0x38d8c2c4u, 0x4fdff252u, 0xd1bb67f1u, 0xa6bc5767u, 0x3fb506ddu, 0x48b2364bu,
    0xd80d2bdau, 0xaf0a1b4cu, 0x36034af6u, 0x41047a60u, 0xdf60efc3u, 0xa867df55u,
    0x316e8eefu, 0x4669be79u, 0xcb61b38cu, 0xbc66831au, 0x256fd2a0u, 0x5268e236u,
    0xcc0c7795u, 0xbb0b4703u, 0x220216b9u, 0x5505262fu, 0xc5ba3bbeu, 0xb2bd0b28u,
    0x2bb45a92u, 0x5cb36a04u, 0xc2d7ffa7u, 0xb5d0cf31u, 0x2cd99e8bu, 0x5bdeae1du,
    0x9b64c2b0u, 0xec63f226u, 0x756aa39cu, 0x026d930au, 0x9c0906a9u, 0xeb0e363fu,
    0x72076785u, 0x05005713u, 0x95bf4a82u, 0xe2b87a14u, 0x7bb12baeu, 0x0cb61b38u,
    0x92d28e9bu, 0xe5d5be0du, 0x7cdcefb7u, 0x0bdbdf21u, 0x86d3d2d4u, 0xf1d4e242u,
    0x68ddb3f8u, 0x1fda836eu, 0x81be16cdu, 0xf6b9265bu, 0x6fb077e1u, 0x18b74777u,
    0x88085ae6u, 0xff0f6a70u, 0x66063bcau, 0x11010b5cu, 0x8f659effu, 0xf862ae69u,
    0x616bffd3u, 0x166ccf45u, 0xa00ae278u, 0xd70dd2eeu, 0x4e048354u, 0x3903b3c2u,
    0xa7672661u, 0xd06016f7u, 0x4969474du, 0x3e6e77dbu, 0xaed16a4au, 0xd9d65adcu,
    0x40df0b66u, 0x37d83bf0u, 0xa9bcae53u, 0xdebb9ec5u, 0x47b2cf7fu, 0x30b5ffe9u,
    0xbdbdf21cu, 0xcabac28au, 0x53b39330u, 0x24b4a3a6u, 0xbad03605u, 0xcdd70693u,
    0x54de5729u, 0x23d967bfu, 0xb3667a2eu, 0xc4614ab8u, 0x5d681b02u, 0x2a6f2b94u,
    0xb40bbe37u, 0xc30c8ea1u, 0x5a05df1bu, 0x2d02ef8du,
};

uint32_t sdr_crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    uint32_t c = crc ^ 0xFFFFFFFFu;
    while (n--) c = k_crc[(c ^ *p++) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

uint32_t sdr_rate_hz(unsigned code)
{
    static const uint32_t k_hz[SDR_RATES] = { 80000000u, 40000000u, 20000000u, 10000000u, 8000000u,
                                              4000000u,  16000000u, 32000000u, 10666667u, 6400000u };
    return code < SDR_RATES ? k_hz[code] : 0u;
}

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32); }

/* ------------------------------------------------------------------ the byte stream */

void sdr_rx_init(sdr_rx_t *rx, uint8_t *buf, size_t cap)
{
    memset(rx, 0, sizeof(*rx));
    rx->buf = buf;
    rx->cap = cap;
}

void sdr_rx_reset(sdr_rx_t *rx)
{
    rx->n = 0;
    rx->mode = SDR_RX_LINES;
    rx->expect = 0;
    rx->overlong = false;
    rx->need = 0;
}

void sdr_rx_expect_stream(sdr_rx_t *rx) { rx->expect = 'S'; }

void sdr_rx_expect_data(sdr_rx_t *rx, unsigned bits)
{
    rx->expect = 'D';
    rx->data_bits = bits == 20 ? 20 : 16;
}

bool sdr_rx_streaming(const sdr_rx_t *rx) { return rx->mode == SDR_RX_STREAM; }

bool sdr_is_bat(const char *line) { return line && !strncmp(line, "BAT ", 4); }

bool sdr_parse_start(const char *line, char *out, size_t cap)
{
    if (!out || !cap) return false;
    out[0] = '\0';
    if (!line || strncmp(line, "START ", 6)) return false;
    size_t k = 0;
    for (const char *s = line + 6; *s && *s != '\r' && *s != '\n'; ++s) {
        const char ch = *s;
        if (ch != ' ' && !(ch >= 'a' && ch <= 'z') && !(ch >= '0' && ch <= '9')) {
            out[0] = '\0';
            return false;
        }
        if (ch == ' ' && (!k || out[k - 1] == ' ')) continue;      /* no leading or doubled spaces */
        if (k + 1 >= cap) {                                        /* as much as fits, whole words */
            while (k && out[k - 1] != ' ') k--;
            break;
        }
        out[k++] = ch;
    }
    while (k && out[k - 1] == ' ') k--;
    out[k] = '\0';
    return k > 0;
}

size_t sdr_fx_line(char kind, const uint8_t *p, size_t n, char *out, size_t cap)
{
    static const char k_hex[] = "0123456789ABCDEF";
    size_t len = 5 + 2 * n + 1;                     /* "FX S " + hex + newline */
    if (!out || !p || !n || len + 1 > cap) return 0;
    out[0] = 'F';
    out[1] = 'X';
    out[2] = ' ';
    out[3] = kind;
    out[4] = ' ';
    for (size_t i = 0; i < n; ++i) {
        out[5 + 2 * i] = k_hex[p[i] >> 4];
        out[6 + 2 * i] = k_hex[p[i] & 15];
    }
    out[len - 1] = '\n';
    out[len] = '\0';
    return len;
}

uint32_t sdr_data_bytes(uint32_t samples, unsigned bits)
{
    return (uint32_t)(((uint64_t)samples * bits * 2u + 7u) / 8u);
}

static void emit_bad(sdr_rx_t *rx, char what, sdr_rx_cb_t cb, void *ctx)
{
    sdr_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDR_EV_BAD;
    ev.what = what;
    if (what != 'L') rx->bad_crc++;
    if (cb) cb(ctx, &ev);
}

/* A whole line in buf[0 .. len): what it is, and what comes after it. */
static void line_done(sdr_rx_t *rx, size_t len, sdr_rx_cb_t cb, void *ctx)
{
    char *line = (char *)rx->buf;
    line[len] = '\0';
    uint8_t expect = rx->expect;
    if (!sdr_is_bat(line)) rx->expect = 0;          /* a BAT line answers nothing: the reply still to come */
    else expect = 0;
    rx->lines++;
    sdr_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDR_EV_LINE;
    ev.line = line;
    ev.len = len;
    sdr_spec_start_t st;
    uint32_t samples, crc, us;
    if (expect == 'S' && sdr_parse_spec_start(line, &st) && st.bins >= 16 && st.bins <= SDR_BINS_MAX &&
        !(st.bins & (st.bins - 1))) {
        rx->bins = (uint16_t)st.bins;
        rx->mode = SDR_RX_STREAM;
    } else if (expect == 'D' && sdr_parse_data(line, &samples, &crc, &us)) {
        rx->data_samples = samples;
        rx->data_crc = crc;
        rx->data_us = us;
        rx->need = sdr_data_bytes(samples, rx->data_bits);
        rx->mode = rx->need <= rx->cap ? SDR_RX_DATA : SDR_RX_SKIP;
    }
    if (cb) cb(ctx, &ev);
}

/* A record cut short (a host that fell behind loses part of one, docs/spectrum.md) is followed
 * by the end line: true when the bytes after the record's start hold a whole SPECEND line. */
static bool end_follows(const uint8_t *k, size_t avail)
{
    for (size_t i = 4; i + 8 <= avail; ++i) {
        if (k[i] != 'S' || memcmp(k + i, "SPECEND ", 8)) continue;
        const uint8_t *nl = (const uint8_t *)memchr(k + i, '\n', avail - i);
        if (!nl || nl - (k + i) > 150) return false;
        char line[160];
        size_t l = (size_t)(nl - (k + i));
        memcpy(line, k + i, l);
        line[l] = '\0';
        if (l && line[l - 1] == '\r') line[l - 1] = '\0';
        return sdr_parse_specend(line, NULL);
    }
    return false;
}

/* Bytes in a stream: frames, records, the end line, or bytes lost between them. Returns how
 * many bytes of buf were used (the rest wait for more); sets *ended at SPECEND. */
static size_t stream_take(sdr_rx_t *rx, sdr_rx_cb_t cb, void *ctx, bool *ended)
{
    uint8_t *b = rx->buf;
    size_t n = rx->n, at = 0;
    bool lost = false;
    while (n - at >= 4) {
        const uint8_t *k = b + at;
        if (!memcmp(k, "SPC1", 4)) {
            size_t need = SDR_FRAME_HDR + rx->bins + 4u;
            if (n - at < need) {
                if (!end_follows(k, n - at)) break;
                emit_bad(rx, 'F', cb, ctx);           /* cut short: the end line comes next */
                at += 1;
                continue;
            }
            uint32_t want = le32(k + need - 4);
            if (sdr_crc32(0, k, need - 4) == want && k[26] < 16 && (1u << k[26]) == rx->bins && k[27]) {
                sdr_event_t ev;
                memset(&ev, 0, sizeof(ev));
                ev.type = SDR_EV_FRAME;
                ev.frame.seq = le32(k + 4);
                ev.frame.first = le64(k + 8);
                ev.frame.span = le32(k + 16);
                ev.frame.ffts = le16(k + 20);
                ev.frame.flags = k[22];
                ev.frame.gain = k[23];
                ev.frame.drops = le16(k + 24);
                ev.frame.bins = rx->bins;
                ev.frame.step = k[27];
                ev.frame.power = k + SDR_FRAME_HDR;
                rx->frames++;
                lost = false;
                if (cb) cb(ctx, &ev);
                at += need;
            } else {
                emit_bad(rx, 'F', cb, ctx);   /* look inside it for the next record */
                at += 1;
            }
            continue;
        }
        if (!memcmp(k, "SPS1", 4)) {
            if (n - at < SDR_STATS_LEN) {
                if (!end_follows(k, n - at)) break;
                emit_bad(rx, 'S', cb, ctx);
                at += 1;
                continue;
            }
            if (sdr_crc32(0, k, SDR_STATS_LEN - 4) == le32(k + SDR_STATS_LEN - 4)) {
                sdr_event_t ev;
                memset(&ev, 0, sizeof(ev));
                ev.type = SDR_EV_STATS;
                ev.stats.load0 = le16(k + 4);
                ev.stats.load1 = le16(k + 6);
                ev.stats.coverage = le16(k + 8);
                ev.stats.mode = le16(k + 10);
                ev.stats.heap = le32(k + 12);
                ev.stats.block = le32(k + 16);
                ev.stats.abandoned = le32(k + 20);
                ev.stats.dropped = le32(k + 24);
                ev.stats.late = le16(k + 28);
                ev.stats.queue = le16(k + 30);
                ev.stats.ffts_per_s = le32(k + 32);
                rx->stats++;
                lost = false;
                if (cb) cb(ctx, &ev);
                at += SDR_STATS_LEN;
            } else {
                emit_bad(rx, 'S', cb, ctx);
                at += 1;
            }
            continue;
        }
        if (!memcmp(k, "BAT ", 4)) {
            /* the Recon's ESP-SDR: its battery between two records, handed on as a line */
            const uint8_t *nl = (const uint8_t *)memchr(k, '\n', n - at);
            if (!nl) {
                if (n - at < SDR_BAT_LINE_MAX) break;       /* still coming */
                at += 1;                                    /* no line that long: not it */
                continue;
            }
            size_t len = (size_t)(nl - k);
            if (len >= SDR_BAT_LINE_MAX) {
                at += 1;
                continue;
            }
            char *line = (char *)b + at;
            size_t l = len;
            if (l && line[l - 1] == '\r') l--;
            line[l] = '\0';
            sdr_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = SDR_EV_LINE;
            ev.line = line;
            ev.len = l;
            rx->lines++;
            lost = false;
            if (cb) cb(ctx, &ev);
            at += len + 1;
            continue;
        }
        if (!memcmp(k, "SPEC", 4)) {
            const uint8_t *nl = (const uint8_t *)memchr(k, '\n', n - at);
            if (!nl) {
                if (n - at < 160) break;                    /* the end line, still coming */
                at += 1;                                    /* no line that long: not it */
                continue;
            }
            size_t len = (size_t)(nl - k);
            if (len >= 7 && !memcmp(k, "SPECEND", 7)) {
                /* the line, NUL terminated where the newline was */
                char *line = (char *)b + at;
                size_t l = len;
                if (l && line[l - 1] == '\r') l--;
                line[l] = '\0';
                sdr_event_t ev;
                memset(&ev, 0, sizeof(ev));
                ev.type = SDR_EV_END;
                ev.line = line;
                ev.len = l;
                rx->lines++;
                if (cb) cb(ctx, &ev);
                *ended = true;
                return at + len + 1;
            }
            at += 1;
            continue;
        }
        /* not a record: hunt for the next one (S..., or a BAT line) */
        if (!lost) emit_bad(rx, 'L', cb, ctx);
        lost = true;
        size_t from = at + 1;
        size_t to = from;
        while (to < n && b[to] != 'S' && b[to] != 'B') to++;
        rx->lost += (uint32_t)(to - at);
        at = to;
    }
    return at;
}

void sdr_rx_feed(sdr_rx_t *rx, const uint8_t *p, size_t n, sdr_rx_cb_t cb, void *ctx)
{
    while (n > 0) {
        if (rx->mode == SDR_RX_DATA || rx->mode == SDR_RX_SKIP) {
            size_t take = n < rx->need ? n : rx->need;
            if (rx->mode == SDR_RX_DATA) {
                memcpy(rx->buf + rx->n, p, take);
                rx->n += take;
            }
            p += take;
            n -= take;
            rx->need -= take;
            if (rx->need) continue;
            if (rx->mode == SDR_RX_DATA && sdr_crc32(0, rx->buf, rx->n) == rx->data_crc) {
                sdr_event_t ev;
                memset(&ev, 0, sizeof(ev));
                ev.type = SDR_EV_DATA;
                ev.data = rx->buf;
                ev.len = rx->n;
                ev.samples = rx->data_samples;
                ev.capture_us = rx->data_us;
                ev.bits = rx->data_bits;
                if (cb) cb(ctx, &ev);
            } else {
                emit_bad(rx, 'D', cb, ctx);
            }
            rx->n = 0;
            rx->mode = SDR_RX_LINES;
            continue;
        }
        if (rx->mode == SDR_RX_LINES) {
            const uint8_t *nl = (const uint8_t *)memchr(p, '\n', n);
            size_t take = nl ? (size_t)(nl - p) : n;
            for (size_t i = 0; i < take; ++i) {
                if (p[i] == '\r') continue;
                if (rx->n + 1 < rx->cap && rx->n < SDR_LINE_MAX) rx->buf[rx->n++] = p[i];
                else rx->overlong = true;
            }
            p += take;
            n -= take;
            if (!nl) continue;
            p++;                                            /* the newline */
            n--;
            if (rx->overlong) {
                rx->dropped_lines++;
                rx->overlong = false;
                rx->n = 0;
                rx->expect = 0;
                continue;
            }
            size_t len = rx->n;
            rx->n = 0;
            line_done(rx, len, cb, ctx);
            continue;
        }
        /* a stream: append, take what is whole */
        size_t room = rx->cap - rx->n;
        size_t take = n < room ? n : room;
        memcpy(rx->buf + rx->n, p, take);
        rx->n += take;
        p += take;
        n -= take;
        bool ended = false;
        size_t used = stream_take(rx, cb, ctx, &ended);
        size_t left = rx->n - used;
        if (ended) {
            /* back to lines: what came after SPECEND is read as lines (moved to the end of the
             * buffer: a line never grows faster than it is read, so it cannot catch up) */
            rx->mode = SDR_RX_LINES;
            uint8_t *tail = rx->buf + rx->cap - left;
            memmove(tail, rx->buf + used, left);
            rx->n = 0;
            if (left) sdr_rx_feed(rx, tail, left, cb, ctx);
            continue;
        }
        if (used) memmove(rx->buf, rx->buf + used, left);
        rx->n = left;
        if (rx->n == rx->cap) {                             /* nothing whole in a full buffer */
            emit_bad(rx, 'L', cb, ctx);
            rx->lost += (uint32_t)rx->n;
            rx->n = 0;
        }
    }
}

/* ------------------------------------------------------------------ replies */

bool sdr_parse_info(const char *line, sdr_info_t *out)
{
    sdr_info_t i;
    memset(&i, 0, sizeof(i));
    char extra;
    if (sscanf(line, "%15s %u %11s %u %c", i.family, &i.proto, i.mode, &i.max_samples, &extra) != 4) return false;
    if (!strcmp(i.family, "ERR") || strlen(i.family) < 4 || strcmp(i.family + strlen(i.family) - 3, "SDR")) return false;
    if (out) *out = i;
    return true;
}

bool sdr_caps_has(const char *caps, const char *flag)
{
    if (strncmp(caps, "CAPS", 4) || (caps[4] != ' ' && caps[4] != '\0')) return false;
    size_t fl = strlen(flag);
    for (const char *s = caps + 4; *s;) {
        while (*s == ' ') s++;
        const char *e = s;
        while (*e && *e != ' ') e++;
        if ((size_t)(e - s) == fl && !strncmp(s, flag, fl)) return true;
        s = e;
    }
    return false;
}

/* The array after "key": up to max integers into v; -1 when the key is missing or not an
 * array, -2 when it is null. */
static int json_ints(const char *s, const char *key, long long *v, int max)
{
    char k[32];
    snprintf(k, sizeof(k), "\"%s\"", key);
    const char *p = strstr(s, k);
    if (!p) return -1;
    p += strlen(k);
    while (*p == ' ') p++;
    if (*p++ != ':') return -1;
    while (*p == ' ') p++;
    if (!strncmp(p, "null", 4)) return -2;
    if (*p++ != '[') return -1;
    int n = 0;
    for (;;) {
        while (*p == ' ') p++;
        if (*p == ']') return n;
        char *e;
        long long x = strtoll(p, &e, 10);
        if (e == p) return -1;
        if (n < max) v[n] = x;
        n++;
        p = e;
        while (*p == ' ') p++;
        if (*p == ',') { p++; continue; }
        if (*p == ']') return n;
        return -1;
    }
}

bool sdr_parse_limits(const char *line, sdr_limits_t *out)
{
    if (strncmp(line, "LIMITS ", 7) || !strchr(line, '{')) return false;
    sdr_limits_t l;
    memset(&l, 0, sizeof(l));
    long long v[SDR_RATES + 2];
    if (json_ints(line, "gain", v, 3) != 3) return false;
    l.gain_min = (int)v[0];
    l.gain_max = (int)v[1];
    l.gain_step = (int)v[2];
    int nb = json_ints(line, "bandwidth", v, 4);
    if (nb == 4) {
        l.bw = true;
        l.bw_min = (unsigned)v[0];
        l.bw_max = (unsigned)v[1];
        l.bw_step = (unsigned)v[2];
        l.bw_default = (unsigned)v[3];
    } else if (nb != -2) {
        return false;
    }
    int nr = json_ints(line, "rates", v, SDR_RATES);
    if (nr < 1) return false;
    l.nrates = nr > (int)SDR_RATES ? SDR_RATES : (unsigned)nr;
    for (unsigned i = 0; i < l.nrates; ++i) l.rates[i] = (uint32_t)v[i];
    int nbits = json_ints(line, "bits", v, 4);
    if (nbits < 1) return false;
    l.nbits = nbits > 4 ? 4 : (unsigned)nbits;
    for (unsigned i = 0; i < l.nbits; ++i) l.bits[i] = (unsigned)v[i];
    if (out) *out = l;
    return true;
}

bool sdr_parse_specinfo(const char *line, sdr_specinfo_t *out)
{
    if (strncmp(line, "SPECINFO ", 9) || !strchr(line, '{')) return false;
    sdr_specinfo_t si;
    memset(&si, 0, sizeof(si));
    const char *c = strstr(line, "\"continuous\"");
    const char *pr = strstr(line, "\"profiles\"");
    if (!pr) return false;
    if (c && c < pr) {
        c += 12;
        while (*c == ' ' || *c == ':') c++;
        si.continuous = !strncmp(c, "true", 4);
    }
    const char *t = strstr(line, "\"transports\"");
    if (t) {
        const char *open = strchr(t, '['), *close = open ? strchr(open, ']') : NULL;
        if (open && close) {
            for (const char *q = open; q < close; ++q) {
                if (!strncmp(q, "\"UART\"", 6)) si.uart = true;
                if (!strncmp(q, "\"USB\"", 5)) si.usb = true;
            }
        }
    } else {
        si.uart = si.usb = true;
    }
    const char *p = strchr(pr, '[');
    if (!p) return false;
    p++;
    for (;;) {
        while (*p == ' ' || *p == ',') p++;
        if (*p == ']') break;
        if (*p != '[') return false;
        p++;
        long long v[6];
        int k = 0;
        for (;;) {
            while (*p == ' ') p++;
            char *e;
            long long x = strtoll(p, &e, 10);
            if (e == p) {
                if (!strncmp(p, "true", 4)) { x = 1; e = (char *)p + 4; }
                else if (!strncmp(p, "false", 5)) { x = 0; e = (char *)p + 5; }
                else return false;
            }
            if (k < 6) v[k] = x;
            k++;
            p = e;
            while (*p == ' ') p++;
            if (*p == ',') { p++; continue; }
            if (*p == ']') { p++; break; }
            return false;
        }
        if (k < 5) return false;
        if (si.n < SDR_PROFILES_MAX) {
            sdr_profile_t *f = &si.p[si.n++];
            f->rate_hz = (uint32_t)v[0];
            f->rate_code = (uint8_t)v[1];
            f->bins = (uint16_t)v[2];
            f->stride = (uint8_t)v[3];
            f->units = (uint8_t)v[4];
            f->continuous = k >= 6 ? v[5] != 0 : si.continuous;
        }
    }
    if (out) *out = si;
    return si.n > 0;
}

const sdr_profile_t *sdr_profile(const sdr_specinfo_t *si, unsigned rate_code, unsigned bins)
{
    for (unsigned i = 0; i < si->n; ++i)
        if (si->p[i].rate_code == rate_code && si->p[i].bins == bins) return &si->p[i];
    return NULL;
}

bool sdr_parse_spec_start(const char *line, sdr_spec_start_t *out)
{
    sdr_spec_start_t s;
    char extra;
    if (strncmp(line, "SPEC ", 5)) return false;
    if (sscanf(line, "SPEC %u %u %u %u %c", &s.bins, &s.rate_hz, &s.pairs, &s.mhz, &extra) != 4) return false;
    if (out) *out = s;
    return true;
}

bool sdr_parse_specend(const char *line, sdr_specend_t *out)
{
    sdr_specend_t e;
    unsigned long long pairs, el;
    char extra;
    if (strncmp(line, "SPECEND ", 8)) return false;
    if (sscanf(line, "SPECEND %u %u %u %llu %llu %u %u %u %u %u %u %u %c", &e.status, &e.detail, &e.units, &pairs, &el,
               &e.late_max, &e.work_max, &e.frames, &e.drops, &e.abandoned, &e.ffts, &e.stopped_by_host, &extra) != 12)
        return false;
    e.pairs = pairs;
    e.elapsed_us = el;
    if (out) *out = e;
    return true;
}

bool sdr_parse_data(const char *line, uint32_t *samples, uint32_t *crc, uint32_t *us)
{
    unsigned s, u;
    unsigned long c;
    char hex[12], extra;
    if (strncmp(line, "DATA ", 5)) return false;
    if (sscanf(line, "DATA %u %11s %u %c", &s, hex, &u, &extra) != 3) return false;
    char *e;
    c = strtoul(hex, &e, 16);
    if (*e || e == hex || strlen(hex) > 8) return false;
    if (samples) *samples = s;
    if (crc) *crc = (uint32_t)c;
    if (us) *us = u;
    return true;
}

bool sdr_parse_gain(const char *line, sdr_gain_t *out)
{
    char mode[12];
    int code, mn, mx;
    unsigned bit;
    if (strncmp(line, "GAIN ", 5)) return false;
    int k = sscanf(line, "GAIN %11s %d %d %d %u", mode, &code, &mn, &mx, &bit);
    if (k < 4) return false;
    sdr_gain_t g;
    g.hardware = !strcmp(mode, "HARDWARE");
    if (!g.hardware && strcmp(mode, "MANUAL")) return false;
    g.code = g.hardware ? -1 : code;
    g.min = mn;
    g.max = mx;
    if (out) *out = g;
    return true;
}

/* ------------------------------------------------------------------ spectra */

void sdr_rf_order(const uint8_t *natural, unsigned n, bool mirror, uint8_t *out)
{
    unsigned h = n / 2;
    for (unsigned c = 0; c < n; ++c) out[c] = natural[mirror ? (h + n - c) % n : (c + h) % n];
}

void sdr_fold(const uint8_t *bins, unsigned n, uint8_t *cols, unsigned ncols, bool max)
{
    if (!n || !ncols) return;
    for (unsigned c = 0; c < ncols; ++c) {
        unsigned a = (unsigned)((uint64_t)c * n / ncols), b = (unsigned)((uint64_t)(c + 1) * n / ncols);
        if (b <= a) {
            cols[c] = bins[a < n ? a : n - 1];
            continue;
        }
        if (max) {
            uint8_t m = 0;
            for (unsigned i = a; i < b; ++i)
                if (bins[i] > m) m = bins[i];
            cols[c] = m;
        } else {
            unsigned s = 0;
            for (unsigned i = a; i < b; ++i) s += bins[i];
            cols[c] = (uint8_t)((s + (b - a) / 2) / (b - a));
        }
    }
}

double sdr_col_hz(double f0, double fs, unsigned n, double c)
{
    return f0 - fs / 2.0 + c * fs / (double)n;
}

int sdr_hz_col(double f0, double fs, unsigned n, double hz)
{
    double c = (hz - (f0 - fs / 2.0)) * (double)n / fs;
    if (c < 0 || c >= (double)n) return -1;
    return (int)c;
}

uint8_t sdr_percentile(const uint8_t *bins, unsigned n, unsigned pct)
{
    if (!n) return 0;
    unsigned h[256];
    memset(h, 0, sizeof(h));
    for (unsigned i = 0; i < n; ++i) h[bins[i]]++;
    unsigned want = (unsigned)((uint64_t)n * (pct > 100 ? 100 : pct) / 100), s = 0;
    for (unsigned v = 0; v < 256; ++v) {
        s += h[v];
        if (s > want) return (uint8_t)v;
    }
    return 255;
}

size_t sdr_base64(const uint8_t *p, size_t n, char *out)
{
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16;
        if (i + 1 < n) v |= (uint32_t)p[i + 1] << 8;
        if (i + 2 < n) v |= p[i + 2];
        out[o++] = k[(v >> 18) & 63];
        out[o++] = k[(v >> 12) & 63];
        out[o++] = i + 1 < n ? k[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? k[v & 63] : '=';
    }
    out[o] = '\0';
    return o;
}
