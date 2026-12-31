/**
 * app_capture.cpp - PCAP: every radio at once (rb_capture.h) on screen, the
 * one capture module (the old PCAP, BLE SNIFF and CAPTURE in one).
 *
 * The C5's Wi-Fi (2.4 and 5 GHz), 802.15.4 and Bluetooth adverts, beside the
 * mesh and whatever mode runs. The screen is the data:
 *   header    CAPTURE, ON and packets a second (green) or OFF
 *   a strip   per radio: packets since it went on, and the last second
 *   the rest  the newest packets, newest first: radio, channel, RSSI, type,
 *             length; under it the source and the SSID or name. A held
 *             button zooms them (ui_zoom.h): bigger, fewer; zoomed in, the length
 *             goes at the last step and a name takes its address's place
 * USR1 or a tap on the header's left switches it on / off (`cap on|off`).
 * MENU (the header's right): on / off, RADIOS (Wi-Fi 2.4, Wi-Fi 5, Zigbee,
 * BLE, each in or out), the 2.4 GHz channel (hop or lock), frame types,
 * dwell, PKT lines a second, the file. Its title (or a swipe right on its
 * first page) comes back.
 * Every packet goes to the card's /pcap/cap-NNNN.pcapng (or the first 1 MB
 * to memory, ring:cap); the rows are the PKT lines, at most `cap rate` a
 * second.
 */
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "c5_coscan.h"
#include "link_proto.h"
#include "rb_capture.h"
#include "rb_mesh.h"
#include "shell.h"
#include "ui_bar.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ui_pages.h"
#include "ui_zoom.h"

static bool s_menu;

#define STRIP_Y (UI_HDR_H + 2)
#define STRIP_H 30
#define BOX_Y   (STRIP_Y + STRIP_H + 2)    /* where the packets go, 52 .. 146: above the bottom bar */
#define BOX_H   (UI_BODY_H - BOX_Y)
#define LIST_Y  (BOX_Y + 3)
#define LIST_ROOM  (UI_BODY_H - 1 - LIST_Y)   /* the rows share it: 3 zoomed out */
#define ROW_H   26
#define TEXT_R  (LCD_W - 10)               /* where a row's text ends */

static ui_zoom_t s_zoom;                   /* the packets' zoom, for the session */
/* A packet's row at each zoom level: where line 1 starts after the radio's
 * tag, whether the length shows on its right, where line 2 starts. Level 0
 * is the row as it always was. */
static const struct { int16_t x1, len, x2; } k_pz[UZ_LEVELS] = {
    { 44, 1, 44 },
    { 56, 1, 8 },
    { 68, 0, 8 },
};
static_assert(UZ_LEVELS == 3, "a row layout per zoom level");

static uint32_t s_seq = ~0u, s_drawMs;
static uint32_t s_shownTot;
static bool s_shownOn;

static const char *const k_tag[4] = { "W2", "W5", "ZB", "BLE" };
static const char *const k_name[4] = { "2.4G", "5G", "15.4", "BLE" };


static void upper(char *s)
{
    for (; *s; ++s)
        if (*s >= 'a' && *s <= 'z') *s -= 32;
}

/* t whole: at size s, or the largest smaller size (not under 2) at which it fits w, on the
 * middle of a size-s line. */
static void text_fit(ui_canvas_t *c, int x, int y, const char *t, int s, int w, uint16_t col)
{
    int f = ui_fit(t, w, s);
    if (f < 2) f = 2;
    uc_text(c, x, y + (5 * s - 5 * f) / 2, t, f, col);
}

