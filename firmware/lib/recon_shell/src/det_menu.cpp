/**
 * det_menu.cpp - DETECTOR's menu: what it watches for (det_menu.h).
 *
 * The buttons are made on the fly (ui_menu dyn): a row's value is read right after the row is
 * made, so s_last tells v_row whose value it is, and an action reads its row from
 * ui_menu_index(). Eight a page (4 x 2 of 75 x 61): every label goes in two lines of 8.
 */
#include "det_menu.h"

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include "rb_modectl.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ui_pages.h"

/* weak: an image without the Detector links (they are its, mode_detector.cpp) */
extern bool det_running(void) __attribute__((weak));
extern int det_preset_state(const char *name) __attribute__((weak));
extern int det_preset_remove(const char *name) __attribute__((weak));
extern int det_preset_all(bool on) __attribute__((weak));
extern int det_other_filters(void) __attribute__((weak));
extern int det_clear_others(void) __attribute__((weak));
extern bool det_beep(void) __attribute__((weak));
extern void det_set_beep(bool on) __attribute__((weak));
extern int rb_det_preset(const char *name) __attribute__((weak));

/* The presets in the menu's order: page 1 the eight that are surveillance and tracking gear (on
 * in a first run), VEHICLES (off then: every Tesla's phone key) first on page 2, MESHTASTIC
 * (LoRa nodes by their Bluetooth advert, off then too: one's own nodes set it off all day) after
 * it. name = the Detector's own
 * (`det preset <name>`, the phone's Detect tab); btn = the label on its button where the name
 * has no break within 8 characters (MESHTASTIC went to size 1 there). */
static const struct { const char *name, *label, *btn; } k_pre[] = {
    { "axon", "AXON", NULL },
    { "police", "POLICE GEAR", NULL },
    { "ipro", "I-PRO", NULL },
    { "meta", "META GLASSES", NULL },
    { "wearables", "WEARABLE CAMS", NULL },
    { "drones", "DRONES", NULL },
    { "trackers", "TRACKERS", NULL },
    { "flipper", "FLIPPER", NULL },
    { "vehicles", "VEHICLES", NULL },
    { "meshtastic", "MESHTASTIC", "MESH-TASTIC" },
};
#define NPRE ((int)(sizeof k_pre / sizeof k_pre[0]))
enum { K_ALLON = NPRE, K_ALLOFF, K_BEEP, K_OTHERS, K_BACK };

static bool s_on, s_closing;
static void (*s_back)(void);
static int s_last;                          /* the kind of the row made last (its value follows) */

static bool running(void) { return det_running && det_running(); }
static int pre_state(int i) { return running() && det_preset_state ? det_preset_state(k_pre[i].name) : -1; }
static int others(void) { return running() && det_other_filters ? det_other_filters() : 0; }

bool det_menu_has(const char *id) { return id && !strcmp(id, "detector"); }

/* Row i of the menu as what it is: a preset (0 .. NPRE-1) or a K_*; -1 past the end. The
 * filters that are no preset's have a button only while there are some. */
static int kind_at(int i)
{
    if (i < 0) return -1;
    if (i < NPRE) return i;
    int k = K_ALLON + (i - NPRE);
    if (k >= K_OTHERS && others() <= 0) k++;
    return k <= K_BACK ? k : -1;
}

static void v_row(char *o, size_t n)
{
    int k = s_last;
    o[0] = 0;
    if (k >= 0 && k < NPRE) {
        int st = pre_state(k);
        snprintf(o, n, "%s", st < 0 ? "-" : st ? "ON" : "OFF");
    } else if (k == K_BEEP) {
        snprintf(o, n, "%s", !running() ? "-" : det_beep && det_beep() ? "ON" : "OFF");
    } else if (k == K_OTHERS) {
        snprintf(o, n, "%d", others());
    }
}

static void close_now(void)
{
    s_on = s_closing = false;
    ui_confirm_cancel();
    if (s_back) s_back();
}

/* -4: the Detector's scan would not stop for the change (a report still being handed over),
 * and nothing changed: say so, the next tap tries again. */
static bool busy(int r)
{
    if (r != -4) return false;
    shell_toast("BUSY, TAP AGAIN", C_TITLE, 1500);
    return true;
}

