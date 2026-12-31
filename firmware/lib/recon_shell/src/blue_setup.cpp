/**
 * blue_setup.cpp - each firmware's SETUP pages on the Recon's screen: what
 * its web page did, with no AP (rb_modectl.h). Opened from the SETUP tile of
 * a running firmware's screen (app_blue.cpp); BACK (the last tile, or USR2)
 * returns there. Pages are the shared pager (ui_pages.h): 3 x 2 tiles, swipe
 * or USR1 for the next page. FOXHUNTER has its own screen (fox_hunt.cpp),
 * DETECTOR its menu of what it watches for (det_menu.cpp).
 *
 *   PCAP      SESSION (record / stop, pause, size, card), RADIO (lock / hop,
 *             channel, dwell, frame types), FILTER (BSSIDs, OUIs)
 *   BLE SNIFF SESSION, RADIO (scan window, interval, advert types)
 */
#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include "blue_setup.h"
#include "mode_ctl.h"
#include "rb_hooks.h"
#include "rb_modectl.h"
#include "shell.h"
#include "ui_pages.h"

extern bool pcapctl_running(void) __attribute__((weak));
extern bool snfctl_running(void) __attribute__((weak));

static void (*s_back)(void);
static bool s_on;
static ui_pager_t s_pager;

#define N(a) (int)(sizeof(a) / sizeof(a[0]))

static void t_back(void)
{
    s_on = false;
    /* the pager redraws the tapped tile when its page did not change: move
     * it off this page so nothing is drawn over the firmware's screen */
    s_pager.page = (s_pager.page + 1) % s_pager.count;   /* every setup has 2+ pages */
    if (s_back) s_back();
}

static void bytes_text(char *o, size_t n, uint32_t b)
{
    if (b < 1024) snprintf(o, n, "%lu B", (unsigned long)b);
    else if (b < 1024 * 1024) snprintf(o, n, "%lu KB", (unsigned long)(b / 1024));
    else snprintf(o, n, "%lu.%lu MB", (unsigned long)(b >> 20), (unsigned long)((b & 0xFFFFF) * 10 >> 20));
}

/* ======================================================== PCAP and SNIFF */
static int s_cap;                        /* 0 PCAP, 1 BLE SNIFF */

static void v_state(char *o, size_t n)
{
    RbCapStatus st;
    if (!cap_status(s_cap, &st)) { snprintf(o, n, "-"); return; }
    snprintf(o, n, "%s", !strcmp(st.state, "recording") ? "REC" : !strcmp(st.state, "paused") ? "PAUSED" :
                         !strcmp(st.state, "stopped") ? "STOPPED" : "IDLE");
}
static void t_rec(void)
{
    RbCapStatus st;
    if (!cap_status(s_cap, &st)) return;
    bool live = !strcmp(st.state, "recording") || !strcmp(st.state, "paused");
    if (live) {
        cap_session(s_cap, "stop");
        shell_toast("STOPPED  SAVING TO CARD", C_TITLE, 2000);
    } else {
        if (!strcmp(st.state, "stopped") && !ui_confirm("NEW SESSION")) return;   /* record wipes the last one */
        cap_session(s_cap, "record");
        shell_toast("RECORDING", C_RED, 1500);
    }
    shell_beep(live ? 900 : 1800, 60);
}
static void v_rec(char *o, size_t n)
{
    RbCapStatus st;
    if (!cap_status(s_cap, &st)) { snprintf(o, n, "-"); return; }
    bool live = !strcmp(st.state, "recording") || !strcmp(st.state, "paused");
    snprintf(o, n, "%s", live ? "TAP: STOP" : "TAP: REC");
}
static void v_pause(char *o, size_t n)
{
    RbCapStatus st;
    if (!cap_status(s_cap, &st)) { snprintf(o, n, "-"); return; }
    snprintf(o, n, "%s", !strcmp(st.state, "recording") ? "PAUSE" : !strcmp(st.state, "paused") ? "RESUME" : "-");
}
static void t_pause(void)
{
    RbCapStatus st;
    if (!cap_status(s_cap, &st)) return;
    if (!strcmp(st.state, "recording")) cap_session(s_cap, "pause");
    else if (!strcmp(st.state, "paused")) cap_session(s_cap, "resume");
}
static void v_size(char *o, size_t n)
{
    RbCapStatus st;
    if (!cap_status(s_cap, &st)) { snprintf(o, n, "-"); return; }
    bytes_text(o, n, st.bytes + st.bytes2);
}
static void v_frames(char *o, size_t n)
{
    RbCapStatus st;
    if (!cap_status(s_cap, &st)) { snprintf(o, n, "-"); return; }
    snprintf(o, n, "%lu/S", (unsigned long)st.pps);
}
static void v_card(char *o, size_t n) { modectl_sd_state(o, n); }

