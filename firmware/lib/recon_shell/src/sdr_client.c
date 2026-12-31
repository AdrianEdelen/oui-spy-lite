/**
 * sdr_client.c - a session with ESP-SDR on the board link. See sdr_client.h.
 */
#include "sdr_client.h"
#include "lte_identity.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define SYNC_EVERY_MS    300u
#define SYNC_FAST_MS     50u      /* while the C5 comes up into ESP-SDR (fast_ms): found within 50 ms */
#define SYNC_BUSY_MS     1000u    /* a USB client holds the receiver: ask less often */
#define FIND_MS          15000u   /* the C5's restart into ESP-SDR, and ESP-SDR's own start */
#define REPLY_MS         2000u
#define TUNE_MS          4000u    /* FREQ / BANDWIDTH may run the PHY's calibration */
#define START_MS         3000u
#define STALL_MS         3000u    /* no frame this long in a stream: stop and find it again */
#define STOP_MS          3000u    /* ESP-SDR gives up on a host after 3 s; then SPECEND */
#define RESYNCS_MAX      6u
#define HELLO_DONE       5u       /* INFO, CAPS, LIMITS?, SPECINFO?, START? */

/* *t the first time only (0: not yet) */
static void stamp(uint32_t *t, uint32_t now)
{
    if (!*t) *t = now ? now : 1u;
}

const char *sdrc_state_name(sdrc_state_t st)
{
    static const char *const k[] = { "off", "sync", "hello", "setup", "starting", "stream", "stopping",
                                     "idle", "releasing", "released", "rebooting", "gone", "failed" };
    return (unsigned)st < sizeof(k) / sizeof(k[0]) ? k[st] : "?";
}

static void set_err(sdr_client_t *c, const char *what)
{
    snprintf(c->err, sizeof(c->err), "%s", what);
}

static void send(sdr_client_t *c, uint32_t now, const char *cmd)
{
    char line[48];
    snprintf(c->cmd, sizeof(c->cmd), "%s", cmd);
    int n = snprintf(line, sizeof(line), "%s\n", cmd);
    if (c->write) c->write(c->ctx, (const uint8_t *)line, (size_t)n);
    c->sent_ms = now;
}

/* The receiver's state unknown: every setting goes out again. */
static void forget(sdr_client_t *c)
{
    c->have_ok = false;
    c->have.mhz = 0;
    c->have.gain = -2;
    c->have.bw = 0xFFFFu;
}

static void sync_send(sdr_client_t *c, uint32_t now)
{
    char line[32];
    if (c->syncs < 0xFFFFu) c->syncs++;
    c->nonce = c->nonce * 1103515245u + 12345u + now;
    snprintf(line, sizeof(line), "SYNC %lu", (unsigned long)c->nonce);
    send(c, now, line);
}

static void resync(sdr_client_t *c, uint32_t now, const char *why)
{
    if (why) set_err(c, why);
    if (++c->resyncs > RESYNCS_MAX) {
        c->st = SDRC_FAILED;
        set_err(c, "lost ESP-SDR (too many resyncs)");
        return;
    }
    sdr_rx_reset(&c->rx);
    forget(c);
    c->st = SDRC_SYNC;
    c->begin_ms = now;
    sync_send(c, now);
}

void sdrc_profile_fix(const sdr_client_t *c, uint8_t *rate, uint16_t *bins)
{
    const sdr_specinfo_t *si = &c->spec;
    if (!si->n || sdr_profile(si, *rate, *bins)) return;
    /* the same rate, the nearest FFT size */
    const sdr_profile_t *best = NULL;
    for (unsigned i = 0; i < si->n; ++i) {
        const sdr_profile_t *p = &si->p[i];
        if (p->rate_code != *rate || p->stride != 1) continue;
        if (!best || (p->bins > *bins ? p->bins - *bins : *bins - p->bins) <
                         (best->bins > *bins ? best->bins - *bins : *bins - best->bins))
            best = p;
    }
    if (!best)
        for (unsigned i = 0; i < si->n && !best; ++i)
            if (si->p[i].stride == 1 && !si->p[i].continuous) best = &si->p[i];
    if (!best) best = &si->p[0];
    *rate = best->rate_code;
    *bins = best->bins;
}

