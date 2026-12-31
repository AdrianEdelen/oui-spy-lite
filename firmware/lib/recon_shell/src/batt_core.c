/**
 * batt_core.c - the Recon's battery as the display shows it (batt_core.h).
 */
#include "batt_core.h"

#include "ms_time.h"

#include <string.h>

/* a LiPo's resting voltage (LiCoO2, room temperature) to its charge: flat through the middle (30-50 %
 * in 65 mV), steep at the ends; 100 % a cell relaxed after a full charge, 0 where the Recon's
 * regulators give out under its load */
static const short s_lipo[][2] = { { 4170, 100 }, { 4110, 90 }, { 4030, 80 }, { 3955, 70 }, { 3880, 60 }, { 3835, 50 },
                                   { 3800, 40 },  { 3770, 30 }, { 3735, 20 }, { 3690, 10 }, { 3620, 5 },  { 3350, 0 } };
#define LIPO_N ((int)(sizeof(s_lipo) / sizeof(s_lipo[0])))

int batt_lipo_pct(int mv)
{
    if (mv >= s_lipo[0][0]) return 100;
    for (int i = 1; i < LIPO_N; ++i)
        if (mv >= s_lipo[i][0])
            return s_lipo[i][1] + (mv - s_lipo[i][0]) * (s_lipo[i - 1][1] - s_lipo[i][1]) / (s_lipo[i - 1][0] - s_lipo[i][0]);
    return 0;
}

/* ... in tenths of a %: the charge follows it at a cell's pace, not 1 % steps (each would take two
 * minutes at BATT_PCT_DOWN, the charge shown trailing the cell's by one). */
static float lipo_pctf(int mv)
{
    if (mv >= s_lipo[0][0]) return 100.0f;
    for (int i = 1; i < LIPO_N; ++i)
        if (mv >= s_lipo[i][0])
            return (float)s_lipo[i][1] + (float)(mv - s_lipo[i][0]) * (float)(s_lipo[i - 1][1] - s_lipo[i][1]) /
                                             (float)(s_lipo[i - 1][0] - s_lipo[i][0]);
    return 0.0f;
}

const char *batt_state_name(batt_state_t s)
{
    switch (s) {
    case BATT_DISCHARGING: return "battery";
    case BATT_CHARGING: return "charging";
    case BATT_FULL: return "full";
    case BATT_NO_CELL: return "no cell";
    default: return "unknown";
    }
}

const char *batt_ext_name(int why)
{
    switch (why) {
    case BATT_EXT_HOST_S3: return "usb host on the display";
    case BATT_EXT_HOST_C5: return "usb host on the c5";
    case BATT_EXT_STEP: return "charger (the reading stepped up)";
    case BATT_EXT_TREND: return "charger (the reading kept rising)";
    case BATT_EXT_CV: return "charger (the cell held at its top)";
    case BATT_EXT_NOCELL: return "usb (no cell to read)";
    case BATT_EXT_ASLEEP: return "charger or a computer asleep (no drop when its host went)";
    case BATT_EXT_FAST: return "usb power (the reading stepped up at once)";
    case BATT_EXT_RESUMED: return "usb power (as before the display restarted)";
    case BATT_EXT_STAYED: return "usb power (still in: the level came back after a drop)";
    default: return "";
    }
}

const char *batt_mode_name(int mode)
{
    return mode == BATT_FITTED ? "fitted" : mode == BATT_NONE ? "none" : "auto";
}

const char *batt_src_name(int src)
{
    return src == BATT_SRC_S3 ? "s3" : src == BATT_SRC_C5 ? "c5" : "";
}

void batt_init(batt_t *b, int mode, bool learned)
{
    memset(b, 0, sizeof(*b));
    b->mode = (uint8_t)(mode >= 0 && mode < BATT_MODES ? mode : BATT_AUTO);
    b->learned = learned;
    b->state = BATT_UNKNOWN;
    b->pct = -1;
    b->pctf = -1.0f;
}

void batt_set_mode(batt_t *b, int mode)
{
    if (mode < 0 || mode >= BATT_MODES) return;
    b->mode = (uint8_t)mode;
    if (mode == BATT_AUTO) b->learned = false;   /* learned again once seen */
    b->learned_now = false;
}

void batt_set_top(batt_t *b, int top3, int top5, int sure)
{
    b->top3 = (uint16_t)(top3 >= BATT_TOP_MIN_MV && top3 <= BATT_TOP_MAX_MV ? top3 : 0);
    b->top5 = (uint16_t)(top5 >= BATT_TOP_MIN_MV && top5 <= BATT_TOP_MAX_MV ? top5 : 0);
    b->top_sure = (uint8_t)((b->top3 ? sure & 1 : 0) | (b->top5 ? sure & 2 : 0));
    b->top_now = false;
}

static int load_ok(int mv) { return mv >= BATT_LOAD_MV && mv <= BATT_LOAD_MAX_MV ? mv : 0; }

void batt_set_load(batt_t *b, int load3, int load5)
{
    b->load3 = (uint8_t)load_ok(load3);
    b->load5 = (uint8_t)load_ok(load5);
    b->load_now = false;
}

/* The loads' share of the source in use's reading on the battery: learned, else BATT_LOAD_MV. */
static int load_of(const batt_t *b)
{
    int l = b->src == BATT_SRC_C5 ? b->load5 : b->load3;
    return l ? l : BATT_LOAD_MV;
}

/* A time to keep, never 0 (0: none). */
static uint32_t stamp(uint32_t now) { return now ? now : 1u; }

static int bits(unsigned v)
{
    int n = 0;
    for (; v; v &= v - 1) n++;
    return n;
}

static int med3(int a, int b, int c)
{
    if (a > b) { int t = a; a = b; b = t; }
    if (b > c) { int t = b; b = c; c = t; }
    if (a > b) { int t = a; a = b; b = t; }
    return b;
}

/* The median of up to 3 readings from hist[i] on (as many as there are). */
static int med_at(const batt_t *b, int i)
{
    int n = b->nhist - i;
    if (n <= 0) return 0;
    if (n == 1) return b->hist[i];
    if (n == 2) return (b->hist[i] + b->hist[i + 1]) / 2;
    return med3(b->hist[i], b->hist[i + 1], b->hist[i + 2]);
}

/* The level from the newest readings, across a change `since` ago: the 4 newest' mean when all are
 * clear of it and of a hold, a source, USB (BATT_MEAN_MS), else the median of 3. */
static int level_at(const batt_t *b, uint32_t now, uint32_t since)
{
    bool calm = b->nhist >= 4 && !b->held && now - since >= BATT_MEAN_MS && (!b->held_ms || now - b->held_ms >= BATT_MEAN_MS) &&
                now - b->src_ms >= BATT_MEAN_MS && now - b->ext_ms >= BATT_MEAN_MS;
    return calm ? (b->hist[0] + b->hist[1] + b->hist[2] + b->hist[3] + 2) / 4 : b->mv;
}

static void minutes_clear(batt_t *b)
{
    b->min_sum = 0;
    b->min_n = 0;
    b->min_t0 = 0;
    b->nminute = 0;
}

/* A load changed: the minutes start again once the cell has settled (a step inside a minute is no
 * trend, nor the creep back after a heavy load). */
static void cv_cut(batt_t *b);

static void settle(batt_t *b, uint32_t now)
{
    b->settle_until = stamp(now + BATT_SETTLE_MS);
    minutes_clear(b);
    cv_cut(b);
}

/* A load started or stopped, or the readings' source changed: no step judged across it either. */
static void quiet(batt_t *b, uint32_t now)
{
    b->quiet_until = stamp(now + BATT_QUIET_MS);
    b->step_n = 0;
    settle(b, now);
}

#define BATT_AHEAD_MAX 600000u                              /* the furthest ahead a wait is set (ms_time.h) */
static bool quiet_now(const batt_t *b, uint32_t now) { return ms_ahead(b->quiet_until, now, BATT_AHEAD_MAX); }
static bool settling(const batt_t *b, uint32_t now) { return ms_ahead(b->settle_until, now, BATT_AHEAD_MAX); }

/* ------------------------------------------------------------------ the top */
/* What the source in use reads at the chargers' 4.2 V (0: not learned). */
static int top_of(const batt_t *b) { return b->src == BATT_SRC_C5 ? b->top5 : b->top3; }

/* A level on the cell's own scale as this source reads it (the top learned: scaled to it). */
static int lvl(const batt_t *b, int mv)
{
    int t = top_of(b);
    return t ? (int)((int32_t)mv * t / BATT_TOP_TRUE_MV) : mv;
}

/* A reading of a source on the cell's own scale. */
static int cal_src(const batt_t *b, uint8_t src, int mv)
{
    int t = src == BATT_SRC_C5 ? b->top5 : src == BATT_SRC_S3 ? b->top3 : 0;
    return t && mv > 0 ? (int)((int32_t)mv * BATT_TOP_TRUE_MV / t) : mv;
}

/* ... of the source in use. */
static int cal_mv(const batt_t *b, int mv) { return cal_src(b, b->src, mv); }

/* The top's minutes start again (off USB, another source, no cell). */
static void cv_clear(batt_t *b)
{
    b->cvm_n = 0;
    b->cv_sum = 0;
    b->cv_cnt = 0;
    b->cv_t0 = 0;
    b->cv_cut = false;
    b->cv_cuts = 0;
    b->cv_flick = 0;
    b->cv_soft = 0;
}

/* A load known to come or go: the minute it is in is dropped (two levels in it), and the next starts
 * a stretch of its own unless it comes within BATT_CV_JOIN_MV of the one before (no step: the
 * display's port, the loads on USB). On the C5's port the S3 stays on the cell: its loads' current
 * through SW1 and the wiring steps its reading at the top. Only the first in a minute drops it, and
 * none once they come every minute (the FPV picture's frames, a transmitter keyed on and off): their
 * mean is the level then, and a minute that never ends is no top ever found. */
static void cv_cut(batt_t *b)
{
    bool again = b->cv_cuts || b->cv_flick >= 2;
    b->cv_cuts = 1;
    if (again) return;
    b->cv_sum = 0;
    b->cv_cnt = 0;
    b->cv_t0 = 0;
    if (b->cvm_n) b->cv_cut = true;
}