static void t_row(void)
{
    int k = kind_at(ui_menu_index());
    if (k == K_BACK) {                       /* shut on the next pass: the menu still sends this tap's button */
        s_closing = true;
        return;
    }
    if (!running()) {
        shell_toast("START DETECTOR FIRST", C_TITLE, 1500);
        return;
    }
    if (k >= 0 && k < NPRE) {
        bool on = pre_state(k) == 1;
        int r = on ? det_preset_remove(k_pre[k].name) : rb_det_preset ? rb_det_preset(k_pre[k].name) : -1;
        if (!busy(r)) shell_beep(on ? 900 : 1800, 30);
        return;
    }
    switch (k) {
    case K_ALLON:
        if (!busy(det_preset_all(true))) shell_beep(1800, 40);
        break;
    case K_ALLOFF:
        if (!ui_confirm("ALL OFF")) return;  /* yellow, TAP AGAIN, for 3 s */
        if (!busy(det_preset_all(false))) shell_beep(900, 40);
        break;
    case K_BEEP:
        det_set_beep(!det_beep());
        shell_beep(1600, 30);
        break;
    case K_OTHERS: {
        if (!ui_confirm("CLEAR THEM")) return;
        int n = det_clear_others();
        if (busy(n)) break;
        char t[32];
        snprintf(t, sizeof t, "%d FILTER%s CLEARED", n, n == 1 ? "" : "S");
        shell_toast(t, C_TITLE, 1500);
        break;
    }
    }
}

static bool row_dyn(int i, ui_mrow_t *o)
{
    int k = kind_at(i);
    if (k < 0) return false;
    s_last = k;
    static const char *const k_lab[] = { "ALL ON", "ALL OFF", "BEEP", "OTHER FILTERS", "BACK TO THE LIST" };
    const char *label = k < NPRE ? (k_pre[k].btn ? k_pre[k].btn : k_pre[k].label) : k_lab[k - K_ALLON];
    bool val = k < NPRE || k == K_BEEP || k == K_OTHERS;
    *o = { label, val ? v_row : NULL, t_row, NULL };
    return true;
}

static const ui_menu_t k_root = { "WATCH FOR", NULL, 0, NULL, 0, row_dyn, NULL, NULL, 8 };

void det_menu_open(void (*back)(void))
{
    s_back = back;
    s_on = true;
    s_closing = false;
    shell_drag_area(0, 0, 0, 0);             /* swipes are the menu's: no list under it */
    ui_menu_open(&k_root);
}

bool det_menu_active(void) { return s_on; }

void det_menu_close(void)
{
    if (!s_on) return;
    s_on = s_closing = false;
    ui_confirm_cancel();
}

void det_menu_redraw(void)
{
    if (s_on) ui_menu_draw();
}

void det_menu_tick(void)
{
    if (!s_on) return;
    if (s_closing) {
        close_now();
        return;
    }
    ui_menu_tick();
}

bool det_menu_touch(touch_event_t ev, int x, int y)
{
    if (!s_on) return false;
    if (s_closing) return true;
    /* back: the header, or a swipe right on the first page */
    if ((ev == TOUCH_TAP && y < UI_HDR_H + 2) || (ev == TOUCH_SWIPE_RIGHT && ui_menu_page() == 0)) {
        shell_beep(900, 20);
        close_now();
        return true;
    }
    return ui_menu_touch(ev, x, y);
}

bool det_menu_back(void)
{
    if (!s_on) return false;
    if (s_closing) return true;
    if (ui_menu_depth() > 0) ui_menu_back();
    else close_now();
    return true;
}

bool det_menu_button(int btn)
{
    if (!s_on) return false;
    if (s_closing) return true;
    return ui_menu_button(btn);
}

int det_watch_names(const char **out, int max, int *oth)
{
    int n = 0;
    *oth = 0;
    if (!running()) return 0;
    for (int i = 0; i < NPRE && n < max; ++i)
        if (pre_state(i) == 1) out[n++] = k_pre[i].label;
    *oth = others();
    return n;
}

void det_watch_summary(char *o, size_t n, uint16_t *col)
{
    const char *names[NPRE];
    int oth = 0, k = det_watch_names(names, NPRE, &oth);
    *col = C_WHITE;
    if (k) snprintf(o, n, "%d PRESET%s", k, k == 1 ? "" : "S");
    else if (oth > 0) snprintf(o, n, "%d FILTER%s", oth, oth == 1 ? "" : "S");
    else {
        snprintf(o, n, "NOTHING");
        *col = C_TITLE;
    }
}