/* Settings as the receiver can take them: a profile it offers over the UART, gain and
 * bandwidth inside its limits (once known). */
static void normalize(const sdr_client_t *c, sdrc_cfg_t *k)
{
    sdrc_profile_fix(c, &k->rate, &k->bins);
    if (k->det > 1) k->det = 1;
    if (k->gain < -1) k->gain = -1;
    if (k->gain >= 0 && c->limits.gain_max > 0) {
        if (k->gain < c->limits.gain_min) k->gain = c->limits.gain_min;
        if (k->gain > c->limits.gain_max) k->gain = c->limits.gain_max;
    }
    if (c->limits.bw && k->bw) {
        if (k->bw < c->limits.bw_min) k->bw = c->limits.bw_min;
        if (k->bw > c->limits.bw_max) k->bw = c->limits.bw_max;
    }
}

static bool cfg_moved(const sdr_client_t *c)
{
    sdrc_cfg_t w = c->want;
    normalize(c, &w);
    return !c->have_ok || (w.mhz && w.mhz != c->have.mhz) || w.gain != c->have.gain ||
           (c->limits.bw && w.bw != c->have.bw) || w.rate != c->have.rate || w.bins != c->have.bins ||
           w.det != c->have.det;
}

/* Nothing in flight: what next. */
static void next(sdr_client_t *c, uint32_t now)
{
    char cmd[40];
    if (c->goal == 'B') {
        if (!c->caps_reboot) {
            c->st = SDRC_FAILED;
            set_err(c, "no REBOOT: power the Recon off and on");
            return;
        }
        c->tries = 0;
        c->st = SDRC_REBOOTING;
        send(c, now, "REBOOT");
        return;
    }
    if (c->goal == 'R') {
        c->st = SDRC_RELEASING;
        send(c, now, "RELEASE");
        return;
    }
    normalize(c, &c->want);
    c->st = SDRC_SETUP;
    if (c->want.mhz && c->want.mhz != c->have.mhz) {
        snprintf(cmd, sizeof(cmd), "FREQ %u", c->want.mhz);
        send(c, now, cmd);
        return;
    }
    if (c->want.bw != c->have.bw) {
        if (!c->limits.bw) {
            c->have.bw = c->want.bw;          /* nothing to set on this chip */
        } else {
            snprintf(cmd, sizeof(cmd), "BANDWIDTH %u", c->want.bw);
            send(c, now, cmd);
            return;
        }
    }
    if (c->want.gain != c->have.gain) {
        if (!c->caps_gain) {
            c->have.gain = c->want.gain;
        } else {
            int g = c->want.gain;
            if (g < 0) snprintf(cmd, sizeof(cmd), "GAIN HARDWARE");
            else snprintf(cmd, sizeof(cmd), "GAIN MANUAL %d", g);
            send(c, now, cmd);
            return;
        }
    }
    c->have_ok = true;
    if (c->run) {
        uint8_t rate = c->want.rate;
        uint16_t bins = c->want.bins;
        /* SPEC <ms> <stride> <units> <detector> <rate> <bins>: 0 ms = until the stop byte */
        snprintf(cmd, sizeof(cmd), "SPEC 0 1 1 %u %u %u", c->want.det, rate, bins);
        sdr_rx_expect_stream(&c->rx);
        c->st = SDRC_STARTING;
        send(c, now, cmd);
        stamp(&c->t_spec, now);
        return;
    }
    c->st = SDRC_IDLE;
}

static void stop_stream(sdr_client_t *c, uint32_t now)
{
    static const uint8_t k_stop = '\n';      /* any byte stops a stream; a newline is no command */
    if (c->write) c->write(c->ctx, &k_stop, 1);
    c->st = SDRC_STOPPING;
    c->sent_ms = now;
}

static void hello(sdr_client_t *c, uint32_t now)
{
    static const char *const k_steps[HELLO_DONE] = { "INFO", "CAPS", "LIMITS?", "SPECINFO?", "START?" };
    if (c->step == 2 && !c->caps_limits) c->step = 3;
    if (c->step == 4 && !c->caps_start) c->step = HELLO_DONE;
    if (c->step >= HELLO_DONE) {
        forget(c);                                /* what it runs: unknown until set */
        if (!c->caps_spec || !c->spec.n) {
            c->st = SDRC_FAILED;
            set_err(c, "ESP-SDR offers no spectra here");
            return;
        }
        if (!c->spec.uart) {
            c->st = SDRC_FAILED;
            set_err(c, "no spectra over the UART");
            return;
        }
        stamp(&c->t_hello, now);
        next(c, now);
        return;
    }
    c->st = SDRC_HELLO;
    send(c, now, k_steps[c->step]);
}