static void draw(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    bool on = rb_cap_on();
    uint32_t tot[4], last[4], sum = 0, all = 0;
    rb_cap_counts(tot, last);
    for (int i = 0; i < 4; ++i) sum += last[i], all += tot[i];

    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    char right[24];
    if (on) snprintf(right, sizeof right, "ON %lu/S", (unsigned long)sum);
    else snprintf(right, sizeof right, "OFF");
    ui_header(c, "PCAP", "", "", C_WHITE);
    uc_text(c, UI_SAFE_X + shell_text_w("PCAP", 2) + 8, 4, right, 2, on ? C_ACCENT : C_DIM);     /* on / off */
    uc_text_r(c, LCD_W - UI_SAFE_X, 4, "MENU", 2, C_CYAN);

    /* per radio: total big, the last second small; its name in the accent, no bar down the side */
    const int cw = (LCD_W - 8 - 3 * 4) / 4;
    for (int i = 0; i < 4; ++i) {
        int x = 4 + i * (cw + 4);
        bool in = rb_cap_cfg().radios & (1 << i);
        ui_block(c, x, STRIP_Y, cw, STRIP_H, in ? UI_NORMAL : UI_OFF);
        uc_text(c, x + 6, STRIP_Y + 4, k_name[i], 2, in ? C_ACCENT : C_DIM);
        /* the total whole (thousands from 100000); in thousands too, then without the last
         * second, where both would not go side by side */
        char v[16], ls[12] = "";
        if (on && last[i]) snprintf(ls, sizeof ls, "%lu", (unsigned long)last[i]);
        const int room = cw - 16;                     /* 6 px in, 4 px from the right, 6 between */
        if (tot[i] >= 100000) snprintf(v, sizeof v, "%luK", (unsigned long)(tot[i] / 1000));
        else snprintf(v, sizeof v, "%lu", (unsigned long)tot[i]);
        if (ls[0] && shell_text_w(v, 2) + shell_text_w(ls, 2) > room && tot[i] >= 1000 && tot[i] < 100000)
            snprintf(v, sizeof v, "%luK", (unsigned long)(tot[i] / 1000));
        if (ls[0] && shell_text_w(v, 2) + shell_text_w(ls, 2) > room) ls[0] = 0;
        uc_text(c, x + 6, STRIP_Y + 17, in ? v : "OUT", 2, in ? C_WHITE : C_DIM);
        if (ls[0]) uc_text_r(c, x + cw - 4, STRIP_Y + 17, ls, 2, C_CYAN);
    }

    /* the newest packets, at the list's zoom, sharing the box's height; every text whole, a
     * size smaller (not under 2) where a long one needs it */
    const uz_rows_t m = uz_rows(&s_zoom, 2, ROW_H, 2, LIST_ROOM, true);
    const int s = m.s, l1y = uz_line_y(&m, 0, 0), l2 = uz_line_y(&m, 13, 1);
    const auto &z = k_pz[m.level];
    int rows = m.rows, shown = 0;
    RbCapRow r;
    for (int i = 0; i < rows && rb_cap_row(i, &r); ++i, ++shown) {
        int y = LIST_Y + i * m.row_h;
        if (i) uc_fill(c, UI_SAFE_X, y - 2, LCD_W - 2 * UI_SAFE_X, 1, C_DARK);
        char l1[48], t[16], len[12];
        strlcpy(t, r.t[0] ? r.t : "?", sizeof t);
        upper(t);
        uc_text(c, 8, y + l1y, k_tag[r.r & 3], s, C_ACCENT);   /* the radio, in the theme's accent */
        snprintf(l1, sizeof l1, "CH%u %d %s", r.ch, r.rssi, t);
        int w1 = TEXT_R - z.x1;                    /* the length on the right while line 1 fits beside it */
        if (z.len) {
            snprintf(len, sizeof len, "%uB", r.len);
            int wl = shell_text_w(len, s) + 4 * s;
            if (ui_fit(l1, w1 - wl, s) >= 2) {
                uc_text_r(c, TEXT_R, y + l1y, len, s, C_DIM);
                w1 -= wl;
            }
        }
        text_fit(c, z.x1, y + l1y, l1, s, w1, C_WHITE);
        char nm[34];
        strlcpy(nm, r.name, sizeof nm);
        upper(nm);
        const int w2 = TEXT_R - z.x2, xn = z.x2 + shell_text_w(r.addr, s) + 4 * s;
        /* zoomed in, or too long to go beside the address: the name in the address's place */
        if (nm[0] && (m.level || shell_text_w(nm, s) > TEXT_R - xn)) {
            text_fit(c, z.x2, y + l2, nm, s, w2, C_WHITE);
            continue;
        }
        text_fit(c, z.x2, y + l2, r.addr, s, w2, C_DIM);
        if (nm[0]) uc_text(c, xn, y + l2, nm, s, C_WHITE);
    }
    if (!shown) {                                  /* nothing yet: say what to do, brightly */
        int y = BOX_Y + (BOX_H - 28) / 2;
        if (on) {
            uc_text_c(c, 0, LCD_W, y, coscan_c5_image() == COSCAN_IMG_SCAN ? "LISTENING ON EVERY RADIO" : "THE SCANNER IS STARTING", 2, C_WHITE);
            uc_text_c(c, 0, LCD_W, y + 18, "PACKETS SHOW HERE", 2, C_WHITE);
        } else {
            uc_text_c(c, 0, LCD_W, y, "USR1 OR TAP PCAP TO START", 2, C_WHITE);
            uc_text_c(c, 0, LCD_W, y + 18, all ? "THE LAST RUN STAYS IN RING:CAP" : "WIFI 2.4 + 5, 15.4 AND BLE", 2, C_WHITE);
        }
    }
    ui_push_all();
    s_seq = rb_cap_seq();
    s_shownTot = all;
    s_shownOn = on;
}

