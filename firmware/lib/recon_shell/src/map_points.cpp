/**
 * map_points.cpp - wardriven devices placed on the MAP (map_points.h).
 */
#include "map_points.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <ctype.h>
#include <math.h>
#include <string.h>

#include "map_fx.h"
#include "rb_gps.h"
#include "rb_live.h"

#define PTS_N 512

static MapPt *s_pt;
static int s_n;
static uint32_t s_seq, s_ver, s_session;

/* ---------------------------------------------------------------- the session (map_points.h) */
#define SES_N    20000                  /* placed devices a session keeps for the MAP (200 KB) */
#define SES_BITS (1u << 20)             /* its addresses, a bit per hash: each counts once (128 KB) */
#define SESF_OPEN 1
typedef struct {
    uint32_t u, v;                      /* Web Mercator, 0 .. 2^32 */
    uint8_t radio, flags;
} SesPt;
static SesPt *s_ses;
static int s_sesN;
static uint8_t *s_sesSeen;
static uint32_t s_tot[MPK_N];

static bool ses_ready(void)
{
    if (!s_sesSeen) s_sesSeen = (uint8_t *)heap_caps_calloc(SES_BITS / 8, 1, MALLOC_CAP_SPIRAM);
    if (!s_ses) s_ses = (SesPt *)heap_caps_calloc(SES_N, sizeof(SesPt), MALLOC_CAP_SPIRAM);
    return s_sesSeen && s_ses;
}

/* True the first time this session for this address (and from then on it is marked). Two
 * addresses can share a bit: of 10,000 devices about 1 in 200 goes uncounted. */
static bool ses_first(const char *addr)
{
    uint32_t h = 2166136261u;
    for (const char *c = addr; *c; ++c) h = (h ^ (uint8_t)toupper((unsigned char)*c)) * 16777619u;
    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    uint32_t b = h & (SES_BITS - 1);
    uint8_t m = (uint8_t)(1u << (b & 7));
    if (s_sesSeen[b >> 3] & m) return false;
    s_sesSeen[b >> 3] |= m;
    return true;
}

static uint8_t kind_of(const MapPt *p)
{
    return p->radio == 1 ? MPK_BLE : p->radio == 2 ? MPK_ZB : p->ch > 14 ? MPK_WIFI5 : MPK_WIFI24;
}

/* A new row: counted once a session (its kind put right when its channel shows it is 5 GHz),
 * and once placed, where it is placed on the session's map. */
static void ses_row(MapPt *p)
{
    if (!p->counted) {
        p->counted = true;
        p->sesNew = ses_ready() && ses_first(p->addr);
        p->sesKind = kind_of(p);
        if (p->sesNew) s_tot[p->sesKind]++;
    } else if (p->sesNew && kind_of(p) != p->sesKind) {
        if (s_tot[p->sesKind]) s_tot[p->sesKind]--;
        p->sesKind = kind_of(p);
        s_tot[p->sesKind]++;
    }
    if (!p->hasPos || !p->sesNew || !s_ses) return;
    if (p->ses < 0) {
        if (s_sesN >= SES_N) return;
        p->ses = s_sesN++;
    }
    SesPt &q = s_ses[p->ses];
    double sn = sin(fmax(-85.0511, fmin(85.0511, p->lat)) * M_PI / 180);
    double u = (p->lon + 180.0) / 360.0, v = 0.5 - log((1 + sn) / (1 - sn)) / (4 * M_PI);
    q.u = (uint32_t)fmin(4294967295.0, fmax(0.0, ldexp(u, 32)));
    q.v = (uint32_t)fmin(4294967295.0, fmax(0.0, ldexp(v, 32)));
    q.radio = p->radio;
    q.flags = p->open ? SESF_OPEN : 0;
}

int map_session_each(int z, int64_t cx, int64_t cy, int hw, int hh, int radio, bool open, map_ses_fn fn, void *ctx)
{
    uint32_t u0, du, v0, dv;
    if (!s_ses || z < 0 || z > MFX_ZMAX || !mfx_range(cx, (int64_t)(hw + 1) << 8, z, &u0, &du) ||
        !mfx_range(cy, (int64_t)(hh + 1) << 8, z, &v0, &dv))
        return 0;
    int got = 0;
    for (const SesPt *q = s_ses + s_sesN; q-- > s_ses;) {
        if (q->u - u0 > du || q->v - v0 > dv) continue;   /* most of them, zoomed in: not in view */
        if (radio >= 0 && q->radio != radio) continue;
        if (open && !(q->radio == 0 && (q->flags & SESF_OPEN))) continue;
        fn(mfx_near(q->u, z, cx), mfx_near(q->v, z, cy), ctx);
        got++;
    }
    return got;
}