/* ------------------------------------------------------------------ the passes' levels */
/* The median of the passes pv[from .. from + n) (as many as there are), 0 none. */
static int ring_med(const batt_t *b, int from, int n)
{
    if (from >= b->pn || n <= 0) return 0;
    if (from + n > b->pn) n = b->pn - from;
    int v[BATT_RING];
    for (int i = 0; i < n; ++i) {
        int x = b->pv[from + i], j = i;
        for (; j > 0 && v[j - 1] > x; --j) v[j] = v[j - 1];
        v[j] = x;
    }
    return n & 1 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

/* Now: the newest BATT_NOW_N passes (a burst's dip in one or two of them is not it). */
static int lvl_now(const batt_t *b) { return ring_med(b, 0, BATT_NOW_N); }

/* Before: the passes 1.5 to 3.5 s back; with fewer, the older of them (4 at least). */
static int lvl_base(const batt_t *b)
{
    int hi = b->pn < 28 ? b->pn : 28, lo = hi - 8;
    if (lo > 12) lo = 12;
    if (lo < 4) lo = 4;
    return ring_med(b, lo, hi - lo);
}

/* The highest 4-pass median kept: the level before a drop. */
static int lvl_high(const batt_t *b)
{
    int m = 0;
    for (int i = 0; i + 4 <= b->pn; i += 4) {
        int x = ring_med(b, i, 4);
        if (x > m) m = x;
    }
    return m;
}

/* The passes start again (nothing held across a load, a hold's edge, a step judged). */
static void fast_restart(batt_t *b)
{
    b->pn = 0;
    b->pend = 0;
    b->ceil_mv = 0;
    b->away_n = b->back_n = 0;
    b->fawy = b->fbck = 0;
    b->fexc = 0;
    b->pjump_up = b->pjump_dn = 0;
    b->pbad = 0;
    b->edge_ref = 0;                                             /* (a told load: the level before a switch is no more) */
}

/* The passes since a step only (ref: the level before it, dir: its way, d: its size), so it is not
 * judged again and a step back is judged from where it went: the newest, back to the first two not
 * past half of it (BATT_WEAK_MV / 2 at least; a noisy board's passes before it stay out, a lone
 * one after it does not end them). */
static void fast_rebase(batt_t *b, int ref, int dir, int d)
{
    int half = d / 2 > BATT_WEAK_MV / 2 ? d / 2 : BATT_WEAK_MV / 2, k = 0, off = 0;
    while (k < b->pn && off < 2) {
        off = dir * (b->pv[k] - ref) >= half ? 0 : off + 1;
        ++k;
    }
    if (off) k -= off;
    b->pn = (uint8_t)k;
    b->pend = 0;
    b->ceil_mv = 0;
    b->away_n = b->back_n = 0;
    b->fawy = b->fbck = 0;
    b->fexc = 0;
    b->pjump_up = b->pjump_dn = 0;
    b->edge_ref = 0;
}

/* A hold's edge over: the passes kept from where the level settled (the newest, back to the first
 * that is not within tol of the level now: the C5's restart is behind them). */
static void fast_settled(batt_t *b, int tol)
{
    int lvl = ring_med(b, 0, BATT_NOW_N), k = 0, off = 0;
    while (k < b->pn && off < 2) {                               /* a lone pass off (a noisy sample set) is passed over */
        int dv = b->pv[k] - lvl;
        off = dv > tol || dv < -tol ? off + 1 : 0;
        ++k;
    }
    if (off) k -= off;
    b->pn = (uint8_t)k;
    b->pend = 0;
    b->ceil_mv = 0;
    b->away_n = b->back_n = 0;
    b->fawy = b->fbck = 0;
    b->fexc = 0;
}

/* A load told of: no pass taken for ms, then they start again. */
static void fast_quiet(batt_t *b, uint32_t now, uint32_t ms)
{
    uint32_t until = stamp(now + ms);
    if (!b->fq_until || (int32_t)(until - b->fq_until) > 0) b->fq_until = until;
    fast_restart(b);
}

/* The passes judge: they come, they are a cell's (not hunting) and agree with the C5's (its last
 * line did). */
static bool fast_live(const batt_t *b, uint32_t now)
{
    return b->pass_ms && now - b->pass_ms <= BATT_FAST_LIVE_MS && b->s3.n && !b->s3.hunting && !b->s3_off && !b->disagree;
}

static void ins(int *v, int n, int x)                           /* into v[0..n), kept in order */
{
    for (; n > 0 && v[n - 1] > x; --n) v[n] = v[n - 1];
    v[n] = x;
}

/* About the passes' sigma, from the third widest spread of their last BATT_NOISE_N good readings
 * (each about 2.3 sigma: twice the width between the 5th and the 12th of 16; the third of 8 a
 * little over, and steady: an odd reading or two passed over; the chargers hunting are no good
 * reading, so not this; fewer: as far up them). A jump stands out of it: a quiet board's mark is
 * the constant, a noisy one's more. */
static int pass_sigma(const batt_t *b)
{
    int n = b->noise_n, v[BATT_NOISE_N];
    for (int i = 0; i < n; ++i) ins(v, i, b->noise_v[i]);
    return n ? v[(n - 1) * 5 / 7] * 10 / 23 : 0;
}

/* A step held (weak) and one at once (fast, 2 passes): 3 and 3.75 sigma, the constants at least (a
 * board's noise in runs, an hour of it charging: under these no step; much over them it is slower). */
static int mark_weak(int sg) { return BATT_WEAK_MV > 3 * sg ? BATT_WEAK_MV : 3 * sg; }
static int mark_fast(int sg) { return BATT_FAST_MV > 15 * sg / 4 ? BATT_FAST_MV : 15 * sg / 4; }

/* ... until 4 readings say it (after a start), the more of that and what the newest 16 passes say
 * themselves (the median change from one to the next, about 0.95 sigma: a step, or a lone pass off,
 * is a change or two, passed over). A step stands out of it. */
static int step_sigma(const batt_t *b, int sg)
{
    int n = b->pn - 1 < 15 ? b->pn - 1 : 15;
    if (b->noise_n >= 4 || n < 6) return sg;
    int g[15];
    for (int i = 0; i < n; ++i) {
        int d = b->pv[i] - b->pv[i + 1];
        ins(g, i, d < 0 ? -d : d);
    }
    return g[n / 2] * 21 / 20 > sg ? g[n / 2] * 21 / 20 : sg;
}

/* ------------------------------------------------------------------ sources */
static void src_put(batt_src_t *s, uint32_t now, int mv, int spread, bool usb, bool robust)
{
    bool bad = spread >= BATT_HUNT_MV || mv < BATT_MIN_MV || mv > BATT_MAX_MV;
    int d = mv - s->prev_mv;
    if (d < 0) d = -d;
    bool told = s->told > 0;                                     /* across a change known of */
    if (s->told) s->told--;
    /* the jump before stayed (a step: a charger, a load) or came back (in and out): no hunting's */
    int back = mv - s->prev2_mv;
    if (back < 0) back = -back;
    bool returned = s->n >= 2 && back <= BATT_STAY_MV;
    if (returned || (s->n && d <= BATT_STAY_MV)) s->jumps &= (uint8_t)~1u;
    if (returned && !bad && !s->drop) s->moves &= (uint8_t)~1u;  /* a dip and back (a radio burst) */
    /* what counts towards hunting: jumps and moves on USB power (on the battery loads move the
     * cell's reading: no charger there to hunt) and not across a change known of; a bad reading on
     * USB power, and the S3's anywhere (its spread is its passes': no load or burst widens it, a
     * step only the one reading it is in) */
    bool count = usb && !told;
    bool bad_counts = usb || robust;
    bool jump = count && s->n && d >= BATT_JUMP_MV && !returned;
    /* unsteady: bad, or between good readings moved (and not back); calm: good and not moved, back
     * or not (hunting ends only on these) */
    bool moved = count && (bad || (s->n && d >= BATT_STEADY_MV && !returned && !s->drop));
    bool calm = !bad && s->n && (told || (d < BATT_STEADY_MV && !s->drop));
    bool shifted = count && !bad && s->n && !s->drop && d >= BATT_STEADY_MV;
    s->prev2_mv = s->prev_mv;
    s->ms = stamp(now);
    s->mv = mv;
    s->spread = spread;
    s->prev_mv = mv;
    s->drop = bad;
    s->bad = (uint8_t)((s->bad << 1) | (bad ? 1u : 0u));
    s->hbad = (uint8_t)((s->hbad << 1) | (bad && bad_counts ? 1u : 0u));
    s->jumps = (uint8_t)((s->jumps << 1) | (jump ? 1u : 0u));
    s->moves = (uint8_t)((s->moves << 1) | (moved ? 1u : 0u));
    s->shifts = (uint8_t)((s->shifts << 1) | (shifted ? 1u : 0u));
    s->calm = calm ? (uint8_t)(s->calm < 255 ? s->calm + 1 : 255) : 0;
    if (s->n < 255) s->n++;
    if (!bad) {                                                  /* eased: about a minute */
        s->ema = s->ema_n ? s->ema + ((int32_t)mv * 16 - s->ema) / 32 : (int32_t)mv * 16;
        if (s->ema_n < 255) s->ema_n++;
    }
    /* the chargers' own output, no cell: BATT_HUNT_OF of the last 4 readings bad (all of the first
     * ones), or BATT_JUMPS of the last 8 jumping, or BATT_MOVES of the last 6 unsteady; over once
     * BATT_CLEAN_N in a row are calm. A lone bad reading is a burst, not this */
    int k = s->n < 4 ? s->n : 4;
    int nbad = bits(s->hbad & ((1u << k) - 1u));
    bool first_bad = robust ? k >= 3 && nbad >= BATT_HUNT_OF : (k >= 3 ? nbad >= BATT_HUNT_OF : nbad == k);
    if (!bad_counts)
        s->hunting = false;
    else if (first_bad || bits(s->jumps) >= BATT_JUMPS ||
             bits(s->moves & 0x3fu) >= BATT_MOVES)
        s->hunting = true;
    else if (s->hunting && s->calm >= BATT_CLEAN_N)
        s->hunting = false;
}

static bool src_live(const batt_src_t *s, uint32_t now) { return s->ms && now - s->ms <= BATT_SRC_MS; }

/* A pad can hunt (the chargers' own output, no cell) only on USB power: taken to be on it, a host
 * on either chip, or nothing known yet. On the battery its readings are the cell's. */
static bool may_hunt(const batt_t *b)
{
    return b->ext || b->host_s3 || b->host_c5 || b->state == BATT_UNKNOWN || b->state == BATT_NO_CELL;
}

static bool src_hunting(const batt_src_t *s) { return s->hunting; }

/* The C5's pad hunts only with SW1 off, and then the S3's does too (the display's switch alone
 * leaves the C5's on the cell): while the C5's hunt, the S3's do once BATT_CROSS_N of its last 6
 * are unsteady or moved, back or not (the chargers' levels may come near one before; a cell's
 * readings move so 2 at most). On USB power only, and not while the C5's readings are
 * BATT_ABSURD_MV wide (an old C5 image's: its divider soft-starting, whatever the cell does). */
static void cross_hunt(batt_t *b)
{
    if (!may_hunt(b) || b->c5.spread >= BATT_ABSURD_MV) return;
    if (b->c5.hunting && !b->s3.hunting && bits((b->s3.moves | b->s3.shifts) & 0x3fu) >= BATT_CROSS_N) {
        b->s3.hunting = true;
        b->s3.calm = 0;
    }
}

/* A change known of: the next 2 readings of each source count no jump towards hunting (a lone bad
 * spread across it is dropped as any is). */
static void told(batt_t *b)
{
    b->s3.told = 2;
    b->c5.told = 2;
}

/* Clean for a while: 4 good readings in a row, none jumping. */
static bool src_clean(const batt_src_t *s) { return !s->hunting && s->n >= 4 && !(s->bad & 15u) && !(s->jumps & 15u); }

static batt_src_t *src_of(batt_t *b, uint8_t src) { return src == BATT_SRC_S3 ? &b->s3 : src == BATT_SRC_C5 ? &b->c5 : 0; }

/* Whose readings: the S3's while it is a cell's and has not disagreed (back from the C5's only once
 * clean a while), the C5's when not, else whichever is heard (its hunting says no cell). */
static uint8_t pick(const batt_t *b, uint32_t now)
{
    bool s3 = src_live(&b->s3, now) && !b->s3_off, c5 = src_live(&b->c5, now);
    bool c5ok = c5 && !src_hunting(&b->c5);
    /* the S3's while a cell's; back from the C5's only once clean a while, unless the C5's hunt
     * (an old image's readings: low and over 2 V wide whatever the cell does) */
    if (s3 && !src_hunting(&b->s3) && (b->src != BATT_SRC_C5 || !c5ok || src_clean(&b->s3))) return BATT_SRC_S3;
    /* a start, none of the S3's readings yet: while its passes come, its first is waited for (2 s
     * at most: the C5's good readings would give way to it within seconds, a step in the charge
     * shown); and BATT_WAIT_MS from the first reading heard, the C5's hunting says nothing yet */
    bool start = b->src == BATT_SRC_NONE && !b->s3.n && !b->s3_off;
    if (start && b->pass_ms && now - b->pass_ms <= BATT_FAST_LIVE_MS) return BATT_SRC_NONE;
    if (c5ok) return BATT_SRC_C5;
    if (s3 && b->src != BATT_SRC_C5) return BATT_SRC_S3;
    if (start && b->heard_ms && now - b->heard_ms <= BATT_WAIT_MS) return BATT_SRC_NONE;
    if (c5) return BATT_SRC_C5;
    if (s3) return BATT_SRC_S3;
    return b->src;
}

/* ------------------------------------------------------------------ external power */
static bool is_host_why(uint8_t why) { return why == BATT_EXT_HOST_S3 || why == BATT_EXT_HOST_C5; }

/* Charging: the charger's own lift in the reading now (the step it made less the loads' share a
 * port takes off the cell, which stays while it is in), fading from the top over BATT_FULL_MS as
 * the current tapers. Not seen: BATT_LIFT_MV less BATT_LOAD_MV. */
static int lift_of(const batt_t *b, uint32_t now, int load)
{
    int off = b->offset_seen ? b->offset_mv - load : BATT_LIFT_MV - BATT_LOAD_MV;
    if (off <= 0) return 0;
    if (b->full_since) {
        uint32_t in = now - b->full_since;
        off = in >= BATT_FULL_MS ? 0 : (int)((int64_t)off * (int64_t)(BATT_FULL_MS - in) / (int64_t)BATT_FULL_MS);
    }
    return off;
}

/* A source's readings eased (about a minute of them), as they were before its newest one when
 * that one is far under them (a pull's drop in it already). */
static int ema_pre(const batt_src_t *s)
{
    int32_t e = s->ema;
    if (!s->drop && s->mv * 16 < e - BATT_LOAD_MV * 8) e = (32 * e - 16 * (int32_t)s->mv) / 31;
    return (int)(e / 16);
}

static void set_ext(batt_t *b, bool on, uint8_t why, uint32_t now)
{
    if (on && why != BATT_EXT_NOCELL) b->run_ext = true;
    if (b->ext == on) {
        if (on) b->ext_why = why;
        return;
    }
    b->pull_ms = 0;
    b->pull_ref = 0;
    b->pull_clean = false;
    b->ls_learn = false;
    const batt_src_t *m = src_of(b, b->src), *o = src_of(b, b->src == BATT_SRC_C5 ? BATT_SRC_S3 : BATT_SRC_C5);
    /* pulled at full, its level known well: BATT_FULL_MS at the top (the reading flat there), the
     * chargers seen finished (their lift gone from it) or BATT_DONE_MS on, a host or the passes
     * saying it at once, not from the C5's port (the S3's loads were on the cell there already: its
     * step is the C5's share only), no hold; its level just before, eased (a minute of readings,
     * the newest out of it if the drop is in it already) */
    bool clean = !on && b->state == BATT_FULL && b->full_since && now - b->full_since >= BATT_FULL_MS &&
                 (b->chg_done || now - b->full_since >= BATT_DONE_MS) && m && m->ema_n >= 32 &&
                 b->nhist >= 2 && !b->held && b->ext_why != BATT_EXT_HOST_C5 && (is_host_why(b->ext_why) || fast_live(b, now));
    if (!on && b->src != BATT_SRC_NONE && b->nhist >= 2 && !b->held && b->ext_why != BATT_EXT_HOST_C5 &&
        (b->state == BATT_FULL || b->state == BATT_CHARGING)) {
        /* pulled (not from the C5's port): the level the cell will read on the battery, the told
         * loads aside, is the level just before (else the readings may have the drop already when
         * they said it: the higher of now and 3 back) less the charger's lift and the loads' share.
         * A told load on now, or told of within BATT_PULL_MS: its step taken from it (the readings
         * there still the charger's) */
        int a = med_at(b, 0), c = b->nhist > 3 ? med_at(b, 3) : a, load = load_of(b);
        int pre = clean ? ema_pre(m) : a > c ? a : c;
        int ref = cal_mv(b, pre) - load - (b->state == BATT_FULL ? 0 : lift_of(b, now, load));
        b->pull_ref = (int16_t)ref;
        b->pull_clean = clean;
        if (b->lmask & BATT_LS_BITS) {
            b->ls_ref = (int16_t)ref;
            b->ls_src = b->src;
            b->ls_t0 = stamp(now);
            b->ls_ms = b->ls_t0;
            /* (the level before has the share of those on the cell on USB in it: only with none of
             * them is what the steps leave over the loads' share's error) */
            b->ls_learn = clean && !(b->lmask & BATT_LS_BITS & ~BATT_LS_VBUS_BITS);
        }
    }
    if (clean && !(b->lmask & BATT_LS_BITS)) {
        /* the S3 telling of no load: each source's level just before, for the loads' share (the
         * other's when it is heard, not hunting) */
        int16_t mine = (int16_t)ema_pre(m), other = 0;
        if (o && o->ema_n >= 32 && src_live(o, now) && !src_hunting(o)) other = (int16_t)ema_pre(o);
        b->pull_ms = stamp(now);
        b->pull_src = b->src;
        b->pull3 = b->src == BATT_SRC_C5 ? other : mine;
        b->pull5 = b->src == BATT_SRC_C5 ? mine : other;
    }
    b->ext = on;
    b->ext_why = on ? why : BATT_EXT_NONE;
    b->ext_ms = stamp(now);
    b->ext_n = 0;
    b->full_since = 0;
    b->chg_done = false;
    b->gone_ms = 0;
    b->gone_ref = 0;
    b->offset_mv = 0;
    b->offset_seen = false;
    b->rise_since = 0;
    b->sag_mv = 0;
    if (on) {
        /* the reading before the charger's lift: only with readings on the battery before it */
        bool before = b->state == BATT_DISCHARGING && b->nhist >= 3;
        b->ext_base_mv = before ? (b->nhist > 3 ? med_at(b, 3) : b->mv) : 0;
        b->offset_seen = b->ext_base_mv > 0;
        b->peak_mv = b->mv;
    }
    minutes_clear(b);                                           /* a trend is read within one state */
    cv_clear(b);
}

/* The minutes falling: BATT_TREND_N of them each by 1 mV or more, mv in all. */
static bool falling(const batt_t *b, int mv)
{
    if (b->nminute < BATT_TREND_N + 1) return false;
    for (int i = 0; i < BATT_TREND_N; ++i)
        if (b->minute[i] - b->minute[i + 1] > -1) return false;
    return b->minute[0] - b->minute[BATT_TREND_N] <= -mv;
}

/* +1: a charger's rise (BATT_TREND_N minutes each BATT_TREND_STEP_MV up and BATT_TREND_MV in all,
 * the newest at least half the most: steady, where a cell creeping back after a load slows; or
 * BATT_SLOW_N none falling over 1 mV, BATT_SLOW_HALF_MV in the last half and BATT_SLOW_MV in all,
 * no minute over a third of it: spread out, where a load's step is in one or two);
 * -1: BATT_TREND_N minutes each falling by 1 mV or more, BATT_FALL_MV in all. */
static int trend(const batt_t *b)
{
    const int *m = b->minute;
    if (b->nminute >= BATT_TREND_N + 1) {
        bool up = true;
        int most = 0;
        for (int i = 0; i < BATT_TREND_N; ++i) {
            int d = m[i] - m[i + 1];
            if (d < BATT_TREND_STEP_MV) up = false;
            if (d > most) most = d;
        }
        int all = m[0] - m[BATT_TREND_N];
        if (up && all >= BATT_TREND_MV && 2 * (m[0] - m[1]) >= most) return 1;
        if (falling(b, BATT_FALL_MV)) return -1;
    }
    if (b->nminute >= BATT_SLOW_N + 1) {
        bool rising = true;
        int most = 0;
        for (int i = 0; i < BATT_SLOW_N; ++i) {
            int d = m[i] - m[i + 1];
            if (d < -1) rising = false;
            if (d > most) most = d;
        }
        int all = m[0] - m[BATT_SLOW_N];
        if (rising && m[0] - m[BATT_SLOW_N / 2] >= BATT_SLOW_HALF_MV && all >= BATT_SLOW_MV && 3 * most <= all) return 1;
    }
    return 0;
}

/* A good reading on USB into the top's minute; true as a minute is done. */
static bool cv_put(batt_t *b, uint32_t now, int mv)
{
    if (!b->cv_t0) b->cv_t0 = stamp(now);
    b->cv_sum += mv;
    b->cv_cnt++;
    if (now - b->cv_t0 < 60000u) return false;
    int m = (int)(b->cv_sum / (int32_t)b->cv_cnt);
    bool fresh = !b->cvm_n;                                      /* the first minute of a stretch */
    if (b->cv_cut) {                                             /* the first minute after a load came or went */
        int d = m - b->cvm[0];
        if (d > BATT_CV_JOIN_MV || d < -BATT_CV_JOIN_MV) {
            b->cv_seg++;
            fresh = true;
        }
        b->cv_cut = false;
    }
    memmove(b->cvm + 1, b->cvm, sizeof(b->cvm[0]) * (BATT_CV_RING - 1));
    memmove(b->cvs + 1, b->cvs, sizeof(b->cvs[0]) * (BATT_CV_RING - 1));
    b->cvm[0] = (int16_t)m;
    b->cvs[0] = b->cv_seg;
    if (b->cvm_n < BATT_CV_RING) b->cvm_n++;
    if (fresh || m < b->cv_min) b->cv_min = (int16_t)m;
    b->cv_sum = 0;
    b->cv_cnt = 0;
    b->cv_t0 = stamp(now);
    b->cv_flick = b->cv_cuts ? (uint8_t)(b->cv_flick < 255 ? b->cv_flick + 1 : 255) : 0;
    b->cv_cuts = 0;
    return true;
}

/* The newest n minutes' rise, mV a minute: a least-squares line through each stretch
 * between loads coming or going, one slope for them all (a step between two is no rise); *ok false
 * when they say too little (stretches too short). */
static float cv_slope(const batt_t *b, int n, bool *ok)
{
    float sxy = 0.0f, sxx = 0.0f;
    for (int i = 0; i < n;) {
        int j = i;
        while (j < n && b->cvs[j] == b->cvs[i]) j++;
        float mx = 0.0f, mm = 0.0f;
        for (int k = i; k < j; ++k) {
            mx += (float)-k;                                     /* minutes, newest last */
            mm += (float)b->cvm[k];
        }
        mx /= (float)(j - i);
        mm /= (float)(j - i);
        for (int k = i; k < j; ++k) {
            float dx = (float)-k - mx;
            sxy += dx * ((float)b->cvm[k] - mm);
            sxx += dx * dx;
        }
        i = j;
    }
    *ok = sxx >= BATT_CV_SXX;
    return *ok ? sxy / sxx : 0.0f;
}

/* The newest n minutes level: rising rise_x10 / 10 mV a minute at most, falling no faster than
 * BATT_CV_DROP_MV (as cv_level). */
static bool cv_flat(const batt_t *b, int n, int rise_x10)
{
    bool ok = false;
    float r = n <= b->cvm_n ? cv_slope(b, n, &ok) : 0.0f;
    return ok && r * 10.0f <= (float)rise_x10 && r >= -(float)BATT_CV_DROP_MV;
}

/* The chargers holding the cell at their top: the newest BATT_CV_N minutes level, or 15 or 20 (cv_slope:
 * rise_x10 / 10 mV a minute at most, finer than a charge going in at 0.1 C there; a fall no faster
 * than BATT_CV_DROP_MV, a cell relaxing as the chargers finish): the newest 10's median, else 0.
 * *hold: steady (within 1 mV a minute either way), not relaxing: a level to learn. */
static int cv_level(const batt_t *b, int rise_x10, bool *hold)
{
    *hold = false;
    for (int n = BATT_CV_N; n <= BATT_CV_RING && n <= b->cvm_n; n += 5) {   /* the newest 10, 15, 20 */
        bool ok;
        float r = cv_slope(b, n, &ok);
        if (!ok || r * 10.0f > (float)rise_x10 || r < -(float)BATT_CV_DROP_MV) continue;
        *hold = r >= -1.0f && r <= 1.0f;
        int v[BATT_CV_N];
        for (int i = 0; i < BATT_CV_N; ++i) ins(v, i, b->cvm[i]);
        return v[BATT_CV_N / 2];
    }
    return 0;
}

/* A top seen (sure: at the chargers' own; else a cell resting full, BATT_TOP_REST_MV): learned the
 * first time, or a sure one in place of one that was not; else one of a kind moves it half way to
 * it, and a resting one never moves a sure one. Only in BATT_TOP_MIN_MV .. BATT_TOP_MAX_MV. */
static void top_learn(batt_t *b, uint8_t src, int level, bool sure)
{
    if (level < BATT_TOP_MIN_MV || level > BATT_TOP_MAX_MV || src == BATT_SRC_NONE) return;
    uint8_t bit = src == BATT_SRC_C5 ? 2u : 1u;
    uint16_t *t = bit == 2u ? &b->top5 : &b->top3;
    bool was = (b->top_sure & bit) != 0;
    int at = sure ? level : (int)((int32_t)level * BATT_TOP_TRUE_MV / BATT_TOP_REST_MV);
    int n;
    if (!*t || (sure && !was)) n = at;
    else if (sure == was) n = (*t + at + 1) / 2;
    else return;
    if (n < BATT_TOP_MIN_MV || n > BATT_TOP_MAX_MV) return;
    if (n != *t || (sure && !was)) {
        *t = (uint16_t)n;
        if (sure) b->top_sure |= bit;
        b->top_now = true;
    }
}

/* A level near the top learned: within the loads' share of it (BATT_CV_NEAR_MV at least), 1; further
 * under it, BATT_CV_FAR_MV at most, 2 (level all of BATT_CV_RING minutes, the charge BATT_CV_FAR_PCT
 * or more, for that); none learned: BATT_CV_GATE_MV or more, 1; else 0. */
static int top_near(const batt_t *b, int level)
{
    int top = top_of(b);
    if (!top) return level >= BATT_CV_GATE_MV ? 1 : 0;
    int near = (int)((int32_t)(load_of(b) + BATT_CV_SHARE_MV) * top / BATT_TOP_TRUE_MV);
    if (near < BATT_CV_NEAR_MV) near = BATT_CV_NEAR_MV;
    return level >= top - near ? 1 : level >= top - BATT_CV_FAR_MV ? 2 : 0;
}

/* The knee: the newest BATT_CV_KNEE_N minutes level (BATT_CV_KNEE_FLAT_MV up at most, one more
 * apart), and BATT_CV_KNEE_N before them, up to BATT_CV_KNEE_N - 1 earlier still (the minute the
 * chargers turned in, and a few tries at it), rising BATT_CV_KNEE_MV or more (their CC); all one
 * stretch. */
static bool cv_knee(const batt_t *b)
{
    const int k = BATT_CV_KNEE_N;
    if (b->cvm_n < 2 * k + 1) return false;
    int lo = b->cvm[0], hi = b->cvm[0];
    for (int i = 1; i < k; ++i) {
        if (b->cvs[i] != b->cvs[0]) return false;
        if (b->cvm[i] < lo) lo = b->cvm[i];
        if (b->cvm[i] > hi) hi = b->cvm[i];
    }
    if (hi - lo > BATT_CV_KNEE_FLAT_MV + 1 || b->cvm[0] - b->cvm[k - 1] > BATT_CV_KNEE_FLAT_MV) return false;
    for (int j = k; j < 2 * k && j + k < b->cvm_n; ++j) {
        bool one = true;
        for (int i = k; i <= j + k && one; ++i) one = b->cvs[i] == b->cvs[0];
        if (!one) return false;
        if (b->cvm[j] - b->cvm[j + k] >= BATT_CV_KNEE_MV) return true;
    }
    return false;
}

/* At the top on USB: the chargers finished (their last current's lift gone, the cell relaxing): the
 * newest BATT_DONE_N minutes in one stretch (no load's step between), each BATT_DONE_MV or more under
 * its highest. Till then a pull's step has their lift in it: no loads' share from it. */
static void done_minute(batt_t *b)
{
    if (b->chg_done || b->cvm_n <= BATT_DONE_N) return;
    int hi = b->cvm[0];
    for (int i = 1; i < b->cvm_n && b->cvs[i] == b->cvs[0]; ++i)
        if (b->cvm[i] > hi) hi = b->cvm[i];
    for (int i = 0; i < BATT_DONE_N; ++i)
        if (b->cvs[i] != b->cvs[0] || b->cvm[i] > hi - BATT_DONE_MV) return;
    b->chg_done = true;
}

/* A minute done on USB. At the top (full_since): until it is full, the minutes rising faster than
 * BATT_CV_RERISE_X10 say a charge still going in (it was none); full, BATT_FULL_LOSE_N minutes in a
 * row BATT_FULL_LOSE_MV under it say a port not keeping up. Else the top's rule: its median
 * BATT_CV_GATE_MV or more with no top learned; within the loads' share of the one learned
 * (BATT_CV_NEAR_MV at least); or further under it, BATT_CV_FAR_MV at most, level all its
 * BATT_CV_RING minutes with the charge BATT_CV_FAR_PCT or more. */
static void top_minute(batt_t *b, uint32_t now)
{
    if (b->full_since) {
        done_minute(b);
        if (now - b->full_since < BATT_FULL_MS) {
            bool ok;
            float r = b->cvm_n >= BATT_CV_N ? cv_slope(b, BATT_CV_N, &ok) : 0.0f;
            if (b->cvm_n >= BATT_CV_N && ok && r * 10.0f > (float)BATT_CV_RERISE_X10) {
                b->full_since = 0;
                b->chg_done = false;
            }
            return;
        }
        int under = 0;
        for (int i = 0; i < BATT_FULL_LOSE_N && i < b->cvm_n; ++i)
            if (b->cvm[i] <= b->full_mv - BATT_FULL_LOSE_MV) under++;
        if (under >= BATT_FULL_LOSE_N) {
            b->full_since = 0;
            b->chg_done = false;
        }
        return;
    }
    /* the knee: the charge starts its rise from it; the minutes rising at its pace again: none */
    if (b->cv_soft && b->cvm_n > BATT_CV_KNEE_N && b->cvm[0] - b->cvm[BATT_CV_KNEE_N] >= BATT_CV_UNKNEE_MV)
        b->cv_soft = 0;
    else if (!b->cv_soft && cv_knee(b) && top_near(b, b->cvm[0]) == 1 &&
             b->pctf >= lipo_pctf(b->ocv_mv) - BATT_CV_KNEE_LAG) {   /* (the charge shown caught up) */
        b->cv_soft = stamp(now);
        b->soft_p0 = b->pctf;
    }
    bool hold;
    int rise = b->cv_soft ? BATT_CV_KNEE_RISE_X10 : BATT_CV_RISE_X10;      /* (a weak port's slow charge shows no knee) */
    int level = cv_level(b, rise, &hold), near = level ? top_near(b, level) : 0;
    if (!near || (near == 2 && (b->pctf < (float)BATT_CV_FAR_PCT || !cv_flat(b, BATT_CV_RING, rise)))) return;
    bool knee = b->cv_soft && now - b->cv_soft <= BATT_CV_KNEE_MS;
    /* from the knee, when it was just before; else from as long ago as the rule's minutes say level,
     * BATT_CV_BACK_MS at most, and no further than leaves the charge shown twice the time it needs
     * to rise to 100 % at BATT_PCT_UP a minute (it trails its target: full with no jump) */
    uint32_t back = 0;
    if (!knee && b->pctf >= 0.0f) {
        float room = (float)BATT_FULL_MS - 2.0f * (100.0f - b->pctf) * 60000.0f / BATT_PCT_UP;
        back = room <= 0.0f ? 0 : room >= (float)BATT_CV_BACK_MS ? BATT_CV_BACK_MS : (uint32_t)room;
        if (back >= now) back = 0;
    }
    b->full_since = knee ? b->cv_soft : stamp(now - back);
    b->full_mv = level;
    b->full_p0 = knee ? b->soft_p0 : b->pctf;
    b->cv_soft = 0;
    b->full_learn = hold;
    b->full_rose = b->cv_min <= level - BATT_CV_ROSE_MV;
}

/* Full: the top it reached learned (held steady there as it was found; on the C5's port alone not
 * over one seen), only if it rose no more than BATT_TOP_HOLD_X100 through all of its minutes at the
 * top: the chargers' own level holds there (or falls: the cell relaxing as they finish, or on the
 * C5's port run down by the S3); a weak port's
 * slow charge still rises, and its level is no top (the % is full all the same). The other source's
 * too, at the same cell: the level times the two sources' eased readings' ratio, when it is heard,
 * a minute of good readings in, not hunting and agreeing. */
static void top_full(batt_t *b, uint32_t now)
{
    if (!b->full_learn) return;
    b->full_learn = false;
    /* the C5's port alone: the S3's loads on the cell there, its level under the chargers' 4.2 V by
     * their share (45 mV on EC2BD0); over a top seen, none (the share a pull on the display's port
     * learns reckons with that port's top: moved half way down, the cell read 3 % high after) */
    if (b->host_c5 && !b->host_s3 && (b->top_sure & (b->src == BATT_SRC_C5 ? 2u : 1u))) return;
    bool ok = false;
    float r = b->cvm_n >= BATT_CV_RING ? cv_slope(b, BATT_CV_RING, &ok) : 0.0f;
    if (!ok || r * 100.0f > (float)BATT_TOP_HOLD_X100) return;
    top_learn(b, b->src, b->full_mv, b->full_rose);
    const batt_src_t *s = src_of(b, b->src), *o = src_of(b, b->src == BATT_SRC_C5 ? BATT_SRC_S3 : BATT_SRC_C5);
    if (!s || !o || s->ema_n < 32 || o->ema_n < 32 || !src_live(o, now) || src_hunting(o) || o->drop) return;
    int32_t d = (o->ema - s->ema) / 16;
    if (d >= BATT_AGREE_MV || d <= -BATT_AGREE_MV || s->ema <= 0) return;
    top_learn(b, b->src == BATT_SRC_C5 ? BATT_SRC_S3 : BATT_SRC_C5, (int)((int64_t)b->full_mv * o->ema / s->ema), b->full_rose);
}

/* A charger found by its rise. With none judged before in this run, and BATT_START_MS from its first
 * reading at most, it was in from the start (a cold start on a wall charger: a flat cell revived):
 * its lift in every reading, none before it to take it from (the guess, as for a boot on a host),
 * and the charge shown, taken with the lift in it, taken again from the estimate */
static void trend_on(batt_t *b, uint32_t now)
{
    bool start = !b->run_ext && b->first_ms && now - b->first_ms <= BATT_START_MS;
    set_ext(b, true, BATT_EXT_TREND, now);
    if (!start) return;
    b->ext_base_mv = 0;
    b->offset_seen = false;
    b->pct_seed = BATT_SEED_N;
}

/* With no host: a charger coming (a step up, a rise, the cell held at its top) or going (a drop,
 * well under its highest, a fall). */
static void judge(batt_t *b, uint32_t now)
{
    /* the readings still catching up with a plug or a pull the passes judged (the charge holds as
     * long): their median has readings from before it, so its peak and its fall say nothing yet */
    if (b->pct_hold) return;
    if (!b->first_done && b->first_ms && now - b->first_ms >= BATT_CV_FIRST_MS) {
        b->first_done = true;
        if (!b->ext && b->first_lo >= lvl(b, BATT_CV_MV)) {
            set_ext(b, true, BATT_EXT_CV, now);
            return;
        }
    }
    int d = b->step_n >= BATT_HIST && b->nhist >= BATT_HIST ? med_at(b, 0) - med_at(b, 3) : 0;
    int tr = trend(b);
    if (fast_live(b, now)) {
        /* the passes judge a step in or out (fast_pass): here the minutes' rise; a jolt starts them
         * again; their fall and the peak only off the top (a charger that has finished lets the cell
         * relax there, falling for many minutes; a pull shows as a step) */
        if (!b->ext) {
            if (d >= BATT_JOLT_MV || d <= -BATT_JOLT_MV) settle(b, now);
            else if (tr > 0) trend_on(b, now);
            return;
        }
        if (b->mv > b->peak_mv) b->peak_mv = b->mv;
        if (b->ext_why == BATT_EXT_CV) {                         /* no step said it: a charger holds the top */
            if (falling(b, BATT_CV_FALL_MV) || b->mv <= b->peak_mv - BATT_PEAK_MV) set_ext(b, false, BATT_EXT_NONE, now);
        } else if (b->mv < lvl(b, BATT_TOP_MV) ? b->mv <= b->peak_mv - BATT_PEAK_MV || tr < 0 : b->mv <= b->peak_mv - BATT_PEAK_TOP_MV) {
            set_ext(b, false, BATT_EXT_NONE, now);
        }
        return;
    }
    if (!b->ext) {
        if (b->sag_mv && now - b->sag_ms >= BATT_SAG_MS) b->sag_mv = 0;
        if (d <= -BATT_DROP_MV) {
            /* a load came, not told of: the reading before it, so its going is no charger (not the
             * charger's own going: a history from before it, or a reading only a charger holds) */
            int was = med_at(b, 3);
            if (b->ext_n >= BATT_HIST && was < lvl(b, BATT_SAG_TOP_MV)) {
                if (!b->sag_mv) b->sag_ms = stamp(now);
                if (was > b->sag_mv) b->sag_mv = was;
            }
        } else if (d >= BATT_STEP_MV) {
            if (b->sag_mv && b->mv <= b->sag_mv + BATT_SAG_OVER_MV) {
                b->sag_mv = 0;                                   /* back where it was: that load gone */
                quiet(b, now);
                return;
            }
            set_ext(b, true, BATT_EXT_STEP, now);
            b->ext_base_mv = med_at(b, 3);
            b->offset_mv = d > 150 ? 150 : d;
            b->offset_seen = true;
            b->why_step = d;
            return;
        } else if (b->sag_mv && b->mv >= b->sag_mv - BATT_SAG_OVER_MV) {
            b->sag_mv = 0;                                       /* back slowly: that load gone */
        }
        if (d >= BATT_JOLT_MV || d <= -BATT_JOLT_MV) {
            /* sudden, so a load's (a charger's rise is slow, its step is above): its minutes are no
             * trend; steps are still judged (a step coming in over two readings passes here first) */
            settle(b, now);
            return;
        }
        if (tr > 0) trend_on(b, now);
        return;
    }
    if (b->mv > b->peak_mv) b->peak_mv = b->mv;
    if (d <= -BATT_DROP_MV) b->why_step = d;
    if (d <= -BATT_DROP_MV || b->mv <= b->peak_mv - BATT_PEAK_MV || tr < 0) set_ext(b, false, BATT_EXT_NONE, now);
}

/* ------------------------------------------------------------------ the loads' share */
/* Pulled at full: BATT_PULL_MS after (the source in use's 4 newest readings, the other's 3, all
 * after it), each source's level then under its level just before, on its own cell's scale, is its
 * loads' share on the battery (the lift gone at full; a port's share of the loads was on the cell
 * before as after). Under BATT_LOAD_MV: not taken. Not across a told load, a hold, another source,
 * USB again. */
/* A loads' share seen (d, mV, on the source's own cell's scale): learned the first time, each after
 * moving it half way; under BATT_LOAD_MV not taken, BATT_LOAD_MAX_MV at most. */
static void load_put(batt_t *b, uint8_t src, int d)
{
    if (d < BATT_LOAD_MV || src == BATT_SRC_NONE) return;
    if (d > BATT_LOAD_MAX_MV) d = BATT_LOAD_MAX_MV;
    uint8_t *l = src == BATT_SRC_C5 ? &b->load5 : &b->load3;
    int n = *l ? (*l + d + 1) / 2 : d;
    if (n != *l) {
        *l = (uint8_t)n;
        b->load_now = true;
    }
}

static void pull_learn(batt_t *b, uint32_t now)
{
    if (!b->pull_ms) return;
    uint32_t in = now - b->pull_ms;
    if (b->ext || b->src != b->pull_src || b->ls_ms || (b->lmask & BATT_LS_BITS) || b->held || in > BATT_PULL_END_MS) {
        b->pull_ms = 0;
        return;
    }
    if (in < BATT_PULL_MS) return;
    uint32_t at = b->pull_ms;
    b->pull_ms = 0;
    for (int k = 0; k < 2; ++k) {
        uint8_t src = k ? BATT_SRC_C5 : BATT_SRC_S3;
        int pre = k ? b->pull5 : b->pull3, after = 0;
        const batt_src_t *x = src_of(b, src);
        if (!pre || !x || !src_live(x, now)) continue;
        if (src == b->src) after = level_at(b, now, at);                                              /* its 4 newest, all after */
        else if (x->n >= 3 && !src_hunting(x) && !x->drop) after = med3(x->mv, x->prev_mv, x->prev2_mv);              /* its newest three */
        if (!after) continue;
        load_put(b, src, cal_src(b, src, pre) - cal_src(b, src, after));
    }
}

/* A change of the told loads: its step taken once BATT_LS_MS has passed since the last of it and
 * the C5 is not switching (its hold, the hold's edge), BATT_LS_MAX_MS at most from the first; the
 * told loads' step takes it. None told of now: 0 again (the loads the share was learned with). */
static void ls_close(batt_t *b, uint32_t now)
{
    if (!b->ls_ms) return;
    if (b->src != b->ls_src) {                                   /* another source: as it was */
        b->ls_ms = 0;
        b->ls_learn = false;
        return;
    }
    bool edge = b->held || (b->edge_until && ms_ahead(b->edge_until, now, BATT_AHEAD_MAX));
    bool late = now - b->ls_t0 >= BATT_LS_MAX_MS;
    if (!late && (now - b->ls_ms < BATT_LS_MS || edge)) return;
    if (late && now - b->ls_ms < BATT_LS_MS / 2) return;         /* (its readings all after the last change) */
    int n = b->ls_mv + b->ls_ref - cal_mv(b, level_at(b, now, b->ls_ms));   /* the reading fell: a load came, its share added */
    b->ls_ms = 0;
    if (!(b->lmask & BATT_LS_BITS)) {
        /* none told of: 0 again; from a pull at full, what the steps leave over is the loads'
         * share's error (each step taken at its own time: the cell running down is in none) */
        if (b->ls_learn && !b->held) load_put(b, b->src, load_of(b) + n);
        b->ls_learn = false;
        b->ls_mv = 0;
        return;
    }
    if (b->held) {                                               /* still switching: as it was */
        b->ls_learn = false;
        return;
    }
    if (n > BATT_LS_MAX_MV) n = BATT_LS_MAX_MV;
    if (n < -BATT_LS_MAX_MV) n = -BATT_LS_MAX_MV;
    b->ls_mv = (int16_t)n;
}

/* ------------------------------------------------------------------ the charge */
static void charge(batt_t *b, uint32_t now)
{
    if (b->pct_hold && b->pctf >= 0.0f) {                       /* the readings catching up with a step the passes judged */
        b->pct_hold--;
        b->pct_ms = stamp(now);
        return;
    }
    b->pct_hold = 0;
    int cell = cal_mv(b, b->mv), load = load_of(b);              /* the reading on the cell's own scale */
    float target;
    if (b->state == BATT_FULL) {
        b->ocv_mv = cell;
        target = 100.0f;
    } else if (b->state == BATT_CHARGING) {
        /* the reading less the charger's own lift: the step the plug made less the loads' share
         * (which came off the cell with it; a step under it, a port that left part of the loads on
         * the cell: theirs, back on). Not seen: the chargers' own, BATT_LIFT_MV less BATT_LOAD_MV.
         * The lift fades from the top over BATT_FULL_MS (the current tapering); the loads' part
         * does not (faded with it, the cell read a loads' share high there) */
        int lift = (b->offset_seen ? b->offset_mv : BATT_LIFT_MV - BATT_LOAD_MV + load) - load;
        uint32_t in = b->full_since ? now - b->full_since : 0;
        if (b->full_since && lift > 0)
            lift = in >= BATT_FULL_MS ? 0 : (int)((int64_t)lift * (int64_t)(BATT_FULL_MS - in) / (int64_t)BATT_FULL_MS);
        b->ocv_mv = cell - lift;
        target = lipo_pctf(b->ocv_mv);
        if (b->full_since || b->cv_soft) {
            /* at the top (or its knee): the chargers hold the reading while the charge goes in, the
             * current tapering; from the charge then to 100 % over BATT_FULL_MS, by the time alone
             * (by the reading too, it ran to 99 % early and sat there) */
            uint32_t at = b->full_since ? in : now - b->cv_soft;
            float p0 = b->full_since ? b->full_p0 : b->soft_p0;
            if (p0 < 0.0f) p0 = target;
            target = p0 + (100.0f - p0) * (at >= BATT_FULL_MS ? 1.0f : (float)at / (float)BATT_FULL_MS);
        }
        if (target > 99.0f) target = 99.0f;                      /* 100 once full */
    } else {
        b->ocv_mv = cell + load + b->ls_mv;                      /* the loads' share back (and the told ones'): the cell at rest */
        target = lipo_pctf(b->ocv_mv);
    }
    /* held: pulled at full, until the loads' share is taken (full stays until the cell's own level
     * says less); a told load's step being taken (the readings catching up with it), BATT_LS_MAX_MS
     * at most (loads coming and going on and on: the charge moves meanwhile, the step taken after) */
    if (b->pctf >= 0.0f && b->state == BATT_DISCHARGING && (b->pull_ms || (b->ls_ms && now - b->ls_t0 < BATT_LS_MAX_MS))) {
        b->pct_ms = stamp(now);
        return;
    }
    float min = b->pct_ms ? (float)(now - b->pct_ms) / 60000.0f : 2.0f / 60.0f;
    b->pct_ms = stamp(now);
    /* on the battery it falls no faster than the cell can be run down; near empty, or far over the
     * reading a while (no load's sag: a start that was wrong, a cell that is no 2000 mAh's), faster */
    if (b->state == BATT_DISCHARGING && b->pctf >= 0.0f && target <= b->pctf - BATT_RESEED_PCT) {
        if (!b->fall_since) b->fall_since = stamp(now);
    } else {
        b->fall_since = 0;
    }
    bool fast = target <= (float)BATT_LOW_PCT || (b->fall_since && now - b->fall_since >= BATT_RISE_MS);
    float up = (b->state == BATT_FULL ? BATT_PCT_FULL_UP : BATT_PCT_UP) * min;   /* the most it moves now */
    float down = (fast ? BATT_PCT_DOWN_MAX : BATT_PCT_DOWN) * min, slide = BATT_PCT_DOWN_MAX * min;
    float n;
    if (b->pctf < 0.0f || b->pct_seed) {
        n = target;
        /* from the S3's first reading, of 4 passes, on the battery: the next 3, of all, may say more
         * (shown low, it rose 2 minutes later) */
        b->seed_up = b->pctf < 0.0f && b->state == BATT_DISCHARGING && b->src == BATT_SRC_S3 && b->s3.n == 1 ? 3 : 0;
        if (b->pctf < 0.0f) b->pct_seed = BATT_SEED_N;
        b->pct_seed--;
    } else {
        bool start = b->seed_up > 0;
        if (b->seed_up) b->seed_up--;
        n = b->pctf + (target - b->pctf) * 0.1f;                 /* 2 s readings: a 20 s time constant */
        if (b->state == BATT_DISCHARGING) {
            /* on the battery it falls; it comes back up only once the reading has said
             * BATT_RISE_PCT more for BATT_RISE_MS (a heavy load's sag gone, not noise) */
            if (n > b->pctf) {
                if (!b->rise_since && target >= b->pctf + BATT_RISE_PCT) b->rise_since = stamp(now);
                if (!b->rise_since || now - b->rise_since < BATT_RISE_MS) n = b->pctf;
            } else {
                b->rise_since = 0;                               /* at the reading again, or under: no rise */
            }
            if (target >= b->pctf + BATT_RESEED_PCT && n < b->pctf + slide) n = b->pctf + slide;   /* far off: slides there */
            if (n < b->pctf - down) n = b->pctf - down;
            if (start && target > n) n = target;                 /* the start's own, its first 6 s */
        } else {
            if (b->state == BATT_CHARGING && n < b->pctf) n = b->pctf;     /* charging it only goes up */
            if (b->state == BATT_CHARGING && target <= b->pctf - BATT_RESEED_PCT) n = b->pctf - slide;   /* a port not keeping up */
            if (n > b->pctf + up) n = b->pctf + up;
        }
    }
    if (n < 0.0f) n = 0.0f;
    if (n > 100.0f) n = 100.0f;
    b->pctf = n;
    b->pct = (int)(n + 0.5f);
}

/* ------------------------------------------------------------------ all of it */
static void host_gone(batt_t *b, uint32_t now);
static int gone_need(const batt_t *b);
static void gone_pulled(batt_t *b, uint32_t now, int step);
static void gone_stayed(batt_t *b, uint32_t now);

/* Back on USB power after a restart: the charge shown, the top and its minutes as they were kept, the
 * restart taking no time (the charge never ahead of the cell: the chargers went on meanwhile). Full:
 * at the top that long at least. The minutes and the top's level only on the scale they were kept on
 * (another source now: its level, the minutes again); the knee only with them. */
static void resumed(batt_t *b, uint32_t now)
{
    const batt_keep_t *k = &b->resume;
    bool same = k->src == b->src && b->src != BATT_SRC_NONE;
    uint32_t top = k->top_ms;
    if (k->full && top < BATT_FULL_MS && k->top_p0 < 99.0f) top = BATT_FULL_MS;
    if (same && k->cvm_n) {
        memcpy(b->cvm, k->cvm, sizeof(b->cvm));
        memcpy(b->cvs, k->cvs, sizeof(b->cvs));
        b->cvm_n = k->cvm_n;
        b->cv_seg = k->cv_seg;
        b->cv_flick = k->cv_flick;
        b->cv_min = k->cv_min;
        if (k->knee_ms && !top) {
            b->cv_soft = stamp(now - k->knee_ms);
            b->soft_p0 = k->knee_p0;
        }
    }
    if (top) {
        b->full_since = stamp(now - top);
        b->full_mv = same && k->top_ms ? k->top_mv : b->mv;
        b->full_p0 = k->top_ms ? k->top_p0 : 100.0f;
        b->chg_done = (k->flags & 1u) != 0;
        b->full_learn = same && b->cvm_n && (k->flags & 2u);
        b->full_rose = (k->flags & 4u) != 0;
    }
    if (k->pctf >= 0.0f) {
        b->pctf = k->pctf;
        b->pct = (int)(k->pctf + 0.5f);
        b->pct_seed = 0;
        b->pct_ms = stamp(now);
    }
}

/* Everything it says, from what it has heard; fresh: a new reading of the cell came (steps, trends
 * and the charge move only then). */
static void update(batt_t *b, uint32_t now, bool fresh)
{
    bool host = b->host_s3 || b->host_c5;
    if (host) b->nohost_since = 0;
    else if (!b->nohost_since) b->nohost_since = stamp(now);

    if (b->src == BATT_SRC_NONE) {                               /* a start: the S3's first reading still to come */
        set_ext(b, host, host ? (b->host_s3 ? BATT_EXT_HOST_S3 : BATT_EXT_HOST_C5) : BATT_EXT_NONE, now);
        b->state = BATT_UNKNOWN;
        b->pct = -1;
        return;
    }
    /* a start: the C5's first line still to say whether a USB host is on its port (BATT_WAIT_MS at
     * most; held, none can come; on USB before a restart, known, unless on the C5's port: its line
     * says it, the S3's first reading alone can be the restart's own dip, taken for a pull): nothing
     * shown yet, not the battery and then USB */
    if (b->state == BATT_UNKNOWN && (!b->resume.why || b->resume.why == BATT_EXT_HOST_C5) && !b->c5.n && !host && !b->held &&
        b->heard_ms && now - b->heard_ms <= BATT_WAIT_MS)
        return;
    const batt_src_t *x = src_of(b, b->src);
    bool hunting = x && src_hunting(x);
    bool readable = !hunting && b->nhist > 0;
    /* a source's first readings bad, not hunting (yet): nothing new to say for a moment, not "no cell" */
    if (!hunting && !b->nhist && b->mode != BATT_NONE && b->state != BATT_NO_CELL && now - b->src_ms <= BATT_WAIT_MS) return;
    if (hunting) b->hunted = true;

    bool cell = false;
    if (readable && b->mode != BATT_NONE) {
        if (b->mode == BATT_FITTED || b->learned) cell = true;
        else if (b->mv < BATT_NOCELL_MV) cell = true;
        else if (!host && b->nohost_since && now - b->nohost_since >= BATT_HOST_LEARN_MS) cell = true;
        else if (b->hunted) cell = true;                          /* SW1 switched on where the chargers hunted (readable: steady a while) */
        else if (trend(b) > 0) cell = true;                       /* a charge: the chargers' own output does not climb */
        if (cell && b->mode == BATT_AUTO && !b->learned) {
            b->learned = true;
            b->learned_now = true;
        }
    }

    if (!cell) {                                                 /* running from USB, nothing to read */
        if (!b->nocell_ms) {
            b->nocell_ms = stamp(now);
            b->prev_ext = b->ext;
            b->prev_why = b->ext_why;
        }
        b->nocell_hunt = !readable || b->mode == BATT_NONE;
        set_ext(b, true, host ? (b->host_s3 ? BATT_EXT_HOST_S3 : BATT_EXT_HOST_C5) : BATT_EXT_NOCELL, now);
        b->state = BATT_NO_CELL;
        b->pct = -1;
        b->pctf = -1.0f;
        b->pct_hold = 0;
        b->rise_since = 0;
        b->first_ms = 0;
        b->first_done = false;
        b->run_ext = false;                                      /* a run again once a cell is read */
        return;
    }
    uint32_t nocell_for = b->nocell_ms ? now - b->nocell_ms : 0;
    bool was_nocell = b->nocell_ms != 0;
    b->nocell_ms = 0;
    b->hunted = false;
    if (b->resume.why) {                                         /* on USB power before the restart */
        /* still: the reading has not fallen (on the cell's scale: the source may be another now). The
         * S3's first reading is of 4 passes only (5 mV either way on EC2BD0): under by less than half
         * their own spread, the next, of all BATT_PASS_N, says (nothing shown till then, 2 s) */
        int was = cal_src(b, b->resume.src, b->resume.mv) - BATT_WEAK_MV;
        bool still = host || cal_mv(b, b->mv) > was || cal_mv(b, b->hist[0]) > was;
        if (!still && x == &b->s3 && b->s3.n < 2 && 2 * cal_mv(b, b->mv) > 2 * was - b->s3.spread) return;
        if (still) {
            if (!b->ext) set_ext(b, true, BATT_EXT_RESUMED, now);
            if (b->resume.off > 0 && !b->offset_seen) {
                b->offset_mv = b->resume.off;
                b->offset_seen = true;
            }
            resumed(b, now);
            b->peak_mv = b->mv;
        }
        b->resume.why = BATT_EXT_NONE;
        b->first_done = true;                                    /* the start's own rule: not needed */
    }

    /* the first cell readings of a run: held at the cell's top for BATT_CV_FIRST_MS, a charger */
    if (fresh) {
        if (!b->first_ms) {
            b->first_ms = stamp(now);
            b->first_lo = b->mv;
        } else if (b->mv < b->first_lo) {
            b->first_lo = b->mv;
        }
    }

    if (host) {
        /* back before its going was judged (no drop: its power stayed, a USB-C that dropped its data a
         * moment): the same charger, the lift and the top as they were, not a step measured again
         * from readings that still have it (none: the cell taken for the reading and the loads') */
        bool back = !b->ext && b->gone_ms;
        /* first seen at the run's start, its readings taken for the battery's (on USB through a
         * restart, the host seen late: its USB coming back): a plug's step from them says one came
         * now; none within 10 s, they had its lift in them (below) */
        bool late = !b->ext && !b->gone_ms && !b->run_ext && !b->first_done && b->state == BATT_DISCHARGING;
        set_ext(b, true, b->host_s3 ? BATT_EXT_HOST_S3 : BATT_EXT_HOST_C5, now);
        if (back) {
            b->ext_base_mv = 0;
            b->offset_mv = b->gone_off;
            b->offset_seen = b->gone_off > 0;
            b->full_since = b->gone_full;
        } else if (late) {
            if (b->offset_seen) b->late_host = true;
            else b->pct_seed = BATT_SEED_N;                      /* (readings too few to take a step from: as at once) */
        }
        b->gone_ms = 0;
        b->gone_ref = 0;
        b->first_done = true;                                    /* the start's own rule is for no host */
        if (b->host_s3 || !b->c5_zero) b->host_mv = b->mv;       /* surely there: no "no host" line pending */
    } else if (b->ext && is_host_why(b->ext_why)) {
        host_gone(b, now);                                       /* on the battery at once */
    } else if (!b->ext && b->gone_ms) {
        /* whether its power stayed: with the passes, fast_gone; else the readings, against the
         * reading while the host was surely there (the C5's goes on its second "no host" line,
         * after the drop, unless its line came at once) */
        if (b->gone_ref && (!fast_live(b, now) || now - b->gone_ms >= BATT_GONE_MS / 2)) {
            b->gone_ref = 0;                                     /* the passes cannot say (gone, or jumping) */
            b->gone_low = 0;
        }
        if (!b->gone_ref) {
            if (fresh) b->gone_low = b->hist[0] <= b->gone_mv - gone_need(b) ? (uint8_t)(b->gone_low + 1) : 0;
            if (b->gone_low >= 2) {
                gone_pulled(b, now, b->hist[0] - b->gone_mv);
            } else if (now - b->gone_ms >= BATT_GONE_MS) {
                gone_stayed(b, now);
            }
        }
    } else if (b->ext && b->ext_why == BATT_EXT_NOCELL) {
        if (was_nocell && nocell_for < BATT_HOST_LEARN_MS && b->prev_why != BATT_EXT_NOCELL) {
            /* a short spell (bursts): as it was */
            if (b->prev_ext && !is_host_why(b->prev_why)) b->ext_why = b->prev_why;
            else set_ext(b, false, BATT_EXT_NONE, now);
        } else if (b->nocell_hunt) {
            /* SW1 switched on with a charger still in (the chargers hunted a while) */
            b->ext_why = BATT_EXT_STEP;
            b->peak_mv = b->mv;
            b->run_ext = true;
        } else {
            set_ext(b, false, BATT_EXT_NONE, now);               /* just taken for a cell: its readings say the rest */
        }
    } else if (fresh) {
        judge(b, now);
    }

    /* what the charger adds, as it shows over the first readings on USB */
    if (b->ext && fresh && b->offset_seen && b->ext_base_mv > 0 && now - b->ext_ms < 10000u) {
        int d = b->mv - b->ext_base_mv;
        if (d > b->offset_mv) b->offset_mv = d > 150 ? 150 : d;
    }
    /* a host first seen at the run's start (late_host) and no plug's step since (not even what the
     * passes take for a weak port's on this board: BATT_WEAK_MV, 3 sigma on a noisy one): its lift
     * was in the readings all along (none seen: the chargers' own, as for a host seen at once), and
     * the charge, taken from them for the battery's, taken again from the estimate */
    if (b->late_host && (!b->ext || now - b->ext_ms >= 10000u)) {
        if (b->ext && b->offset_mv < mark_weak(step_sigma(b, pass_sigma(b)))) {
            b->ext_base_mv = 0;
            b->offset_mv = 0;
            b->offset_seen = false;
            b->pct_seed = BATT_SEED_N;
        }
        b->late_host = false;
    }

    if (b->ext) {
        if (fresh && cv_put(b, now, b->hist[0])) top_minute(b, now);   /* a minute done: the top's rule */
        /* full: BATT_FULL_MS at the top, or at once when the charge was 99 % as it got there (a full
         * cell put back: nothing to rise to, "charging" while its reading relaxes says the wrong
         * thing); the top learned from its BATT_CV_RING minutes there all the same */
        bool full = b->full_since && (now - b->full_since >= BATT_FULL_MS || b->full_p0 >= 99.0f);
        b->state = full ? BATT_FULL : BATT_CHARGING;
        if (full && now - b->full_since >= BATT_FULL_MS) top_full(b, now);
        b->ls_ms = 0;                                            /* (told loads: the charger's lift is no step of theirs) */
        b->ls_mv = 0;
        b->ls_learn = false;
    } else {
        b->full_since = 0;
        b->chg_done = false;
        cv_clear(b);
        b->state = BATT_DISCHARGING;
        if (fresh) {
            pull_learn(b, now);
            ls_close(b, now);
        }
    }
    if (fresh || b->pct < 0) charge(b, now);
}

/* A reading from either source: into the history if it is the source in use. */
static void take(batt_t *b, uint32_t now, uint8_t from)
{
    b->heard = true;
    if (!b->heard_ms) b->heard_ms = stamp(now);
    b->last_ms = now;
    uint8_t s = pick(b, now);
    if (s != b->src) {
        /* another source: its own offset, so no step across; its newest reading starts the history
         * (the first: no load changed, nothing to settle) */
        bool first = b->src == BATT_SRC_NONE;
        /* the charge from its first reading as it says it only when the old one's was wrong (found
         * off, or hunting) or the new one is the better known (the old one's top not learned, the
         * new one's learned, or the new one the S3 with neither learned); else both say the same
         * cell on their own scales (the old one gone quiet), and the charge follows the new one as
         * it does any reading (one reading's noise taken as the charge would move it) */
        bool known_old = (b->src == BATT_SRC_C5 ? b->top5 : b->top3) != 0, known_new = (s == BATT_SRC_C5 ? b->top5 : b->top3) != 0;
        bool old_bad = b->src == BATT_SRC_S3 ? b->s3_off || src_hunting(&b->s3) : b->src == BATT_SRC_C5 && src_hunting(&b->c5);
        bool seed = first || old_bad || (!known_old && (known_new || s == BATT_SRC_S3));
        b->src = s;
        b->src_ms = stamp(now);
        b->nhist = 0;
        b->sag_mv = 0;
        b->peak_mv = 0;                                          /* the old one's scale: from the new one's (EC2BD0's S3 reads 60 mV under its C5, a pull) */
        b->pct_seed = seed ? BATT_SEED_N : 0;
        cv_clear(b);
        quiet(b, now);
        if (first) b->settle_until = 0;
        const batt_src_t *n = src_of(b, s);
        if (n && from != s && !n->drop) {
            b->hist[0] = n->mv;
            b->nhist = 1;
            b->mv = n->mv;
        }
    }
    if (from != b->src) {
        update(b, now, false);
        return;
    }
    const batt_src_t *x = src_of(b, from);
    b->raw_mv = x->mv;
    b->raw_spread = x->spread;
    bool bad = x->drop, hunting = src_hunting(x);
    if (hunting) {
        b->nhist = 0;                                            /* no cell: the history starts again after */
        b->mv = 0;
        b->step_n = 0;
        b->sag_mv = 0;
        minutes_clear(b);
        cv_clear(b);
    } else if (!bad) {                                           /* a lone bad reading is dropped */
        int mv = x->mv;
        memmove(b->hist + 1, b->hist, sizeof(b->hist[0]) * (BATT_HIST - 1));
        b->hist[0] = mv;
        if (b->nhist < BATT_HIST) b->nhist++;
        /* the S3's first reading is of 4 passes (a quick start; 10 mV off at times on EC2BD0, 2 %
         * near full): its first of all BATT_PASS_N stands for it */
        if (from == BATT_SRC_S3 && b->s3.n == 2 && b->nhist == 2) b->hist[1] = mv;
        b->mv = med_at(b, 0);
        if (!quiet_now(b, now) && b->step_n < 255) b->step_n++;
        if (b->ext_n < 255) b->ext_n++;
        if (!settling(b, now)) {
            if (!b->min_t0) b->min_t0 = stamp(now);
            b->min_sum += mv;
            b->min_n++;
            if (now - b->min_t0 >= 60000u) {                     /* a minute: its mean, for the trends */
                memmove(b->minute + 1, b->minute, sizeof(b->minute[0]) * (BATT_MIN_N - 1));
                b->minute[0] = (int)(b->min_sum / (int32_t)b->min_n);
                if (b->nminute < BATT_MIN_N) b->nminute++;
                b->min_sum = 0;
                b->min_n = 0;
                b->min_t0 = stamp(now);
            }
        }
    }
    update(b, now, !bad && !hunting);
}

/* ------------------------------------------------------------------ the passes */
/* A step judged from the passes: on USB (in) or the battery (out), from ref; the passes since it
 * only are kept, so a step back is judged from where it went. */
static void fast_restore(batt_t *b, uint32_t now, int back, uint32_t t0);

static void fast_verdict(batt_t *b, uint32_t now, bool in, int ref, int d, uint32_t t0)
{
    b->noise_skip = true;
    /* a step back to where the one judged last came from, within BATT_UNDO_MS: that one was none */
    if (b->undo_ms && now - b->undo_ms <= BATT_UNDO_MS && (in ? b->undo_d < 0 : b->undo_d > 0)) {
        int to = ref + (in ? d : -d) - b->undo_ref, size = b->undo_d < 0 ? -b->undo_d : b->undo_d;
        if (to < size / 2 && to > -size / 2) {
            fast_restore(b, now, in ? d : -d, t0);
            return;
        }
    }
    b->undo_ms = stamp(now);                                     /* its level looked at (fast_undo) */
    b->undo_ref = (int16_t)ref;
    b->undo_d = (int16_t)(in ? d : -d);
    b->undo_off = (int16_t)(b->offset_seen ? b->offset_mv : 0);
    b->undo_seen = b->offset_seen;
    b->undo_why = b->ext_why;
    b->undo_full = b->full_since;
    b->why_step = in ? d : -d;
    b->why_took = now - t0;
    if (in) {
        set_ext(b, true, BATT_EXT_FAST, now);
        /* the charger's lift: the step, and more if the readings show more over the first 10 s
         * (against theirs before it: the median of 3 still has no more than one with the lift) */
        b->ext_base_mv = b->nhist >= 3 ? b->mv : 0;
        b->offset_mv = d > 150 ? 150 : d;
        b->offset_seen = true;
    } else {
        set_ext(b, false, BATT_EXT_NONE, now);
    }
    b->pct_hold = BATT_PCT_HOLD_N;                               /* the readings have it in 3 */
    told(b);                                                     /* their jump across it is the plug's or the pull's */
    fast_rebase(b, ref, in ? 1 : -1, d);
    b->fo_n = 0;
    b->fsw = 0;
    b->step_n = 0;                                               /* the readings take no step across it */
    b->sag_mv = 0;
    update(b, now, false);
}

/* A step the passes judged was none (a run of noisy passes the same way, a burst's dips): as it was,
 * at once, the passes kept from where the level came back (back: how far from where the step went). */
static void fast_restore(batt_t *b, uint32_t now, int back, uint32_t t0)
{
    int dir = b->undo_d > 0 ? 1 : -1, size = dir * b->undo_d;
    b->undo_ms = 0;
    b->why_step = back;
    b->why_took = now - t0;
    if (dir > 0) {
        set_ext(b, false, BATT_EXT_NONE, now);
    } else {
        set_ext(b, true, BATT_EXT_STAYED, now);
        b->ext_base_mv = 0;                                      /* the lift as it was, not measured again */
        b->offset_mv = b->undo_off;
        b->offset_seen = b->undo_seen;
        b->full_since = b->undo_full;
        b->peak_mv = b->mv;
    }
    b->pct_hold = BATT_PCT_HOLD_N;                               /* the readings had the step too, or will */
    told(b);
    fast_rebase(b, b->undo_ref + b->undo_d, -dir, size);
    b->fsw = 0;
    b->step_n = 0;
    b->sag_mv = 0;
    update(b, now, false);
}

/* A step the passes judged, its level looked at for BATT_UNDO_MS: the passes since it (8 at least,
 * 16 at most) back more than half way to the level before it, it was none (a charger's lift come
 * or gone stays). A step back judged first comes to the same (fast_verdict). */
static bool fast_undo(batt_t *b, uint32_t now)
{
    if (!b->undo_ms) return false;
    if (now - b->undo_ms > BATT_UNDO_MS) {
        b->undo_ms = 0;
        return false;
    }
    int k = b->pn < 16 ? b->pn : 16, dir = b->undo_d > 0 ? 1 : -1, size = dir * b->undo_d;
    if (k < 8) return false;
    int m = ring_med(b, 0, k);
    if (dir * (m - b->undo_ref) >= size / 2) return false;
    fast_restore(b, now, m - (b->undo_ref + b->undo_d), b->pt[k - 1]);
    return true;
}

/* A pull the passes judged, and 2 passes since a jump (jmp) or more over where it went: a cell's
 * passes on the battery never are (a lone noisy one aside), so the power is back, or it never went
 * and the chargers are hunting (SW1 off as the level fell): on USB still, at once. */
static bool fast_back_up(batt_t *b, uint32_t now, int jmp)
{
    if (!b->undo_ms || b->undo_d >= 0 || b->ext || now - b->undo_ms > BATT_UNDO_MS) return false;   /* (on USB again: as it says) */
    int to = b->undo_ref + b->undo_d, n = 0;
    for (int k = 0; k < b->pn && (int32_t)(b->pt[k] - b->undo_ms) > 0; ++k)
        if (b->pv[k] >= to + jmp) ++n;
    if (n < 2) return false;
    uint16_t up = b->pjump_up, dn = b->pjump_dn;
    fast_restore(b, now, b->pv[0] - to, b->undo_ms);
    b->pjump_up = up;                                            /* their jumps kept: hunting, no step judged */
    b->pjump_dn = dn;
    return true;
}

/* The host gone, on the battery since (host_gone): the drop needed to say it was pulled, a third of
 * the charger's lift (it may go in steps; BATT_GONE_MV with none known, BATT_FAST_MV at most). */
static int gone_need(const batt_t *b)
{
    int need = b->gone_off / 3;
    if (need > BATT_FAST_MV) need = BATT_FAST_MV;
    return need < BATT_GONE_MV ? BATT_GONE_MV : need;
}

/* Pulled, as shown at once: the drop goes on the line that said it (bat log), and the passes are
 * judged from where it went. */
static void gone_pulled(batt_t *b, uint32_t now, int step)
{
    if (b->log_n && b->last.ms == b->gone_ms) {
        batt_ev_t *e = &b->log[(b->log_at + BATT_LOG_N - 1) % BATT_LOG_N];
        e->step = (int16_t)(step < -9999 ? -9999 : step);
        e->took = (uint16_t)(now - b->gone_ms > 60000u ? 60000u : now - b->gone_ms);
        b->last = *e;
    }
    if (b->gone_ref) fast_rebase(b, b->gone_ref, -1, -step);
    b->gone_ms = 0;
    b->gone_ref = 0;
}

/* No drop: its power stayed. With a charge going in, back on USB (a computer asleep, or a charger
 * still in), with the lift and the top as they were. With none to see (full, or a lift too small
 * to judge) it stays on the battery: a pull is what it most often is, and the host back says USB. */
static void gone_stayed(batt_t *b, uint32_t now)
{
    bool lift = b->gone_lift;
    int off = b->gone_off;
    uint32_t full = b->gone_full;
    b->gone_ms = 0;
    b->gone_ref = 0;
    b->peak_mv = b->mv;
    if (!lift) return;
    set_ext(b, true, BATT_EXT_ASLEEP, now);
    b->ext_base_mv = 0;                                          /* the lift as it was, not measured again */
    b->offset_mv = off;
    b->offset_seen = off > 0;
    b->full_since = full;
    b->peak_mv = b->mv;
    b->pct_hold = BATT_PCT_HOLD_N;
    told(b);
}

/* The host went (its start-of-frame packets stopped, or the C5 said so): on the battery at once, a
 * cable pulled being what it most often is. Whether its power stayed is judged after: the passes
 * (fast_gone) against the level while it was there, or the readings against the reading then. */
static void host_gone(batt_t *b, uint32_t now)
{
    int ref = 0;
    if (fast_live(b, now)) ref = b->host_lvl && now - b->host_lvl_ms <= 10000u ? b->host_lvl : lvl_high(b);
    int mv = b->host_mv ? b->host_mv : b->mv;
    int off = b->offset_seen ? b->offset_mv : 0;
    bool lift = b->state == BATT_CHARGING && (!b->offset_seen || b->offset_mv >= BATT_FAST_MV);
    uint32_t full = b->full_since;
    set_ext(b, false, BATT_EXT_NONE, now);
    b->gone_ms = stamp(now);
    b->gone_ref = ref;
    b->gone_mv = mv;
    b->gone_low = 0;
    b->gone_off = (int16_t)off;
    b->gone_lift = lift;
    b->gone_full = full;
    b->why_step = 0;
    b->why_took = 0;
    b->pct_hold = BATT_PCT_HOLD_N;                               /* the readings still have the lift */
    b->step_n = 0;                                               /* the readings take no step across it */
    b->sag_mv = 0;
    b->pend = 0;
}

/* On the battery since the host went: the drop needed under the level then, 2 passes, says it was
 * pulled; none within BATT_GONE_FAST_MS, its power stayed (gone_stayed). */
static void fast_gone(batt_t *b, uint32_t now, int lvl)
{
    int need = gone_need(b), sg2 = 2 * pass_sigma(b);           /* (a noisy board: out of the passes' scatter) */
    if (sg2 > need) need = sg2;
    if (lvl <= b->gone_ref - need) {
        if (++b->gone_low >= 2) gone_pulled(b, now, lvl - b->gone_ref);
        return;                                                  /* low: never taken for its power staying */
    }
    b->gone_low = 0;
    /* no drop by then: its power stayed (a computer asleep); one under way (the charger's lift going
     * in steps) waits on, to the readings after BATT_GONE_MS / 2 */
    if (now - b->gone_ms >= BATT_GONE_FAST_MS && lvl > b->gone_ref - need / 2) gone_stayed(b, now);
}

/* On the battery, the highest level of late: up with the level before, down 1 mV each
 * BATT_CEIL_LEAK_MS (the cell's own fall), never more than BATT_CEIL_CAP_MV over the level. A load
 * not told of that came and goes only brings the level back to it; a charger lifts it past. As the
 * passes start again (or start to judge) it starts from the highest of theirs (their 4 s). */
static void ceiling(batt_t *b, uint32_t now, int base)
{
    if (!b->ceil_mv) {
        int hi = lvl_high(b);
        b->ceil_mv = hi > base ? hi : base;
        b->ceil_ms = stamp(now);
        b->ceil_t0 = stamp(now);
    } else {
        uint32_t el = now - b->ceil_ms;
        if (el >= BATT_CEIL_LEAK_MS) {
            uint32_t k = el / BATT_CEIL_LEAK_MS;
            b->ceil_mv -= (int)k;
            b->ceil_ms += k * BATT_CEIL_LEAK_MS;
        }
    }
    if (base > b->ceil_mv) {
        b->ceil_mv = base;
        b->ceil_ms = stamp(now);
    }
    if (b->ceil_mv > base + BATT_CEIL_CAP_MV) b->ceil_mv = base + BATT_CEIL_CAP_MV;
}

/* The loads not told of still out: what they took in all. */
static int out_sum(const batt_t *b)
{
    int s = 0;
    for (int i = 0; i < b->fo_n; ++i) s += b->fo[i];
    return s;
}

static int out_smallest(const batt_t *b, int skip)
{
    int k = -1;
    for (int i = 0; i < b->fo_n; ++i)
        if (i != skip && (k < 0 || b->fo[i] < b->fo[k])) k = i;
    return k;
}

static void out_drop(batt_t *b, int k)
{
    for (int i = k; i + 1 < b->fo_n; ++i) {
        b->fo[i] = b->fo[i + 1];
        b->fo_ms[i] = b->fo_ms[i + 1];
    }
    b->fo_n--;
}

static void out_add(batt_t *b, uint32_t now, int d)
{
    if (b->fo_n == BATT_OUT_N) {                                 /* full: the two smallest as one */
        int a = out_smallest(b, -1), c = out_smallest(b, a);
        b->fo[c] = (int16_t)(b->fo[c] + b->fo[a]);
        out_drop(b, a);
    }
    b->fo[b->fo_n] = (int16_t)(d > 999 ? 999 : d);
    b->fo_ms[b->fo_n++] = stamp(now);
}

/* A step back of r: the load not told of, or the several together, whose steps come nearest it,
 * within a quarter (half the mark at least), gone (or back); none near: none (noise takes nothing
 * off). */
static void give_back(batt_t *b, int r, int sag)
{
    int best = 0, bd = 0;
    for (int m = 1; m < (1 << b->fo_n); ++m) {
        int sum = 0;
        for (int i = 0; i < b->fo_n; ++i)
            if (m & (1 << i)) sum += b->fo[i];
        int dd = r > sum ? r - sum : sum - r, tol = sum / 4 > sag / 2 ? sum / 4 : sag / 2;
        if (dd <= tol && (!best || dd < bd)) {
            best = m;
            bd = dd;
        }
    }
    for (int i = b->fo_n - 1; i >= 0; --i)
        if (best & (1 << i)) out_drop(b, i);
}

/* On the battery, the loads not told of (fo): a drop of sag (BATT_SAG_DROP_MV, more on a noisy
 * board: out of the passes' scatter) or more for BATT_REST_N passes (from under BATT_SAG_TOP_MV: higher, it may be a charger not yet seen going) adds its size
 * once the level before has caught up with it; one back before then was a blip (returned, for a
 * step up now). A rise under the smallest judged gives back once the same holds (give_back). Each
 * forgotten BATT_SAG_MS after it came. */
static int untold_track(batt_t *b, uint32_t now, int lvl, int base, int sag)
{
    const int dir = 1;
    int blip = 0;
    for (int i = b->fo_n - 1; i >= 0; --i)
        if (now - b->fo_ms[i] >= BATT_SAG_MS) out_drop(b, i);
    int dl = dir * (lvl - base);
    if (dl <= -sag) {
        if (!b->away_n) b->fawy_ref = base;
        if (b->away_n < 255) b->away_n++;
        if (b->away_n >= BATT_REST_N && base < BATT_SAG_TOP_MV && -dl > b->fawy) b->fawy = -dl;
    } else {
        if (b->fawy && dir * (lvl - b->fawy_ref) <= -sag / 2) out_add(b, now, b->fawy);   /* it stayed: out */
        else blip = b->fawy;                                     /* back already (a step its way now may be it going) */
        b->fawy = 0;
        b->away_n = 0;
    }
    if (dl >= sag - 2) {                                         /* (easier than a step out: noise never adds up) */
        if (!b->back_n) b->fbck_ref = base;
        if (b->back_n < 255) b->back_n++;
        if (b->back_n >= BATT_REST_N && dl > b->fbck) b->fbck = dl;
    } else {
        if (b->fbck && dir * (lvl - b->fbck_ref) >= (sag - 2) / 2) give_back(b, b->fbck, sag);
        b->fbck = 0;
        b->back_n = 0;
    }
    return blip;
}

/* On USB, the swing of late: the most the level moved from the one before (m) with no step judged,
 * as it ends (back, or the level before caught up with it), or a step out not past it; down 1 mV each
 * BATT_SWING_LEAK_MS. A sagging port leaves a share of the loads not told of on the cell (the LEDs
 * every few minutes): a pull steps past them. */
static void swing_put(batt_t *b, uint32_t now, int m)
{
    if (m > b->fsw) {
        b->fsw = m;
        b->fsw_ms = stamp(now);
    }
}

static void swing_track(batt_t *b, uint32_t now, int m)
{
    if (b->fsw) {
        uint32_t el = now - b->fsw_ms;
        if (el >= BATT_SWING_LEAK_MS) {
            uint32_t k = el / BATT_SWING_LEAK_MS;
            b->fsw = (int)k >= b->fsw ? 0 : b->fsw - (int)k;
            b->fsw_ms += k * BATT_SWING_LEAK_MS;
        }
    }
    if (m < 0) m = -m;
    if (m > b->fexc) b->fexc = m;
    if (m <= 3) {
        swing_put(b, now, b->fexc);
        b->fexc = 0;
    }
}

static void fast_pass(batt_t *b, uint32_t now, int mv, bool bad)
{
    if (b->fq_until) {
        if (ms_ahead(b->fq_until, now, BATT_AHEAD_MAX)) return;  /* across a load told of, a hold's edge */
        b->fq_until = 0;
    }
    b->pbad = (uint8_t)((b->pbad << 1) | (bad ? 1u : 0u));
    if (bad) return;                                             /* a burst's, or the chargers hunting: no level */
    int sg = pass_sigma(b);
    int jmp = BATT_JUMP_MV > 6 * sg ? BATT_JUMP_MV : 6 * sg;     /* a jump, out of the passes' own scatter */
    int j = b->pn ? mv - b->pv[0] : 0;
    if (b->pn >= 2 && (j >= jmp || j <= -jmp)) {
        /* back by the passes before the one off (the median of 3: one of them noisy too is no matter) */
        int back = mv - (b->pn >= 4 ? med3(b->pv[1], b->pv[2], b->pv[3]) : b->pv[1]);
        if (back < jmp / 2 && back > -jmp / 2) {                 /* a lone pass off (a noisy sample set) and back: no jump */
            b->pjump_up &= (uint16_t)~1u;
            b->pjump_dn &= (uint16_t)~1u;
            j = 0;
        }
    }
    b->pjump_up = (uint16_t)((b->pjump_up << 1) | (j >= jmp ? 1u : 0u));
    b->pjump_dn = (uint16_t)((b->pjump_dn << 1) | (j <= -jmp ? 1u : 0u));
    memmove(b->pv + 1, b->pv, sizeof(b->pv[0]) * (BATT_RING - 1));
    memmove(b->pt + 1, b->pt, sizeof(b->pt[0]) * (BATT_RING - 1));
    b->pv[0] = (int16_t)mv;
    b->pt[0] = stamp(now);
    if (b->pn < BATT_RING) b->pn++;

    if (!fast_live(b, now) || b->pn < 3) {
        b->pend = 0;
        b->fexc = 0;
        return;
    }
    int lvl = lvl_now(b);
    if (b->host_s3 && b->pn >= 6) {                              /* the level a host holds, 0.5 s back */
        b->host_lvl = ring_med(b, 4, 8);
        b->host_lvl_ms = stamp(now);
    }
    if (b->gone_ms) {                                            /* a host just went, on the battery: its power stayed? */
        b->pend = 0;
        if (b->gone_ref) {
            fast_gone(b, now, lvl);                              /* (the level, the median of 5, takes a lone jump) */
            if (!b->gone_ms) update(b, now, false);
        }
        return;
    }
    if (fast_back_up(b, now, jmp)) return;
    /* the passes jumping both ways, or 3 times, or bad: the chargers hunting (SW1 off) or bursts */
    int up = bits(b->pjump_up), dn = bits(b->pjump_dn);
    if ((up && dn) || up + dn >= 3 || bits(b->pbad) >= 3 || b->state == BATT_NO_CELL || b->state == BATT_UNKNOWN) {
        b->pend = 0;
        b->fexc = 0;                                             /* (how far the level went then: no load's swing) */
        return;
    }
    if (b->ext && (is_host_why(b->ext_why) || b->ext_why == BATT_EXT_NOCELL)) {   /* a host says it; no cell */
        b->pend = 0;
        b->undo_ms = 0;
        return;
    }
    if (b->pn < 8) return;
    if (fast_undo(b, now)) return;
    int base = lvl_base(b), dir = b->ext ? -1 : 1;
    if (b->pend && b->pend != dir) b->pend = 0;
    /* a step stands out of the passes' own scatter (a quiet board: these; a noisy one, more) */
    sg = step_sigma(b, sg);
    int weak = mark_weak(sg), fast = mark_fast(sg);
    int bigmv = BATT_BIG_MV > 3 * sg ? BATT_BIG_MV : 3 * sg, alike = BATT_BIG_MV / 2 > 2 * sg ? BATT_BIG_MV / 2 : 2 * sg;
    int sag = BATT_SAG_DROP_MV > 3 * sg ? BATT_SAG_DROP_MV : 3 * sg;   /* a load not told of, out of the scatter */
    /* a hold's edge (the C5 switching images): its load gone or come, at once or as its new image
     * starts, is no charger nor a pull; a step past the most a switch moves the reading only, from
     * the level before the switch too when further (a charger's step split by the C5's own) */
    bool edge = b->edge_until != 0, edge_over = edge && !ms_ahead(b->edge_until, now, BATT_AHEAD_MAX);
    if (edge && b->edge_ref && dir * (base - b->edge_ref) > 0) base = b->edge_ref;
    if (edge) b->noise_skip = true;                              /* (the switch's own steps: no scatter) */
    /* a big step on the newest 3 passes, alike (a charger's lift, a pull; a lone noisy pass, or two,
     * is not one, nor a burst's dips, which differ; nor the C5 restarting, 15-25 mV): judged on them
     * now, at their median */
    int need = edge ? BATT_SWITCH_MV + (40 > 4 * sg ? 40 : 4 * sg) : bigmv;
    int m3 = med3(b->pv[0], b->pv[1], b->pv[2]);
    bool big = true;
    for (int i = 0; i < 3; ++i) {
        int dv = b->pv[i] - m3;
        if (dir * (b->pv[i] - base) < need || dv > alike || dv < -alike) big = false;
    }
    if (big) lvl = m3;
    else if (edge && dir * (lvl - base) >= need) big = true;     /* (a noisy board: the newest 5's median) */
    if (edge_over) {                                             /* over (a last look): on from the level the switch left */
        b->edge_until = 0;
        b->edge_ref = 0;
        if (!big) {
            fast_settled(b, 2 * weak);
            return;
        }
    } else if (edge && !big) {
        b->pend = 0;
        return;
    }
    if (!b->pend) {
        int blip = 0;
        if (!b->ext) {
            ceiling(b, now, base);
            blip = untold_track(b, now, lvl, base, sag);
        } else {
            swing_track(b, now, lvl - base);
        }
        if (dir * (lvl - base) < weak) return;
        b->fbck = 0;                                             /* a step: judged below, not given back here */
        b->back_n = 0;
        b->fexc = 0;                                             /* (its own way there is no swing) */
        b->pend_out = b->ext ? b->fsw : out_sum(b) + b->fawy + blip;
        b->pend_max = dir * (lvl - base);
        b->pend = (int8_t)dir;                                   /* a step: held from here */
        b->noise_skip = true;
        b->pend_ref = base;
        b->pend_ceil = b->ceil_mv;
        b->pend_ms = stamp(now);
        int k = 0;                                               /* its first pass: the oldest past half of it */
        while (k + 1 < b->pn && dir * (b->pv[k + 1] - base) >= BATT_WEAK_MV / 2) ++k;
        b->pend_t0 = b->pt[k];
        if (!big) return;
    }
    int d = dir * (lvl - b->pend_ref);
    if (d > b->pend_max) b->pend_max = d;
    if (d < weak - 4) {                                          /* back where it was: a blip */
        if (dir < 0) swing_put(b, now, b->pend_max);
        b->pend = 0;
        return;
    }
    bool strong = d >= fast;
    /* in, against a ceiling only just begun: held longer (a load not told of may come and go) */
    bool young = !b->pend_ceil || b->pend_ms - b->ceil_t0 < BATT_CEIL_LEARN_MS;
    bool held = now - b->pend_ms >= (dir < 0 ? BATT_WEAK_OUT_MS : young ? BATT_CEIL_LEARN_MS : BATT_WEAK_IN_MS);
    if (dir > 0 && b->held) {
        /* the C5 switching (a hold): its load goes as it restarts and comes back; a charger's
         * step is big at once, or strong and stays */
        if (!big && (!strong || now - b->pend_ms < BATT_HOLD_EDGE_MS)) return;
    } else if (!strong && !held) {
        return;
    }
    if (d < weak) return;                                        /* held, but under a step judged now: until it is again, or a blip */
    /* a weak step on the newest second of passes (noise on one pass no step) */
    if (!strong && dir * (ring_med(b, 0, 8) - b->pend_ref) < weak) return;
    /* in: past the highest of late, and over the loads not told of still out (their going only
     * returns the level by as much); out: past the swing of late */
    bool past = dir < 0 || !b->pend_ceil || lvl - b->pend_ceil >= BATT_CEIL_OVER_MV;
    int out = b->pend_out, lo = dir < 0 ? 5 : BATT_SAG_DROP_MV, over = out / 4 > lo ? out / 4 : lo;
    if (out && d < out + over) past = false;
    /* out, the first BATT_NEED_MS charging: half the step it came with too, BATT_FAST_MV at most (a
     * pull takes it all, the charge current still as it was; a load not told of on a sagging port,
     * its share) */
    if (dir < 0 && b->offset_seen && b->state == BATT_CHARGING && now - b->ext_ms < BATT_NEED_MS) {
        int need = b->offset_mv / 2 < BATT_FAST_MV ? b->offset_mv / 2 : BATT_FAST_MV;
        if (d < need) past = false;
    }
    if (!past) {
        if (!held) return;                                       /* a strong step may still pass it */
        if (dir > 0) give_back(b, d, sag);                       /* such a load: its step given back */
        else swing_put(b, now, d);                               /* a load's share on the cell */
        fast_rebase(b, b->pend_ref, dir, d);
        return;
    }
    fast_verdict(b, now, dir > 0, b->pend_ref, d, b->pend_t0);
}

/* The S3's passes made into a reading every BATT_PASS_N (the first after 4): the median of the
 * unloaded passes; its spread how far they move: twice the width of their middle half (a quarter
 * and one at each end left out: a burst's passes; the first 4: all of them), the band's width when
 * the chargers hunt (all over it, or a jump inside each reading), a few tens of mV on a cell; its
 * scatter the smaller of that and 12/5 of the median change from one pass to the next (a step
 * inside the reading is one change), each about 2.3 sigma. The scatter inside a pass is the ADC's
 * and the USB's noise (140-160 mV on a charging board), not the cell's. */
static void s3_reading(batt_t *b, uint32_t now, int mv, int spread, int scatter);

static void acc_pass(batt_t *b, uint32_t now, int mv, bool loaded)
{
    b->acc_all++;
    if (!loaded && b->acc_n < BATT_PASS_N) b->acc_v[b->acc_n++] = (int16_t)mv;   /* in their order */
    if (b->acc_all < (b->s3.n ? BATT_PASS_N : 4)) return;
    int n = b->acc_n;
    b->acc_all = b->acc_n = 0;
    if (!n) return;
    int v[BATT_PASS_N], g[BATT_PASS_N];
    for (int i = 0; i < n; ++i) {
        ins(v, i, b->acc_v[i]);
        if (i) ins(g, i - 1, b->acc_v[i] > b->acc_v[i - 1] ? b->acc_v[i] - b->acc_v[i - 1] : b->acc_v[i - 1] - b->acc_v[i]);
    }
    int med = n & 1 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
    int q = n / 4;
    int spread = n >= 8 ? 2 * (v[n - 1 - q] - v[q]) : v[n - 1] - v[0], scatter = spread;
    if (n >= 8) {                                                /* (fewer: the chargers hunting may change little twice) */
        int m = n - 1, gm = m & 1 ? g[m / 2] : (g[m / 2 - 1] + g[m / 2]) / 2;
        if (gm * 12 / 5 < scatter) scatter = gm * 12 / 5;
    }
    s3_reading(b, now, med, spread, scatter);
}

/* ------------------------------------------------------------------ what it said */
static void log_check(batt_t *b, uint32_t now)
{
    uint8_t hosts = (uint8_t)((b->host_s3 ? 1u : 0u) | (b->host_c5 ? 2u : 0u));
    uint8_t why = b->ext ? b->ext_why : (uint8_t)BATT_EXT_NONE;
    const batt_ev_t *l = &b->last;
    if (b->log_n && l->state == (uint8_t)b->state && l->why == why && l->hosts == hosts) return;
    int lvl = fast_live(b, now) && b->pn >= 3 ? lvl_now(b) : b->mv;
    batt_ev_t e;
    memset(&e, 0, sizeof e);
    e.ms = stamp(now);
    e.state = (uint8_t)b->state;
    e.why = why;
    e.hosts = hosts;
    e.src = b->src;
    e.mv = (int16_t)lvl;
    e.pct = (int16_t)b->pct;
    e.step = (int16_t)(b->why_step < -9999 ? -9999 : b->why_step > 9999 ? 9999 : b->why_step);
    e.took = (uint16_t)(b->why_took > 60000u ? 60000u : b->why_took);
    b->log[b->log_at] = e;
    b->log_at = (uint8_t)((b->log_at + 1) % BATT_LOG_N);
    if (b->log_n < BATT_LOG_N) b->log_n++;
    b->last = e;
    b->why_step = 0;
    b->why_took = 0;
}

int batt_log_n(const batt_t *b) { return b->log_n; }

const batt_ev_t *batt_log_get(const batt_t *b, int i)
{
    if (i < 0 || i >= b->log_n) return 0;
    return &b->log[(b->log_at + BATT_LOG_N - b->log_n + i) % BATT_LOG_N];
}

bool batt_fast(const batt_t *b, uint32_t now, int *lvl, int *base, int *ceil)
{
    *lvl = b->pn >= 3 ? lvl_now(b) : 0;
    *base = b->pn >= 8 ? lvl_base(b) : 0;
    *ceil = b->ext ? 0 : b->ceil_mv;
    return fast_live(b, now);
}

void batt_marks(const batt_t *b, int *sigma, int *weak, int *fast)
{
    int sg = step_sigma(b, pass_sigma(b));
    *sigma = sg;
    *weak = mark_weak(sg);
    *fast = mark_fast(sg);
}

/* ------------------------------------------------------------------ the calls */
void batt_reading(batt_t *b, uint32_t now, int mv, int spread, int c5host, bool chg)
{
    /* the C5's host: gone after two lines saying so (a C5 just restarted says none before the
     * host's frames come again), or one sent at once as it went; none counted while held; an
     * image that does not say: none */
    if ((c5host > 0) != b->host_c5 && (c5host > 0 || chg)) told(b);   /* the host came, or went at once */
    if (c5host > 0) {
        b->host_c5 = true;
        b->c5_zero = 0;
        if (b->pn >= 6 && fast_live(b, now)) {                   /* the level it holds */
            b->host_lvl = ring_med(b, 4, 8);
            b->host_lvl_ms = stamp(now);
        }
    } else if (c5host < 0) {
        b->host_c5 = false;
        b->c5_zero = 0;
    } else if (chg) {
        b->host_c5 = false;
        b->c5_zero = 2;
    } else if (!b->held) {
        if (b->c5_zero < 255) b->c5_zero++;
        if (b->c5_zero >= 2) b->host_c5 = false;
    }
    src_put(&b->c5, now, mv, spread, may_hunt(b), false);
    cross_hunt(b);
    /* the S3's reading against this one (each every 2 s): far apart in a row, the S3's is not the
     * cell's (no divider on its display, or the display's own switch off) */
    const batt_src_t *s3 = &b->s3;
    if (s3->ms && now - s3->ms <= 3000u && !s3->drop && !b->c5.drop) {
        int gap = s3->mv - mv;
        if (gap < 0) gap = -gap;
        if (gap > BATT_AGREE_MV) {
            b->agree = 0;
            if (b->disagree < 255) b->disagree++;
            if (b->disagree >= BATT_DISAGREE_N && !b->s3_off) {
                b->s3_off = true;
                /* its passes were no cell's (a pin with no divider): a plug they judged goes too */
                if (b->ext && (b->ext_why == BATT_EXT_FAST || b->ext_why == BATT_EXT_STAYED)) set_ext(b, false, BATT_EXT_NONE, now);
            }
        } else {
            b->disagree = 0;
            if (b->s3_off && ++b->agree >= BATT_AGREE_N) b->s3_off = false;
        }
    }
    take(b, now, BATT_SRC_C5);
    log_check(b, now);
}

/* A reading of the S3's: its spread says whether it is a cell's (the chargers hunting jump inside it
 * too), its scatter how far the passes move from one to the next (a step inside it is one move). */
static void s3_reading(batt_t *b, uint32_t now, int mv, int spread, int scatter)
{
    src_put(&b->s3, now, mv, spread, may_hunt(b), true);
    /* the passes' scatter: a bad reading's is no cell's, nor one a step is in (its own passes
     * either side of it: it would raise the marks it is judged by) */
    if (!b->s3.drop && !b->noise_skip && !b->pend) {
        b->noise_v[b->noise_at] = (int16_t)scatter;
        b->noise_at = (uint8_t)((b->noise_at + 1) % BATT_NOISE_N);
        if (b->noise_n < BATT_NOISE_N) b->noise_n++;
    }
    b->noise_skip = false;
    cross_hunt(b);
    take(b, now, BATT_SRC_S3);
    log_check(b, now);
}

void batt_reading_s3(batt_t *b, uint32_t now, int mv, int spread) { s3_reading(b, now, mv, spread, spread); }

void batt_pass_s3(batt_t *b, uint32_t now, int mv, int range, bool loaded)
{
    (void)range;                                                 /* the ADC's noise, not the cell's */
    bool bad = mv < BATT_MIN_MV || mv > BATT_MAX_MV;
    b->pass_ms = stamp(now);
    acc_pass(b, now, mv, loaded);
    if (!loaded) fast_pass(b, now, mv, bad);                     /* the motor's draw: no level */
    log_check(b, now);
}

void batt_keep(const batt_t *b, uint32_t now, batt_keep_t *k)
{
    memset(k, 0, sizeof(*k));
    if (!b->ext || (b->state != BATT_CHARGING && b->state != BATT_FULL)) return;
    /* the readings' median, as the first reading after is (the passes' newest few were 13 mV over
     * it in one noisy run: the restart taken for a pull) */
    int lvl = b->nhist ? b->mv : fast_live(b, now) && b->pn >= 3 ? lvl_now(b) : 0;
    if (lvl < BATT_MIN_MV || lvl > BATT_MAX_MV) return;
    k->why = b->ext_why ? b->ext_why : (uint8_t)BATT_EXT_RESUMED;
    k->full = b->state == BATT_FULL;
    k->mv = (int16_t)lvl;
    k->off = (int16_t)(b->offset_seen ? b->offset_mv : 0);
    k->src = b->src;
    k->flags = (uint8_t)((b->chg_done ? 1u : 0u) | (b->full_learn ? 2u : 0u) | (b->full_rose ? 4u : 0u));
    k->pctf = b->pctf;
    if (b->full_since) {
        k->top_ms = now - b->full_since ? now - b->full_since : 1u;
        k->top_mv = (int16_t)b->full_mv;
        k->top_p0 = b->full_p0;
    }
    if (b->cv_soft) {
        k->knee_ms = now - b->cv_soft ? now - b->cv_soft : 1u;
        k->knee_p0 = b->soft_p0;
    }
    memcpy(k->cvm, b->cvm, sizeof(k->cvm));
    memcpy(k->cvs, b->cvs, sizeof(k->cvs));
    k->cvm_n = b->cvm_n;
    k->cv_seg = b->cv_seg;
    k->cv_flick = b->cv_flick;
    k->cv_min = b->cv_min;
}

void batt_resume(batt_t *b, const batt_keep_t *k)
{
    if (!k || !k->why || k->mv < BATT_MIN_MV || k->mv > BATT_MAX_MV) return;
    b->resume = *k;
    batt_keep_t *r = &b->resume;
    if (r->off < 0 || r->off > 150) r->off = 0;
    /* what is not a charge, a time or a count of minutes it could have kept: not taken */
    if (!(r->pctf >= 0.0f && r->pctf <= 100.0f)) r->pctf = -1.0f;
    if (!(r->top_p0 >= -1.0f && r->top_p0 <= 100.0f)) r->top_p0 = -1.0f;
    if (!(r->knee_p0 >= -1.0f && r->knee_p0 <= 100.0f)) r->knee_ms = 0;
    if (r->top_ms > BATT_KEEP_MAX_MS || (r->top_ms && (r->top_mv < BATT_MIN_MV || r->top_mv > BATT_MAX_MV))) r->top_ms = 0;
    if (r->knee_ms > BATT_KEEP_MAX_MS) r->knee_ms = 0;
    if (r->cvm_n > BATT_CV_RING || r->src > BATT_SRC_C5) r->cvm_n = 0;
}

void batt_quiet(batt_t *b, uint32_t now)
{
    told(b);
    quiet(b, now);
    fast_quiet(b, now, BATT_EDGE_MS);
}

void batt_loads(batt_t *b, uint32_t now, uint8_t mask)
{
    if (mask == b->lmask) return;
    uint8_t was = b->lmask;
    b->lmask = mask;
    /* on the battery, a change of those whose step is taken: the level before it (the newest
     * readings, all from before it: the load just changed), kept from the first change of a run of
     * them; within BATT_PULL_MS of a pull, the pull's (its readings still the charger's), none
     * known there: not taken */
    if (((was ^ mask) & BATT_LS_BITS) && !b->ext && b->state == BATT_DISCHARGING && b->nhist >= 3 && b->src != BATT_SRC_NONE) {
        bool near = now - b->ext_ms < BATT_PULL_MS;
        if (b->ls_ms || !near || b->pull_ref) {
            if (!b->ls_ms) {
                b->ls_ref = near ? b->pull_ref : (int16_t)cal_mv(b, level_at(b, now, now - BATT_MEAN_MS));   /* (the readings all before the change) */
                b->ls_src = b->src;
                b->ls_t0 = stamp(now);
                if (near) b->ls_learn = b->pull_clean;   /* (later ones of a run from such a pull go on with it) */
            }
            b->ls_ms = stamp(now);
        }
    }
    batt_quiet(b, now);
}

void batt_tick(batt_t *b, uint32_t now, bool s3host, bool hold)
{
    if (s3host != b->host_s3) told(b);
    b->host_s3 = s3host;
    if (hold != b->held) {                                       /* the C5 switching: its load changes */
        told(b);
        quiet(b, now);
        if (!b->edge_until || !ms_ahead(b->edge_until, now, BATT_AHEAD_MAX))   /* (a short switch: its start's) */
            b->edge_ref = fast_live(b, now) && b->pn >= 8 ? lvl_base(b) : 0;
        b->edge_until = stamp(now + (hold ? BATT_SWITCH_MS : BATT_HOLD_EDGE_MS));   /* the passes go on: a step past the switch's only */
        b->pend = 0;
    }
    b->held = hold;
    if (hold) b->held_ms = stamp(now);
    else if (b->held_ms && now - b->held_ms > BATT_STALE_MS) b->held_ms = 0;   /* long over (kept, it would come round) */
    uint32_t age = now - b->last_ms;                             /* since the last reading, or the hold if later */
    if (b->held_ms && now - b->held_ms < age) age = now - b->held_ms;
    if (b->heard && !hold && age > BATT_STALE_MS) {              /* nothing heard: not known */
        bool learned = b->learned, learned_now = b->learned_now, s3_off = b->s3_off, top_now = b->top_now, load_now = b->load_now;
        uint16_t top3 = b->top3, top5 = b->top5;
        uint8_t top_sure = b->top_sure, load3 = b->load3, load5 = b->load5, lmask = b->lmask;
        int mode = b->mode;
        batt_ev_t log[BATT_LOG_N], last = b->last;               /* what it said stays */
        uint8_t log_n = b->log_n, log_at = b->log_at;
        memcpy(log, b->log, sizeof log);
        batt_init(b, mode, learned);
        memcpy(b->log, log, sizeof log);
        b->log_n = log_n;
        b->log_at = log_at;
        b->last = last;
        b->learned_now = learned_now;
        b->s3_off = s3_off;
        b->top3 = top3;
        b->top5 = top5;
        b->top_sure = top_sure;
        b->top_now = top_now;
        b->load3 = load3;
        b->load5 = load5;
        b->load_now = load_now;
        b->lmask = lmask;
        b->host_s3 = s3host;
    }
    if (!b->heard) {
        b->state = BATT_UNKNOWN;
        b->pct = -1;
        set_ext(b, s3host, s3host ? BATT_EXT_HOST_S3 : BATT_EXT_NONE, now);
        log_check(b, now);
        return;
    }
    update(b, now, false);
    log_check(b, now);
}