static void toggle(void)
{
    bool on = !rb_cap_on();
    rb_cap_set(on);
    shell_toast(rb_cap_on() ? "CAPTURE ON" : on ? "CAPTURE: NO MEMORY" : "CAPTURE OFF",
                rb_cap_on() ? C_ACCENT : C_TITLE, 1200);
    shell_beep(rb_cap_on() ? 1800 : 900, 50);
    draw();
}

/* ------------------------------------------------------------ the menu */
static void setCfg(const char *verb) { rbmesh_console_line(verb); }   /* the console's path: CAPCFG goes out */
static void v_on(char *o, size_t n) { snprintf(o, n, "%s", rb_cap_on() ? "ON" : "OFF"); }
static void t_on(void) { rbmesh_console_line(rb_cap_on() ? "cap off" : "cap on"); }
template <int B> static void v_radio(char *o, size_t n) { snprintf(o, n, "%s", rb_cap_cfg().radios & (1 << B) ? "IN" : "OUT"); }
template <int B> static void t_radio(void)
{
    static const char *const nm[4] = { "w2", "w5", "zb", "ble" };
    char c[24];
    snprintf(c, sizeof c, "cap radio %s %d", nm[B], rb_cap_cfg().radios & (1 << B) ? 0 : 1);
    setCfg(c);
}
static const ui_mrow_t k_radios[] = {
    { "WI-FI 2.4 GHZ", v_radio<0>, t_radio<0>, NULL },
    { "WI-FI 5 GHZ", v_radio<1>, t_radio<1>, NULL },
    { "ZIGBEE / 802.15.4", v_radio<2>, t_radio<2>, NULL },
    { "BLE ADVERTS", v_radio<3>, t_radio<3>, NULL },
};
static const ui_menu_t k_mradios = { "RADIOS", k_radios, 4 };
static void v_radios(char *o, size_t n)
{
    static const char *const nm[4] = { "2.4", "5", "ZB", "BLE" };
    int l = 0;
    o[0] = 0;
    for (int i = 0; i < 4; ++i)
        if (rb_cap_cfg().radios & (1 << i)) l += snprintf(o + l, n - l, "%s%s", l ? " " : "", nm[i]);
    if (!l) snprintf(o, n, "NONE");
}
static void v_ch(char *o, size_t n)
{
    if (rb_cap_cfg().lock) snprintf(o, n, "LOCK %u", rb_cap_cfg().lock);
    else snprintf(o, n, "HOP");
}
static void t_ch(void)
{
    char c[20];
    int l = (rb_cap_cfg().lock + 1) % 14;          /* HOP, 1 .. 13 */
    if (l) snprintf(c, sizeof c, "cap ch %d", l);
    else snprintf(c, sizeof c, "cap ch hop");
    setCfg(c);
}
static void v_ft(char *o, size_t n)
{
    uint8_t f = rb_cap_cfg().ft;
    if (f == 7) snprintf(o, n, "ALL");
    else snprintf(o, n, "%s%s%s", f & LINK_FT_MGMT ? "MGMT " : "", f & LINK_FT_CTRL ? "CTRL " : "", f & LINK_FT_DATA ? "DATA" : "");
}
static void t_ft(void)
{
    static const char *const seq[] = { "mcd", "m", "md", "d", "c" };
    static const uint8_t val[] = { 7, LINK_FT_MGMT, LINK_FT_MGMT | LINK_FT_DATA, LINK_FT_DATA, LINK_FT_CTRL };
    int i = 0;
    while (i < 5 && val[i] != rb_cap_cfg().ft) i++;
    char c[16];
    snprintf(c, sizeof c, "cap ft %s", seq[(i + 1) % 5]);
    setCfg(c);
}
static void v_dwell(char *o, size_t n) { snprintf(o, n, "%u MS", rb_cap_cfg().dwell); }
static void t_dwell(void)
{
    static const uint16_t d[] = { 100, 250, 500, 1000 };
    int i = 0;
    while (i < 4 && d[i] != rb_cap_cfg().dwell) i++;
    char c[20];
    snprintf(c, sizeof c, "cap dwell %u", d[(i + 1) % 4]);
    setCfg(c);
}
static void v_file(char *o, size_t n) { snprintf(o, n, "%s", rb_cap_file()[0] ? rb_cap_file() : "MEMORY (RING:CAP)"); }
static void t_back(void) { s_menu = false; draw(); }
static const ui_mrow_t k_root[] = {
    { "CAPTURE", v_on, t_on, NULL },
    { "RADIOS", v_radios, NULL, &k_mradios },
    { "2.4 GHZ CHANNEL", v_ch, t_ch, NULL },
    { "WI-FI FRAMES", v_ft, t_ft, NULL },
    { "DWELL A CHANNEL", v_dwell, t_dwell, NULL },
    { "FILE", v_file, NULL, NULL },
    { "BACK TO PACKETS", NULL, t_back, NULL },
};
static const ui_menu_t k_mroot = { "MENU", k_root, sizeof k_root / sizeof k_root[0] };

