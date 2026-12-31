/**
 * fox_probe_core.h - a probe hunt's plain C: no hardware, tested on the host
 * (test/host/fox_probe_test.cpp); fox_probe.cpp runs it on the Recon and the OUI SPY.
 *
 * A probe hunt follows the device that sends Wi-Fi probe requests for one network. Phones change
 * their address, but they keep asking for the networks they know, so the name asked for follows
 * the device through its address changes. Each probe request heard that asks for the name, exactly
 * (the same bytes: case, spaces and all), is a reading of the hunt, as an advert of a BLE target is.
 *
 *   the name   `fox target probe <ssid>`: the rest of the line after "probe ", spaces kept; or
 *              `fox target probehex <hex>`: its bytes as hex, for a name a console line can't
 *              carry. 1 to 32 bytes, any bytes (an SSID element's).
 *   the lines  each probe request counted (fox_probe.cpp: the C5's 2 s hold on a device's repeats
 *              first, or the board's own):
 *                FOXPROBE {"ssid":"<name>","mac":"AA:BB:CC:DD:EE:FF","rssi":<dBm>,"ch":<channel>}
 *              and the status line (mode_ctl.cpp `fox`), whose keys stay as they were, with three
 *              more while a probe hunt runs ("target" "" then: the hunt has no MAC):
 *                FOX {"target","rssi","ago","tracking","buzzer","led","sweep"[,"probe","pmac","pago"]}
 *              pmac the sender of the last one counted ("" none yet), pago ms since it (-1 none).
 *   in JSON    the name as the inside of a JSON string: '"' and '\' escaped, \n \r \t \b \f, any
 *              other byte under 0x20 and 0x7F as \u00XX, UTF-8 kept, and a byte that is not UTF-8
 *              as \u00XX too (its Latin-1 character: a name an old router keeps in Latin-1 reads
 *              with its accents). Never a position in any of these lines.
 *   the key    the hunt's name for the parts that tell hunts apart (the fox track, the sweep, the
 *              screen): "P" and 16 hex digits of two hashes of the name, 17 characters as a MAC's
 *              are, never one (no colons).
 *   readings   a probe request's signal goes on the fox track as FT_PROBE (fox_track_core.h): the
 *              track's points and estimates say "src":"probe".
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FP_NAME_MAX  32                       /* an SSID element's bytes */
#define FP_JSON_MAX  (FP_NAME_MAX * 6 + 1)    /* the name in JSON at its longest (every byte \u00XX), its NUL */
#define FP_SHOW_MAX  (FP_NAME_MAX + 1)        /* the name for the panel or the OK line at its longest, its NUL */
#define FP_LINE_MAX  280                      /* room for the longest FOXPROBE line, its line end and NUL */
#define FP_FOX_MAX   480                      /* ... and the longest FOX line */
#define FP_LOCK_MS   60000u                   /* the channel the name was last heard on is listened to this long (the
                                               * Recon's C5; the OUI SPY's the same: hl_sniff_core.h HS_FOX_PROBE_LOST_MS) */

/* The name hunted: n bytes, 0 none. */
typedef struct {
    uint8_t b[FP_NAME_MAX];
    uint8_t n;
} fp_name_t;

/* The name from the console's text (len bytes, any; 1 to 32): false, and none, past that. */
bool fp_from_text(fp_name_t *o, const char *s, size_t len);
/* The name from hex (len characters: 2 to 64 hex digits, an even count, either case, nothing else):
 * false, and none, for anything else. */
bool fp_from_hex(fp_name_t *o, const char *s, size_t len);
/* A probe request's name (n bytes) is the one hunted: exactly the same bytes; never with none hunted. */
bool fp_match(const fp_name_t *t, const uint8_t *ssid, size_t n);
/* The same name (two with none are the same). */
bool fp_same(const fp_name_t *a, const fp_name_t *b);

/* n bytes as the inside of a JSON string (above) into out (cap bytes, its NUL included): its length.
 * An escape that would not fit whole is left out with all after it, so out is always valid JSON
 * inside quotes; FP_JSON_MAX always holds a name whole. */
size_t fp_json(char *out, size_t cap, const uint8_t *s, size_t n);
/* For the OK line: the bytes as they are, but one a console line can't carry (under 0x20, 0x7F) and
 * one that is not UTF-8 as '?', so the line stays one line of text. Its length (cap as fp_json). */
size_t fp_text(char *out, size_t cap, const uint8_t *s, size_t n);
/* For the panel, whose fonts draw printable ASCII: those as they are, any other character (a UTF-8
 * one whole, or a byte that is none) one '?'. Its length, at most the name's bytes. */
size_t fp_screen(char *out, size_t cap, const uint8_t *s, size_t n);

/* The hunt's key (above) into out: "" with no name. */
void fp_key(const fp_name_t *t, char out[18]);

/* The FOXPROBE line, with its "\n", into out: its length, 0 (out "") when it does not fit or there
 * is no name. sa the sender as on air (most significant byte first), rssi dBm, ch the Wi-Fi
 * channel it was heard on. */
int fp_fmt_probe(char *out, size_t cap, const fp_name_t *t, const uint8_t sa[6], int rssi, unsigned ch);

/* The status line's fields: the first seven as they always were, probe NULL (or no name) for a hunt
 * that is no probe hunt; pmac and pago only with probe. */
typedef struct {
    const char *target;                       /* the MAC hunted, "" none (and in a probe hunt) */
    int rssi;                                 /* the hunt's last reading, 0 never heard */
    unsigned long ago;                        /* ms since it */
    bool tracking, buzzer, led;
    const char *sweep;                        /* "once" or "continuous" */
    const fp_name_t *probe;
    const char *pmac;                         /* "" none yet */
    long pago;                                /* -1 none yet */
} fp_fox_t;
/* The FOX line, with its "\n", into out: its length, 0 (out "") when it does not fit. */
int fp_fmt_fox(char *out, size_t cap, const fp_fox_t *f);

#ifdef __cplusplus
}
#endif