/* settings: tap steps through common values */
static int cfg_int(const char *key)
{
    char j[400];
    if (cap_get(s_cap, j, sizeof(j)) < 0) return -1;
    char k[24];
    snprintf(k, sizeof(k), "\"%s\":", key);
    const char *p = strstr(j, k);
    return p ? atoi(p + strlen(k)) : -1;
}
static bool cfg_hop(void)
{
    char j[400];
    return cap_get(s_cap, j, sizeof(j)) >= 0 && strstr(j, "\"mode\":\"hop\"");
}
static void set_int(const char *key, int v)
{
    char s[12];
    snprintf(s, sizeof(s), "%d", v);
    cap_set(s_cap, key, s);
}
static int next_of(const int *vals, int n, int cur)
{
    for (int i = 0; i < n; ++i) if (vals[i] > cur) return vals[i];
    return vals[0];
}
static void v_mode(char *o, size_t n) { snprintf(o, n, "%s", cfg_hop() ? "HOP" : "LOCK"); }
static void t_mode(void) { cap_set(s_cap, "mode", cfg_hop() ? "lock" : "hop"); }
static void v_chan(char *o, size_t n) { snprintf(o, n, "%d", cfg_int("chan")); }
static void t_chan(void) { int c = cfg_int("chan"); set_int("chan", c >= 14 || c < 1 ? 1 : c + 1); }
static void v_dwell(char *o, size_t n) { snprintf(o, n, "%d MS", cfg_int("dwell")); }
static void t_dwell(void)
{
    static const int k[] = { 100, 200, 300, 500, 1000, 2000 };
    set_int("dwell", next_of(k, N(k), cfg_int("dwell")));
}
static void v_ft(char *o, size_t n)
{
    int m = cfg_int("ftmask");
    snprintf(o, n, "%s", m == 7 ? "ALL" : m == 1 ? "MGMT" : m == 5 ? "MGMT+DATA" : m == 4 ? "DATA" : m == 3 ? "MGMT+CTRL" : "CUSTOM");
}
static void t_ft(void)
{
    static const int k[] = { 7, 1, 5, 4, 3 };
    int m = cfg_int("ftmask"), i = 0;
    while (i < N(k) && k[i] != m) i++;
    set_int("ftmask", k[(i + 1) % N(k)]);
}
static void t_reset(void)
{
    if (!ui_confirm("RESET SETTINGS")) return;
    cap_set(s_cap, "reset", NULL);
    shell_toast("SETTINGS RESET", C_TITLE, 1500);
}
static char s_kbKey[8];
static void kb_list_done(const char *text, bool ok)
{
    if (ok) cap_set(s_cap, s_kbKey, text[0] ? text : "-");
    ui_pager_draw(&s_pager);
}
static void kb_list(const char *key, const char *title)
{
    char j[400], cur[260] = "";
    strlcpy(s_kbKey, key, sizeof(s_kbKey));
    if (cap_get(s_cap, j, sizeof(j)) >= 0) {
        char k[16];
        snprintf(k, sizeof(k), "\"%s\":\"", key);
        if (const char *p = strstr(j, k)) {
            p += strlen(k);
            const char *e = strchr(p, '"');
            if (e) snprintf(cur, sizeof(cur), "%.*s", (int)(e - p), p);
        }
    }
    ui_kb_open(title, cur, 120, kb_list_done);
}
static void v_list(const char *key, char *o, size_t n)
{
    char j[400];
    char k[16];
    snprintf(k, sizeof(k), "\"%s\":\"", key);
    const char *p = cap_get(s_cap, j, sizeof(j)) >= 0 ? strstr(j, k) : NULL;
    if (!p || p[strlen(k)] == '"') { snprintf(o, n, "ALL"); return; }
    p += strlen(k);
    int cnt = 1;
    for (const char *q = p; *q && *q != '"'; q++) if (*q == ',') cnt++;
    snprintf(o, n, "%d SET", cnt);
}
static void v_bssids(char *o, size_t n) { v_list("bssids", o, n); }
static void t_bssids(void) { kb_list("bssids", "BSSIDS, COMMAS"); }
static void v_ouis(char *o, size_t n) { v_list("ouis", o, n); }
static void t_ouis(void) { kb_list("ouis", "OUIS, COMMAS"); }
static void v_win(char *o, size_t n) { snprintf(o, n, "%d MS", cfg_int("window")); }
static void t_win(void)
{
    static const int k[] = { 30, 50, 100, 200, 500 };
    set_int("window", next_of(k, N(k), cfg_int("window")));
}
static void v_int(char *o, size_t n) { snprintf(o, n, "%d MS", cfg_int("interval")); }
static void t_int(void)
{
    static const int k[] = { 100, 200, 300, 500, 1000 };
    set_int("interval", next_of(k, N(k), cfg_int("interval")));
}
static void v_adv(char *o, size_t n)
{
    int m = cfg_int("ftmask");
    snprintf(o, n, "%s", m == 0x7F || m == 0xFF ? "ALL" : (m & 0x60) == 0x20 ? "PUBLIC" : (m & 0x60) == 0x40 ? "RANDOM" :
                         (m & 0x1F) == 0x08 ? "SCAN RSP" : "CUSTOM");
}
static void t_adv(void)
{
    static const int k[] = { 0x7F, 0x3F, 0x5F, 0x68 };   /* all, public only, random only, scan responses */
    int m = cfg_int("ftmask"), i = 0;
    while (i < N(k) && k[i] != m) i++;
    set_int("ftmask", k[(i + 1) % N(k)]);
}