static void cap_enter(void) { s_menu = false; draw(); }

static void cap_tick(void)
{
    if (ui_kb_active()) return;
    if (s_menu) { ui_menu_tick(); return; }
    if (ui_zoom_poll(&s_zoom, NULL) == UZ_STEP) { draw(); return; }   /* a held button: the packets zoom */
    uint32_t now = millis();
    if (now - s_drawMs < 250) return;              /* four frames a second at most */
    uint32_t tot[4], last[4], all = 0;
    rb_cap_counts(tot, last);
    for (int i = 0; i < 4; ++i) all += tot[i];
    if (rb_cap_seq() != s_seq || all != s_shownTot || rb_cap_on() != s_shownOn || now - s_drawMs > 1000) {
        s_drawMs = now;
        draw();
    }
}

static bool cap_touch(touch_event_t ev, int x, int y)
{
    if (s_menu) {
        if (ui_menu_depth() == 0 && ((ev == TOUCH_TAP && y < UI_HDR_H + 2) || (ev == TOUCH_SWIPE_RIGHT && ui_menu_page() == 0))) {
            s_menu = false;
            shell_beep(900, 20);
            draw();
            return true;
        }
        return ui_menu_touch(ev, x, y);
    }
    if (ev == TOUCH_TAP && y < UI_HDR_H + 2 && x > LCD_W - 90) {
        s_menu = true;
        ui_menu_open(&k_mroot);
        shell_beep(1600, 15);
        ui_menu_draw();
        return true;
    }
    if (ev == TOUCH_TAP && y < UI_HDR_H + 2) {
        toggle();
        return true;
    }
    return ev == TOUCH_TAP || ev == TOUCH_HOLD;
}

static bool cap_button(int btn, bool long_press)
{
    (void)long_press;
    if (s_menu) return ui_menu_button(btn);
    if (btn == 0) {
        toggle();
        return true;
    }
    return false;
}

/* Back one level: a submenu to its menu, the menu to the capture's screen (PCAP's top). */
static bool cap_back(void)
{
    if (!s_menu) return false;
    if (ui_menu_depth() > 0) ui_menu_back();
    else t_back();
    return true;
}

const App k_app_capture = { "PCAP", cap_enter, NULL, cap_tick, cap_touch, cap_button, false, false, NULL, cap_back };