static void on_line(sdr_client_t *c, const char *l, uint32_t now)
{
    if (!strncmp(l, "CELL ", 5)) {
        unsigned khz;
        int trim,pci,p,s,mib=0,off=0;
        int n=sscanf(l,"CELL %u %d %d %d %d%n",&khz,&trim,&pci,&p,&s,&off);
        if(n!=5)return;
        const char *sib="";
        if(l[off]){
            int end=0;
            if(!c->caps_celm || pci<0 || sscanf(l+off," %d%n",&mib,&end)!=1 || !end ||
               mib<=0 || ((mib>>21)&7)>5 || (mib>>26!=1 && mib>>26!=2 && mib>>26!=4))return;
            if(l[off+end]){
                sib=l+off+end+1;
                if(l[off+end]!=' ' || !valid_sib(sib))return;
            }
        }
        if (c->caps_cell && c->st == SDRC_IDLE &&
            khz==c->cell_khz && trim==c->cell_trim && pci>=-1 && pci<504 &&
            p>=0 && p<=100 && s>=0 && s<=100 && (pci<0 || (p>=10 && s>=27))) {
            strcpy(c->cell_sib,sib);
            c->cell_mib=mib; c->cell_pci=pci; c->cell_pss=p; c->cell_sss=s; c->cell_ready=true;
        }
        return;
    }
    if (sdr_is_bat(l)) {                          /* the Recon's ESP-SDR: its battery, never a reply */
        snprintf(c->bat, sizeof(c->bat), "%s", l + 4);
        c->bat_seq++;
        c->bat_ms = now ? now : 1u;
        return;
    }
    if (!strncmp(l, "ERR busy", 8)) {
        c->usb_busy = true;
        c->busy++;
        set_err(c, "the receiver is in use on the C5's USB");
        if (c->st != SDRC_SYNC) {                 /* we lost the lease: take it again when it is free */
            sdr_rx_reset(&c->rx);
            forget(c);
            c->st = SDRC_SYNC;
            c->begin_ms = now;
        }
        c->sent_ms = now;                         /* the next SYNC in SYNC_BUSY_MS */
        return;
    }
    switch (c->st) {
    case SDRC_SYNC: {
        char want[32];
        snprintf(want, sizeof(want), "SYNC %lu", (unsigned long)c->nonce);
        if (strcmp(l, want)) return;               /* anything before the echo is noise */
        c->usb_busy = false;
        if (!strcmp(c->err, "the receiver is in use on the C5's USB")) c->err[0] = '\0';
        stamp(&c->t_found, now);
        c->step = sdrc_found(c) ? HELLO_DONE : 0;  /* a resync: hello done already */
        if (c->step == HELLO_DONE) next(c, now);
        else hello(c, now);
        return;
    }
    case SDRC_HELLO:
        switch (c->step) {
        case 0:
            if (!sdr_parse_info(l, &c->info) || c->info.proto < 6 || strcmp(c->info.mode, "burst")) {
                c->st = SDRC_FAILED;
                snprintf(c->err, sizeof(c->err), "not ESP-SDR burst firmware: %.40s", l);
                return;
            }
            break;
        case 1:
            if (strncmp(l, "CAPS", 4)) {
                resync(c, now, "no CAPS reply");
                return;
            }
            c->caps_reboot = sdr_caps_has(l, "REBOOT");
            c->caps_gain = sdr_caps_has(l, "GAIN");
            c->caps_limits = sdr_caps_has(l, "RXLIMITS");
            c->caps_celm = sdr_caps_has(l,"CELM");
            c->caps_cell = sdr_caps_has(l, "CELL");
            c->caps_spec = sdr_caps_has(l, "SPEC");
            c->caps_fx = sdr_caps_has(l, "FX");
            c->caps_start = sdr_caps_has(l, "START");
            break;
        case 2:
            if (!sdr_parse_limits(l, &c->limits)) memset(&c->limits, 0, sizeof(c->limits));
            break;
        case 3:
            if (!sdr_parse_specinfo(l, &c->spec)) memset(&c->spec, 0, sizeof(c->spec));
            break;
        case 4:
            sdr_parse_start(l, c->start, sizeof(c->start));   /* "" when it is not that */
            break;
        }
        c->step++;
        hello(c, now);
        return;
    case SDRC_SETUP: {
        bool ok = !strcmp(l, "OK");
        if (!strncmp(c->cmd, "FREQ ", 5)) {
            if (ok) c->have.mhz = c->want.mhz;
            else {
                snprintf(c->err, sizeof(c->err), "FREQ %u: %.40s", c->want.mhz, l);
                c->want.mhz = c->have.mhz;      /* stay where it is */
            }
        } else if (!strncmp(c->cmd, "BANDWIDTH ", 10)) {
            if (!ok) snprintf(c->err, sizeof(c->err), "BANDWIDTH: %.40s", l);
            c->have.bw = c->want.bw;           /* refused: do not ask again */
        } else if (!strncmp(c->cmd, "GAIN ", 5)) {
            if (ok) c->have.gain = c->want.gain;
            else {
                snprintf(c->err, sizeof(c->err), "GAIN: %.40s", l);
                c->want.gain = -1;               /* back to the AGC */
                c->have.gain = -2;
            }
        } else {
            return;
        }
        next(c, now);
        return;
    }
    case SDRC_STARTING: {
        sdr_spec_start_t s;
        if (sdr_parse_spec_start(l, &s) && sdr_rx_streaming(&c->rx)) {
            c->stream = s;
            c->have.rate = c->want.rate;
            c->have.bins = c->want.bins;
            c->have.det = c->want.det;
            if (s.mhz) c->have.mhz = s.mhz;
            if (!c->want.mhz) c->want.mhz = s.mhz;
            c->st = SDRC_STREAM;
            c->last_frame_ms = now;
            c->resyncs = 0;
            stamp(&c->t_stream, now);
            return;
        }
        if (!strncmp(l, "ERR", 3)) {
            snprintf(c->err, sizeof(c->err), "SPEC: %.40s", l);
            /* the profile it does not like: the C5's plainest instead */
            c->want.rate = 2;
            c->want.bins = 512;
            if (c->have.rate == 2 && c->have.bins == 512) c->run = false;
            c->have.rate = 2;
            c->have.bins = 512;
            next(c, now);
        }
        return;
    }
    case SDRC_RELEASING:
        if (!strcmp(l, "OK")) {
            c->st = SDRC_RELEASED;
            forget(c);
        }
        return;
    case SDRC_REBOOTING:
        if (!strcmp(l, "OK")) c->st = SDRC_GONE;
        return;
    default:
        return;
    }
}