static const ui_row_t k_cap_sess[] = {
    { "SESSION", v_state, NULL }, { "RECORD", v_rec, t_rec }, { "PAUSE", v_pause, t_pause },
    { "SIZE", v_size, NULL },     { "CARD", v_card, NULL },  { "< BACK", NULL, t_back },
};
static const ui_row_t k_pcap_radio[] = {
    { "CHANNELS", v_mode, t_mode }, { "LOCK CHANNEL", v_chan, t_chan }, { "HOP DWELL", v_dwell, t_dwell },
    { "FRAMES", v_ft, t_ft },       { "RESET", NULL, t_reset },         { "< BACK", NULL, t_back },
};
static const ui_row_t k_pcap_filter[] = {
    { "BSSIDS", v_bssids, t_bssids }, { "OUIS", v_ouis, t_ouis }, { "RATE", v_frames, NULL }, { "< BACK", NULL, t_back },
};
static const ui_row_t k_snf_radio[] = {
    { "SCAN WINDOW", v_win, t_win }, { "INTERVAL", v_int, t_int }, { "ADVERTS", v_adv, t_adv },
    { "RATE", v_frames, NULL },      { "RESET", NULL, t_reset },  { "< BACK", NULL, t_back },
};
static const ui_page_t k_pcap[] = {
    { "SESSION", k_cap_sess, N(k_cap_sess), NULL },
    { "RADIO", k_pcap_radio, N(k_pcap_radio), NULL },
    { "FILTER", k_pcap_filter, N(k_pcap_filter), NULL },
};
static const ui_page_t k_snf[] = {
    { "SESSION", k_cap_sess, N(k_cap_sess), NULL },
    { "RADIO", k_snf_radio, N(k_snf_radio), NULL },
};

/* ================================================================== the app */
bool blue_setup_has(const char *id)
{
    return !strcmp(id, "pcap") || !strcmp(id, "blesniff");
}

bool blue_setup_ready(const char *id)
{
    if (!strcmp(id, "pcap")) return pcapctl_running && pcapctl_running();
    if (!strcmp(id, "blesniff")) return snfctl_running && snfctl_running();
    return false;
}

void blue_setup_open(const char *id, const char *title, void (*back)(void))
{
    s_back = back;
    s_on = true;
    s_pager.app = title;
    s_pager.page = 0;
    if (!strcmp(id, "pcap")) { s_cap = 0; s_pager.pages = k_pcap; s_pager.count = N(k_pcap); }
    else { s_cap = 1; s_pager.pages = k_snf; s_pager.count = N(k_snf); }
    ui_pager_draw(&s_pager);
}

bool blue_setup_active(void) { return s_on; }
void blue_setup_redraw(void)
{
    if (s_on) ui_pager_draw(&s_pager);
}
void blue_setup_close(void)
{
    if (ui_kb_active()) ui_kb_abort();
    s_on = false;
}

void blue_setup_tick(void)
{
    if (!s_on || ui_kb_active()) return;
    ui_pager_tick(&s_pager);
}

bool blue_setup_touch(touch_event_t ev, int x, int y)
{
    if (ui_kb_active()) return ui_kb_touch(ev, x, y);
    return ui_pager_touch(&s_pager, ev, x, y);
}

bool blue_setup_back(void)
{
    if (!s_on) return false;
    t_back();
    return true;
}

bool blue_setup_button(int btn)
{
    if (ui_kb_active()) return true;
    if (btn == 1) { t_back(); return true; }
    return ui_pager_button(&s_pager, btn);
}

/* What the SETUP tile on the firmware's screen says. */
void blue_setup_summary(const char *id, char *o, size_t n, uint16_t *col)
{
    *col = C_WHITE;
    if (!blue_setup_ready(id)) { snprintf(o, n, "-"); *col = C_DIM; return; }
    RbCapStatus st;
    cap_status(!strcmp(id, "pcap") ? 0 : 1, &st);
    if (!strcmp(st.state, "recording")) {
        char b[16];
        bytes_text(b, sizeof(b), st.bytes + st.bytes2);
        snprintf(o, n, "REC %s", b);
        *col = C_RED;
    } else {
        snprintf(o, n, "%s", !strcmp(st.state, "paused") ? "PAUSED" : !strcmp(st.state, "stopped") ? "STOPPED" : "READY");
    }
}