static int s_sesTest0 = -1, s_sesTestN;   /* the made-up ones (`mapfill`): from where, how many */
int map_session_test_fill(int n, uint32_t u, uint32_t v, uint32_t half)
{
    if (!ses_ready()) return 0;
    if (s_sesTest0 >= 0 && s_sesN == s_sesTest0 + s_sesTestN) s_sesN = s_sesTest0;   /* the last ones go */
    s_sesTest0 = -1;
    s_sesTestN = 0;
    if (n <= 0) return 0;
    s_sesTest0 = s_sesN;
    uint32_t r = 20261211u;
    auto next = [&r]() {
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        return r;
    };
    const uint64_t span = 2ull * half + 1;
    int k = 0;
    for (; k < n && s_sesN < SES_N; ++k) {
        const uint32_t a = next(), b = next(), c = next();
        const int64_t dv = (int64_t)(b % span) - half, y = (int64_t)v + dv;
        SesPt &q = s_ses[s_sesN++];
        q.u = u + (uint32_t)((int64_t)(a % span) - half);   /* round the world east-west */
        q.v = (uint32_t)(y < 0 ? 0 : y > 0xFFFFFFFFll ? 0xFFFFFFFFll : y);
        q.radio = c % 20 < 12 ? 0 : c % 20 < 19 ? 1 : 2;   /* Wi-Fi, BLE, Zigbee */
        q.flags = q.radio == 0 && (c >> 8) % 10 == 0 ? SESF_OPEN : 0;
    }
    s_sesTestN = k;
    return k;
}

void map_session_totals(uint32_t out[MPK_N]) { memcpy(out, s_tot, sizeof s_tot); }
int map_session_count(void) { return s_ses ? s_sesN : 0; }
bool map_session_pt(int i, uint32_t *u, uint32_t *v, uint8_t *radio, bool *open)
{
    if (!s_ses || i < 0 || i >= s_sesN) return false;
    const SesPt &q = s_ses[i];
    *u = q.u;
    *v = q.v;
    *radio = q.radio;
    *open = q.flags & SESF_OPEN;
    return true;
}

static MapPt *find(const char *addr)
{
    MapPt *old = nullptr;
    for (int i = 0; i < s_n; ++i) {
        if (!strcmp(s_pt[i].addr, addr)) return &s_pt[i];
        if (!old || (int32_t)(s_pt[i].last - old->last) < 0) old = &s_pt[i];
    }
    MapPt *p = s_n < PTS_N ? &s_pt[s_n++] : old;
    memset(p, 0, sizeof *p);
    strlcpy(p->addr, addr, sizeof p->addr);
    p->rssi = -128;
    p->sec = WS_UNKNOWN;
    p->first = millis();
    p->ses = -1;
    return p;
}

/* The fixes of the last few seconds, so a device is placed where the Recon
 * was when it was heard (the row's time), not where it is when the row is
 * read. Each is kept at the time it was taken (gpsFix's fixMs: a phone fix
 * back-dated by its age over Bluetooth), not when it arrived, so a late fix
 * does not place what was heard meanwhile a fix behind. */
#define HIST_N 16
static struct { uint32_t ms; double la, lo; float mps, crs; } s_h[HIST_N];   /* mps < 0: not measured */
static int s_hn, s_hat;

static bool histAdd(double la, double lo, uint32_t ms, float mps, float crs)
{
    int last = (s_hat + HIST_N - 1) % HIST_N;
    if (s_hn && (int32_t)(ms - s_h[last].ms) <= 0) return false;   /* the same fix, or one older than the newest */
    s_h[s_hat] = { ms, la, lo, mps, crs };
    s_hat = (s_hat + 1) % HIST_N;
    if (s_hn < HIST_N) s_hn++;
    return true;
}

/* Where we were at ms: between the two fixes around it; after the newest,
 * run on from it at the speed and course the GPS measured with it (up to 4 s:
 * at 15 m/s, pinning it to the fix put it up to 15 m behind us; *est says so,
 * and the next fix places it again between the two), else the nearest fix. */
#define RUN_ON_MS 4000
static bool posAt(uint32_t ms, double &la, double &lo, bool *est = nullptr)
{
    if (est) *est = false;
    if (!s_hn) return false;
    int newest = (s_hat + HIST_N - 1) % HIST_N;
    for (int k = 0; k < s_hn; ++k) {
        int i = (newest - k + HIST_N) % HIST_N;
        if ((int32_t)(ms - s_h[i].ms) >= 0) {
            if (k == 0) {
                la = s_h[i].la;
                lo = s_h[i].lo;
                if (est) *est = (int32_t)(ms - s_h[i].ms) > 0;
                if (s_h[i].mps >= 0.8f && s_h[i].crs >= 0) {
                    double t = fmin((double)(int32_t)(ms - s_h[i].ms), RUN_ON_MS) / 1000.0, d = s_h[i].mps * t;
                    double h = s_h[i].crs * M_PI / 180;
                    la += d * cos(h) / 111195.0;
                    lo += d * sin(h) / (111195.0 * cos(s_h[i].la * M_PI / 180));
                }
                return true;
            }
            int j = (i + 1) % HIST_N;                 /* the fix after it */
            double span = (double)(s_h[j].ms - s_h[i].ms), f = span > 0 ? (ms - s_h[i].ms) / span : 0;
            la = s_h[i].la + (s_h[j].la - s_h[i].la) * f;
            lo = s_h[i].lo + (s_h[j].lo - s_h[i].lo) * f;
            return true;
        }
    }
    int oldest = (newest - s_hn + 1 + HIST_N) % HIST_N;
    la = s_h[oldest].la;
    lo = s_h[oldest].lo;
    return true;
}