typedef struct {
    sdr_client_t *c;
    uint32_t now;
} feed_ctx_t;

static void on_event(void *ctx, const sdr_event_t *ev)
{
    feed_ctx_t *f = (feed_ctx_t *)ctx;
    sdr_client_t *c = f->c;
    switch (ev->type) {
    case SDR_EV_LINE:
        on_line(c, ev->line, f->now);
        break;
    case SDR_EV_FRAME:
        if (c->st != SDRC_STREAM && c->st != SDRC_STOPPING) break;
        c->frames++;
        c->last_frame_ms = f->now;
        stamp(&c->t_frame, f->now);
        if (c->frame) c->frame(c->ctx, &ev->frame, &c->stream);
        break;
    case SDR_EV_END:
        sdr_parse_specend(ev->line, &c->end);
        if (c->st == SDRC_STREAM || c->st == SDRC_STOPPING) {
            if (c->st == SDRC_STREAM && c->end.status)
                snprintf(c->err, sizeof(c->err), "the stream ended, status %u", c->end.status);
            next(c, f->now);
        }
        break;
    case SDR_EV_BAD:
        if (ev->what == 'L') c->lost++;
        else c->bad++;
        break;
    default:
        break;
    }
}

void sdrc_init(sdr_client_t *c, uint8_t *buf, size_t cap, sdrc_write_t write, sdrc_frame_t frame, void *ctx)
{
    memset(c, 0, sizeof(*c));
    sdr_rx_init(&c->rx, buf, cap);
    c->write = write;
    c->frame = frame;
    c->ctx = ctx;
    c->want.mhz = 2442;
    c->want.gain = -1;
    c->want.rate = 2;
    c->want.bins = 512;
    c->want.det = 1;
    c->nonce = 0x5EED5D12u;
    c->find_ms = FIND_MS;
    forget(c);
}

void sdrc_begin(sdr_client_t *c, uint32_t now)
{
    sdr_rx_reset(&c->rx);
    memset(&c->info, 0, sizeof(c->info));
    memset(&c->spec, 0, sizeof(c->spec));
    memset(&c->limits, 0, sizeof(c->limits));
    c->cell_ready = c->caps_celm = c->caps_cell = false;
    c->caps_reboot = c->caps_gain = c->caps_limits = c->caps_spec = c->caps_fx = c->caps_start = false;
    c->start[0] = '\0';
    c->bat[0] = '\0';
    c->bat_ms = 0;
    c->t_begin = now ? now : 1u;
    c->t_found = c->t_hello = c->t_spec = c->t_stream = c->t_frame = 0;
    c->syncs = 0;
    forget(c);
    c->goal = 0;
    c->resyncs = 0;
    c->usb_busy = false;
    c->err[0] = '\0';
    c->st = SDRC_SYNC;
    c->begin_ms = now;
    sync_send(c, now);
}

void sdrc_feed(sdr_client_t *c, const uint8_t *p, size_t n, uint32_t now)
{
    if (c->st == SDRC_OFF || c->st == SDRC_GONE || c->st == SDRC_FAILED) return;
    feed_ctx_t f = { c, now };
    sdr_rx_feed(&c->rx, p, n, on_event, &f);
}

static uint32_t reply_ms(const sdr_client_t *c)
{
    return (!strncmp(c->cmd, "FREQ ", 5) || !strncmp(c->cmd, "BANDWIDTH ", 10)) ? TUNE_MS : REPLY_MS;
}

void sdrc_tick(sdr_client_t *c, uint32_t now)
{
    uint32_t since = now - c->sent_ms;
    switch (c->st) {
    case SDRC_SYNC: {
        const uint32_t every = c->usb_busy                                 ? SYNC_BUSY_MS
                               : c->fast_ms && now - c->t_begin < c->fast_ms ? SYNC_FAST_MS
                                                                           : SYNC_EVERY_MS;
        if (since < every) return;
        if (!c->usb_busy && now - c->begin_ms > (c->find_ms ? c->find_ms : FIND_MS)) {
            c->st = SDRC_FAILED;
            set_err(c, "ESP-SDR does not answer on the link");
            return;
        }
        sync_send(c, now);
        return;
    }
    case SDRC_HELLO:
    case SDRC_SETUP:
    case SDRC_RELEASING:
        if (since > reply_ms(c)) resync(c, now, "no reply");
        return;
    case SDRC_STARTING:
        if (since > START_MS) resync(c, now, "the spectrum did not start");
        return;
    case SDRC_REBOOTING:
        if (since > REPLY_MS) {
            if (c->tries++ < 1) send(c, now, "REBOOT");
            else c->st = SDRC_GONE;          /* the restart may have eaten the answer */
        }
        return;
    case SDRC_STREAM:
        if (now - c->last_frame_ms > STALL_MS) {
            resync(c, now, "the spectrum stalled");
            return;
        }
        if (c->goal || !c->run || cfg_moved(c)) stop_stream(c, now);
        return;
    case SDRC_STOPPING:
        if (since > STOP_MS) resync(c, now, "the stream's end was lost");
        return;
    case SDRC_IDLE:
        if (c->goal || c->run) next(c, now);
        return;
    default:
        return;
    }
}

void sdrc_config(sdr_client_t *c, const sdrc_cfg_t *cfg)
{
    c->want = *cfg;
}

void sdrc_run(sdr_client_t *c, bool on)
{
    c->run = on;
}

void sdrc_release(sdr_client_t *c)
{
    c->goal = 'R';
}