void map_points_service(void)
{
    double la, lo;
    float acc;
    uint32_t fixMs = 0;
    bool fix = gpsFix(la, lo, acc, nullptr, &fixMs);
    float mps = -1, crs = -1;
    if (fix && !gpsMotion(mps, crs)) mps = crs = -1;
    if (fix && histAdd(la, lo, fixMs, mps, crs) && s_pt)
        for (int i = 0; i < s_n; ++i) {   /* the ones run on from the last fix: now between two */
            MapPt *p = &s_pt[i];
            if (!p->posEst || (int32_t)(fixMs - p->posMs) < 0) continue;
            posAt(p->posMs, p->lat, p->lon, &p->posEst);
            ses_row(p);                       /* its place on the session's map too */
            s_ver++;
        }
    uint32_t seq = rb_live_seq(RBL_WD);
    if (seq == s_seq) return;
    int fresh = (int)(seq - s_seq), cnt = rb_live_count(RBL_WD);
    s_seq = seq;
    if (!s_pt) {
        s_pt = (MapPt *)heap_caps_calloc(PTS_N, sizeof(MapPt), MALLOC_CAP_SPIRAM);
        if (!s_pt) return;
    }
    if (fresh > cnt) fresh = cnt;
    static RbLiveRow r;
    for (int i = fresh - 1; i >= 0; --i) {
        if (!rb_live_get(RBL_WD, i, &r) || !r.src[0]) continue;
        MapPt *p = find(r.src);
        p->radio = r.kind == RBL_K_BLE ? 1 : r.kind == RBL_K_154 ? 2 : 0;
        if (r.name[0]) strlcpy(p->name, r.name, sizeof p->name);
        if (p->radio == 0 && r.pan <= WS_WPA23) p->sec = (uint8_t)r.pan;
        if (r.flags & RBL_F_OPEN) p->open = true;
        if (r.flags & RBL_F_PROT) p->open = false;
        if (r.ch) p->ch = r.ch;
        p->rssiNow = r.rssi;
        if (p->seen < 65535) p->seen++;
        double hla, hlo;
        bool est = false;
        bool placed;
        if (r.flags & RBL_F_MESH) {                   /* another node's: where it was, not where we are */
            placed = r.flags & RBL_F_POS;
            if (placed) {
                memcpy(&hla, r.raw, 8);
                memcpy(&hlo, r.raw + 8, 8);
            }
        } else {
            placed = fix && posAt(r.ms, hla, hlo, &est);
        }
        if (r.rssi >= p->rssi || (placed && !p->hasPos)) {   /* heard stronger here: it is nearer this spot */
            if (r.rssi > p->rssi) p->rssi = r.rssi;
            if (placed) {
                p->lat = hla;
                p->lon = hlo;
                p->posMs = r.ms;
                p->posEst = est;
                p->hasPos = true;
            }
        }
        p->last = r.ms;
        ses_row(p);
        s_ver++;
    }
}

void map_points_reset(void)
{
    s_n = 0;
    s_sesN = 0;
    s_sesTest0 = -1;
    s_sesTestN = 0;
    memset(s_tot, 0, sizeof s_tot);
    if (s_sesSeen) memset(s_sesSeen, 0, SES_BITS / 8);
    s_ver++;
    s_session = millis();
}

const MapPt *map_point_by(const char *addr)
{
    for (int i = 0; s_pt && i < s_n; ++i)
        if (!strcasecmp(s_pt[i].addr, addr)) return &s_pt[i];
    return nullptr;
}

uint32_t map_points_version(void) { return s_ver; }
uint32_t map_points_session_ms(void) { return s_session; }

const char *map_sec_name(uint8_t sec)
{
    static const char *const k[] = { "OPEN", "WEP", "WPA", "WPA2", "WPA3", "WPA2/3" };
    return sec <= WS_WPA23 ? k[sec] : "-";
}

int map_points_count(void) { return s_pt ? s_n : 0; }
const MapPt *map_point(int i) { return s_pt && i >= 0 && i < s_n ? &s_pt[i] : nullptr; }