void sdrc_take(sdr_client_t *c, uint32_t now)
{
    c->goal = 0;
    if (c->st == SDRC_RELEASED || c->st == SDRC_RELEASING || c->st == SDRC_FAILED) {
        c->resyncs = 0;
        sdr_rx_reset(&c->rx);
        forget(c);
        c->st = SDRC_SYNC;
        c->begin_ms = now;
        sync_send(c, now);
    }
}

void sdrc_reboot(sdr_client_t *c)
{
    c->goal = 'B';
}

bool sdrc_fx_ok(const sdr_client_t *c)
{
    if (!c->caps_fx) return false;
    switch (c->st) {
    case SDRC_OFF:
    case SDRC_REBOOTING:                          /* REBOOT sent: the C5 about to restart */
    case SDRC_GONE:
    case SDRC_FAILED:
        return false;
    default:
        return true;                              /* quiet lines: between any two of the session's */
    }
}

bool sdrc_fx(sdr_client_t *c, const char *line, size_t n)
{
    if (!line || !n || !c->write || !sdrc_fx_ok(c)) return false;
    c->write(c->ctx, (const uint8_t *)line, n);   /* one write: whole between the session's lines */
    return true;
}

bool sdrc_found(const sdr_client_t *c)
{
    return c->info.family[0] != '\0';
}

/* ------------------------------------------------------------ the open, one line */
typedef struct {
    char *out;
    size_t cap, k;
    bool any;               /* a step written: the next one after a comma */
} text_t;

static void add(text_t *t, const char *fmt, ...)
{
    if (t->k + 1 >= t->cap) return;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(t->out + t->k, t->cap - t->k, fmt, ap);
    va_end(ap);
    if (w > 0) t->k = t->k + (size_t)w < t->cap ? t->k + (size_t)w : t->cap - 1;
}

static unsigned long ms_from(uint32_t from, uint32_t to)
{
    return (int32_t)(to - from) > 0 ? (unsigned long)(to - from) : 0ul;
}

/* A step from *prev to at, both having happened (*prev moves on to it); what: after its ms. */
static void add_step(text_t *t, uint32_t *prev, uint32_t at, const char *name, const char *what)
{
    if (!at || !*prev) return;
    add(t, "%s%s %lu%s", t->any ? ", " : " ", name, ms_from(*prev, at), what ? what : "");
    t->any = true;
    *prev = at;
}

size_t sdrc_open_text(const sdrc_open_t *o, const sdr_client_t *c, char *out, size_t cap)
{
    if (!out || !cap) return 0;
    out[0] = '\0';
    if (!o || !c || !o->start) return 0;
    text_t t = { out, cap, 0, false };
    const uint32_t end = o->shown ? o->shown : o->line ? o->line : c->t_frame ? c->t_frame : c->t_stream;
    add(&t, "open %lu ms:", end ? ms_from(o->start, end) : 0ul);
    if (o->map_age) {                         /* BOOT from the C5's last status, no asking */
        add(&t, " slots %lu s old%s", (unsigned long)(o->map_age / 1000u), o->again ? ", asked again" : "");
        t.any = true;
    }
    /* each step from the one before it: asking the C5, its BOOT, ESP-SDR coming up, the client's */
    uint32_t prev = o->look ? o->look : o->boot ? o->boot : c->t_begin;
    if (o->look) add_step(&t, &prev, o->boot ? o->boot : c->t_begin, "look", o->boot ? NULL : " (no answer)");
    if (o->boot) add_step(&t, &prev, o->boot_ok ? o->boot_ok : c->t_begin, "boot", o->boot_ok ? NULL : " (no answer)");
    char syncs[24];
    snprintf(syncs, sizeof(syncs), " (%u SYNC)", (unsigned)c->syncs);
    add_step(&t, &prev, c->t_found, "C5 up", syncs);
    add_step(&t, &prev, c->t_hello, "hello", NULL);
    add_step(&t, &prev, c->t_spec, "setup", NULL);
    add_step(&t, &prev, c->t_stream, "spec", NULL);
    add_step(&t, &prev, c->t_frame, "frame", NULL);
    add_step(&t, &prev, o->line, "line", NULL);
    add_step(&t, &prev, o->shown, "shown", NULL);
    if (c->start[0]) add(&t, "; ESP-SDR %s", c->start);
    return t.k;
}
