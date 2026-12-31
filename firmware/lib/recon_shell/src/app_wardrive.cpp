/**
 * app_wardrive.cpp - WARDRIVE: the wardriver's own screen, like the phone
 * app's wardrive page.
 *
 * At the top, under the header, the session's totals: the devices found
 * since NEW SESSION, each counted once, by kind: 2.4G and 5G (Wi-Fi by its
 * band), BLE and ZB (map_session_totals, past the list's 512).
 *
 * The list: every device found this session (map_points.h), one row each,
 * in columns NAME (alias, SSID or BLE name, else the address), TYPE (WIFI
 * BLE ZB), CH, RSSI (the latest), SEC (Wi-Fi security, in the app's colours)
 * and AGO (last heard). Tap a column's name to sort by it, again to turn the
 * order round. Drag the list up / down: away from the top it holds still and
 * the header counts what came in since (+N NEW); back at the top it streams
 * again. Tap a row for everything about the device (NAME IT on the header's
 * right, linked with the app's names).
 *
 * Two pages, a swipe left or right from one to the other: the list, and
 * the wardriving map (DASH's MAP as this module's page, app_dash.cpp
 * dash_embed_map): every device placed this session, as it comes in, with
 * you in the middle when there is a fix (+ / - and pinch zoom, a drag that
 * is not sideways pans, ME follows). A pull down from the top, on either
 * page, is the settings (the menu); so is MENU (the header's right).
 * The menu: wardrive on / off, SESSION ON MAP
 * (the MAP shows every device placed this session as it comes in, following
 * you), what to show (kind, security, band), search, sort, the map of finds,
 * a new session (and how long this one has run), the 2.4 GHz channels,
 * counts and GPS. A tap on the menu's title (or a swipe
 * right on its first page) comes back to the list.
 *
 * The top button held zooms the list in (ui_zoom.h): bigger rows, fewer on
 * the screen (the kind and the channel, then the security, give their room
 * to the name); the bottom one held zooms it back out to the table as it
 * always was.
 *
 * Buttons: the bottom one pages down, the top one back to the top (or out of
 * a detail); twice, the shell's (shell.cpp). One accent, white text, flat.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <esp_heap_caps.h>

#include "apps.h"
#include "launcher.h"
#include "map_points.h"
#include "map_tiles.h"
#include "rb_dash.h"
#include "rb_gps.h"
#include "rb_mesh.h"
#include "rb_wardrive.h"
#include "shell.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ui_pages.h"
#include "ui_zoom.h"
#include "ui_bar.h"

#define TOT_Y  UI_GY0                              /* the session's totals: a read-out under the header */
#define TOT_H  16
#define COL_Y  (TOT_Y + TOT_H + 3)
#define COL_H  16
#define LIST_Y (COL_Y + COL_H + 1)
#define LIST_B (UI_BODY_H - 1)                     /* the list's last row: the bottom bar is under it */
#define ROW_H  25                                  /* zoomed out (level 0): 4 rows */
#define ROWS_MAX 8                                 /* rows on the screen at most */
#define LINE2_DY 12                                /* a long name's second line, zoomed out */
#define MAXR   512

enum { C_NAME, C_TYPE, C_CH, C_RSSI, C_SEC, C_AGO, C_N };
static const char *const k_col[C_N] = { "NAME", "TYPE", "CH", "RSSI", "SEC", "AGO" };
/* columns at each zoom level (ui_zoom.h): left x and width (RSSI and AGO
 * right-aligned in theirs), width 0 not shown. Level 0 is the table as it
 * always was; closer in the column names stay small, and the kind and the
 * channel, then the security, give their room to the name. */
/* Zoomed out, NAME holds a whole MAC (17 characters at size 2, 134 px) and SEC a whole WPA2/3
 * (46 px): each column as wide as what it shows. The room left goes where values meet most (the
 * kind and the channel 6 px, the signal and the security 8), AGO ending at the totals' edge; only
 * the widest values on both sides come closer (3 px). */
static const int16_t k_cx[UZ_LEVELS][C_N] = {
    { 8, 146, 182, 207, 245, 294 },
    { 8, 0, 0, 164, 220, 276 },
    { 8, 0, 0, 188, 0, 256 },
};
static const int16_t k_cw[UZ_LEVELS][C_N] = {
    { 134, 30, 22, 30, 46, 22 },
    { 148, 0, 0, 48, 48, 36 },
    { 172, 0, 0, 60, 0, 56 },
};
static_assert(UZ_LEVELS == 3, "a column set per zoom level");

enum { K_ALL, K_WIFI, K_BLE, K_ZB, K_N };
static const char *const k_kind[K_N] = { "ALL", "WI-FI", "BLE", "ZIGBEE" };
enum { SF_ALL, SF_OPEN, SF_WEP, SF_WPA, SF_WPA2, SF_WPA3, SF_N };
static const char *const k_secf[SF_N] = { "ALL", "OPEN", "WEP", "WPA", "WPA2", "WPA3" };
enum { B_ALL, B_24, B_5, B_N };
static const char *const k_band[B_N] = { "ALL", "2.4 GHZ", "5 GHZ" };

static MapPt *s_rows;                 /* PSRAM: the list as shown (a copy: a held list does not move) */
static int s_n, s_top, s_total, s_new;
static int s_col = C_AGO;
static bool s_desc = false;           /* AGO ascending = newest first */
static int s_kind, s_secf, s_band;
static char s_search[33];
static bool s_menu;
static int s_page;                    /* 0 the list, 1 the wardriving map */
static int s_menuFrom;                /* the page the menu came down over */
static bool s_fromTop;                /* this drag began at the top: a pull down is the menu */
static char s_detail[18];             /* the device open, "" none */
static uint32_t s_ver = ~0u, s_drawMs, s_snapMs;
static bool s_dragging;
static int s_dragTop, s_dx0, s_dy0, s_dx, s_dy;
static uint32_t s_dragMs;
static ui_zoom_t s_zoom;              /* the list's zoom, for the session */
static int s_shown;                   /* rows on the screen, as drawn last */
static int16_t s_rowY[ROWS_MAX + 1];  /* where each starts (and the last one ends) */

/* The rows at the list's zoom: one line each. */
static uz_rows_t rowsAt(void) { return uz_rows(&s_zoom, 2, ROW_H, 1, LIST_B + 1 - LIST_Y, false); }

static const char *radioTag(int r) { return r == 1 ? "BLE" : r == 2 ? "ZB" : "WIFI"; }

/* The app's security colours (wardrive_view.dart secColor). */
static uint16_t secCol(uint8_t s)
{
    switch (s) {
    case WS_OPEN: return C_GREEN;
    case WS_WEP: return C_RED;
    case WS_WPA: return C_YELLOW;
    case WS_WPA2: return rgb(K_CYAN);              /* not the accent: in a violet theme WPA2 would read as WPA3 */
    case WS_WPA3: case WS_WPA23: return C_VIOLET;
    default: return C_DIM;
    }
}

static const char *label(const MapPt &p)
{
    const char *al = dash_alias(p.addr);
    if (al[0]) return al;
    if (p.name[0]) return p.name;
    return p.radio == 0 ? "(HIDDEN)" : p.addr;
}

static void ago(char *o, size_t n, uint32_t ms)
{
    uint32_t s = (millis() - ms) / 1000;
    if (s < 60) snprintf(o, n, "%luS", (unsigned long)s);
    else if (s < 3600) snprintf(o, n, "%luM", (unsigned long)(s / 60));
    else snprintf(o, n, "%luH", (unsigned long)(s / 3600));
}

/* ------------------------------------------------------------ the list */
static bool shown(const MapPt &p)
{
    if (s_kind && p.radio != s_kind - 1) return false;
    if (s_secf) {
        if (p.radio != 0) return false;
        static const uint8_t want[SF_N] = { 0, WS_OPEN, WS_WEP, WS_WPA, WS_WPA2, WS_WPA3 };
        if (s_secf == SF_WPA3 ? !(p.sec == WS_WPA3 || p.sec == WS_WPA23) : p.sec != want[s_secf]) return false;
    }
    if (s_band) {
        if (p.radio != 0 || !p.ch) return false;
        if ((s_band == B_5) != (p.ch > 14)) return false;
    }
    if (s_search[0] && !strcasestr(label(p), s_search) && !strcasestr(p.addr, s_search) && !strcasestr(p.name, s_search))
        return false;
    return true;
}

static int cmp(const void *a, const void *b)
{
    const MapPt &x = *(const MapPt *)a, &y = *(const MapPt *)b;
    int r = 0;
    switch (s_col) {
    case C_NAME: r = strcasecmp(label(x), label(y)); break;
    case C_TYPE: r = x.radio - y.radio; break;
    case C_CH: r = x.ch - y.ch; break;
    case C_RSSI: r = y.rssiNow - x.rssiNow; break;     /* strongest first */
    case C_SEC: r = (int)x.sec - (int)y.sec; break;
    default: r = (int32_t)(y.last - x.last) > 0 ? 1 : (int32_t)(y.last - x.last) < 0 ? -1 : 0; break;   /* newest first */
    }
    if (!r) r = (int32_t)(y.first - x.first) > 0 ? 1 : -1;   /* steady among equals: newest found first */
    return s_desc ? -r : r;
}

static bool held(void) { return s_top > 0 || s_detail[0]; }

static void collect(bool force)
{
    if (!s_rows) {
        s_rows = (MapPt *)heap_caps_calloc(MAXR, sizeof(MapPt), MALLOC_CAP_SPIRAM);
        if (!s_rows) return;
    }
    s_total = map_points_count();
    if (held() && !force) {                           /* held: count what came in since */
        s_new = 0;
        for (int i = 0; i < s_total; ++i)
            if ((int32_t)(map_point(i)->first - s_snapMs) > 0) s_new++;
        return;
    }
    s_n = 0;
    for (int i = 0; i < s_total && s_n < MAXR; ++i) {
        const MapPt *p = map_point(i);
        if (shown(*p)) s_rows[s_n++] = *p;
    }
    qsort(s_rows, s_n, sizeof(MapPt), cmp);
    s_snapMs = millis();
    s_new = 0;
    if (s_top >= s_n) s_top = 0;
}

static void header(ui_canvas_t *c, const char *page)
{
    uc_fill(c, 0, 0, LCD_W, UI_HDR_H, C_BLACK);
    uc_text(c, UI_SAFE_X, 4, "WARDRIVE", 2, C_CYAN);
    int x = UI_SAFE_X + shell_text_w("WARDRIVE", 2) + 8;
    if (page) uc_text(c, x, 4, page, 2, C_TITLE);
    else {
        uc_text(c, x, 4, wdOn() ? "ON" : "OFF", 2, wdOn() ? C_ACCENT : C_DIM);
        x += shell_text_w(wdOn() ? "ON" : "OFF", 2) + 8;
        char t[32];
        if (held() && s_new) snprintf(t, sizeof t, "+%d NEW", s_new);
        else snprintf(t, sizeof t, "%d/%d", s_n, s_total);
        uc_text(c, x, 4, t, 2, held() && s_new ? C_YELLOW : C_WHITE);
        uc_text_r(c, LCD_W - UI_SAFE_X, 4, "MENU", 2, C_CYAN);   /* the map: a swipe left or right */
    }
}

/* The session's totals, four to the block: the kind in the title colour, its count in white. */
static void totals(ui_canvas_t *c)
{
    static const char *const k[MPK_N] = { "2.4G", "5G", "BLE", "ZB" };
    uint32_t t[MPK_N];
    map_session_totals(t);
    ui_block(c, 4, TOT_Y, LCD_W - 8, TOT_H, UI_NORMAL);
    const int cw = (LCD_W - 8) / MPK_N;
    for (int i = 0; i < MPK_N; ++i) {
        char n[12];
        snprintf(n, sizeof n, "%lu", (unsigned long)t[i]);
        int w = shell_text_w(k[i], 2) + 6 + shell_text_w(n, 2), x = 4 + i * cw + (cw - w) / 2;
        uc_text(c, x, TOT_Y + 3, k[i], 2, C_TITLE);
        uc_text(c, x + shell_text_w(k[i], 2) + 6, TOT_Y + 3, n, 2, C_WHITE);
    }
}

/* t in lines of at most w px at size 2: at its spaces and after a ':' '.' '-' '/' '_' (ui_wrap),
 * else split where a line is full. The line count. Callers give it room for all of t (a name's
 * 32 characters in two lines of 17, a detail value's 63 in three of 26), so nothing is cut. */
static int wrap2(const char *t, int w, char out[][UI_WRAP_LEN], int max)
{
    int n = ui_wrap(t, 2, w, out, max);
    if (n) return n;
    int per = (w + 2) / 8, len = (int)strlen(t);
    if (per > UI_WRAP_LEN - 1) per = UI_WRAP_LEN - 1;
    for (n = 0; n < max && len > 0; ++n) {
        int k = len < per ? len : per;
        memcpy(out[n], t, (size_t)k);
        out[n][k] = 0;
        t += k;
        while (*t == ' ') ++t;                         /* no line starts with a space */
        len = (int)strlen(t);
    }
    return n;
}

/* A row's name: at the row's size, else a size smaller (never under 2), else in two lines of size
 * 2, never cut. The lines (1 or 2) and the size; zoomed out, two lines make the row a line taller. */
static int nameFit(const char *nm, int s, int w, char out[2][UI_WRAP_LEN], int *ns)
{
    *ns = s;
    while (*ns > 2 && shell_text_w(nm, *ns) > w) --*ns;
    if (shell_text_w(nm, *ns) <= w) {
        strlcpy(out[0], nm, UI_WRAP_LEN);
        return 1;
    }
    return wrap2(nm, w, out, 2);
}
static int rowH(const MapPt &p, const uz_rows_t &m)
{
    (void)p;
    return m.row_h;
}
/* The last top that still fills the list: the rows from it to the end fit, one more would not. */
static int lastTop(void)
{
    const uz_rows_t m = rowsAt();
    int t = s_n, h = 0;
    while (t > 0 && h + rowH(s_rows[t - 1], m) <= LIST_B + 1 - LIST_Y) h += rowH(s_rows[--t], m);
    return t;
}
/* One column's text in its room, a size smaller where it would not go in (never under 2). */
static void cellText(ui_canvas_t *c, int x, int w, bool right, int y, const char *t, int s, uint16_t col)
{
    int ts = s;
    while (ts > 2 && shell_text_w(t, ts) > w) --ts;
    y += 5 * (s - ts);                                 /* a smaller one on the line's foot */
    if (right) uc_text_r(c, x + w, y, t, ts, col);
    else uc_text(c, x, y, t, ts, col);
}

static void drawList(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    header(c, nullptr);
    totals(c);
    const int16_t *cx = k_cx[s_zoom.level], *cw = k_cw[s_zoom.level];
    /* the columns in the title colour, the sorted one in the accent, with its direction */
    for (int k = 0; k < C_N; ++k) {
        if (!cw[k]) continue;                          /* not at this zoom */
        const char *t = k_col[k];
        uint16_t col = k == s_col ? C_CYAN : C_TITLE;
        bool right = k == C_RSSI || k == C_AGO;
        int w = shell_text_w(t, 2), x = right ? cx[k] + cw[k] - w : cx[k];
        uc_text(c, x, COL_Y + 2, t, 2, col);
        if (k == s_col)                                /* the sorted column: a bar under it, thicker when reversed */
            uc_fill(c, x, COL_Y + COL_H - (s_desc ? 3 : 2), w, s_desc ? 3 : 2, C_CYAN);
    }
    uc_fill(c, 0, LIST_Y - 1, LCD_W, 1, C_DARK);
    const uz_rows_t m = rowsAt();
    const int s = m.s;
    int y = LIST_Y;
    s_shown = 0;
    for (int i = s_top; i < s_n && s_shown < ROWS_MAX; ++i) {
        const MapPt &p = s_rows[i];
        int h = rowH(p, m);
        if (y + h > LIST_B + 1) break;                 /* whole rows only, above the bar */
        s_rowY[s_shown++] = (int16_t)y;
        if (y > LIST_Y) uc_fill(c, 8, y - 1, LCD_W - 16, 1, C_DARK);
        char t[16];
        // Live's two baselines. Reserve the right edge for the signal and age.
        if (!m.level) {
            uc_text_w(c,8,y+1,label(p),2,C_WHITE,264);
            snprintf(t,sizeof t,"%d",p.rssiNow);
            uc_text_r(c,LCD_W-10,y+1,t,2,C_WHITE);
            uc_text(c,8,y+13,radioTag(p.radio),2,C_ACCENT);
            if (p.ch) {
                snprintf(t,sizeof t,"CH %u",p.ch);
                uc_text(c,54,y+13,t,2,C_DIM);
            }
            if (p.radio==0) uc_text_w(c,122,y+13,map_sec_name(p.sec),2,secCol(p.sec),126);
            ago(t,sizeof t,p.last);
            uc_text_r(c,LCD_W-10,y+13,t,2,C_DIM);
            y+=h;
            continue;
        }
        /* the name whole: zoomed in, a long one (a MAC) steps down a size rather than lose its
         * end; one too long for its column even at size 2 goes on in a second line */
        char nl[2][UI_WRAP_LEN];
        int ns, n = nameFit(label(p), s, cw[C_NAME], nl, &ns);
        if (n == 1) uc_text(c, cx[C_NAME], y + 5 + 5 * (s - ns), nl[0], ns, C_WHITE);
        else {
            int ny = m.level ? y + 5 + (5 * s - 22) / 2 : y + 5;
            uc_text(c, cx[C_NAME], ny, nl[0], 2, C_WHITE);
            uc_text(c, cx[C_NAME], ny + LINE2_DY, nl[1], 2, C_WHITE);
        }
        if (cw[C_TYPE]) uc_text(c, cx[C_TYPE], y + 5, radioTag(p.radio), s, C_ACCENT);   /* the theme's: no bar down the side */
        if (cw[C_CH] && p.ch) {
            snprintf(t, sizeof t, "%u", p.ch);
            cellText(c, cx[C_CH], cw[C_CH], false, y + 5, t, s, C_WHITE);
        }
        snprintf(t, sizeof t, "%d", p.rssiNow);
        cellText(c, cx[C_RSSI], cw[C_RSSI], true, y + 5, t, s, C_WHITE);
        if (cw[C_SEC] && p.radio == 0) cellText(c, cx[C_SEC], cw[C_SEC], false, y + 5, map_sec_name(p.sec), s, secCol(p.sec));
        ago(t, sizeof t, p.last);
        cellText(c, cx[C_AGO], cw[C_AGO], true, y + 5, t, s, C_WHITE);
        y += h;
    }
    s_rowY[s_shown] = (int16_t)y;
    ui_bar_dots(2, 0);   /* the list, then the map */
    if (!s_n) {
        uc_text_c(c, 0, LCD_W, LIST_Y + 30, s_total ? "NOTHING MATCHES" : wdOn() ? "LISTENING..." : "WARDRIVE IS OFF", 2, C_WHITE);
        uc_text_c(c, 0, LCD_W, LIST_Y + 50, s_total ? "MENU: SHOW / SEARCH" : wdOn() ? "DEVICES SHOW HERE AS THEY ARE HEARD" : "MENU: WARDRIVE ON", 2, C_WHITE);
    }
    ui_push_all();
}

/* ---------------------------------------------------------- the detail */
/* Its lines, built first and laid out after: a value too long for its room goes on in the lines
 * under it (never cut), and with more lines than 15 px each has room for they close up. */
#define DL_MAX 11
#define DL_X   104                                    /* the values, after the names */
struct WdLine { const char *k; char v[64]; uint16_t c; };
/* The lines and the room to lay them out (2.4 KB) in PSRAM, made on the first detail: internal RAM
 * is the Bluetooth controller's. */
struct WdMem { WdLine dl[DL_MAX]; char lines[DL_MAX][3][UI_WRAP_LEN]; };
static WdMem *s_dm;
static int s_ndl;

static void dline(const char *k, uint16_t vc, const char *fmt, ...)
{
    if (!s_dm) s_dm = (WdMem *)heap_caps_calloc(1, sizeof(WdMem), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_dm || s_ndl >= DL_MAX) return;
    WdLine &e = s_dm->dl[s_ndl++];
    va_list a;
    va_start(a, fmt);
    vsnprintf(e.v, sizeof e.v, fmt, a);
    va_end(a);
    e.k = k;
    e.c = vc;
}

static void drawDetail(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    const MapPt *p = map_point_by(s_detail);
    if (!p) {                                         /* gone from the table (a new session) */
        s_detail[0] = 0;
        drawList();
        return;
    }
    header(c, radioTag(p->radio));
    uc_text_r(c, LCD_W - UI_SAFE_X, 4, "NAME IT", 2, C_CYAN);
    char a[12], b[12];
    s_ndl = 0;
    dline(p->radio == 0 ? "SSID" : "NAME", C_WHITE, "%s", p->name[0] ? p->name : p->radio == 0 ? "(HIDDEN)" : "-");
    const char *al = dash_alias(p->addr);
    if (al[0]) dline("ALIAS", C_CYAN, "%s", al);
    dline("ADDRESS", C_WHITE, "%s", p->addr);
    if (p->radio == 0) {
        dline("SECURITY", secCol(p->sec), "%s", p->sec <= WS_WPA23 ? map_sec_name(p->sec) : "NOT KNOWN YET");
        dline("CHANNEL", C_WHITE, "%u  %s", p->ch, p->ch > 14 ? "5 GHZ" : "2.4 GHZ");
    } else if (p->ch) dline("CHANNEL", C_WHITE, "%u", p->ch);
    dline("RSSI", C_WHITE, "%d NOW, %d BEST", p->rssiNow, p->rssi);
    ago(a, sizeof a, p->first);
    ago(b, sizeof b, p->last);
    dline("SEEN", C_WHITE, "%u TIMES", p->seen);
    dline("AGO", C_WHITE, "LAST %s  FIRST %s", b, a);
    if (p->hasPos) dline("WHERE", C_WHITE, "%.6f %.6f", p->lat, p->lon);
    else dline("WHERE", C_DIM, "NOT PLACED: NO GPS FIX");
    /* the lines each value takes, then the pitch that puts them all above the bar */
    const int room = LCD_W - 8 - DL_X, y0 = UI_HDR_H + 5;
    if (!s_dm) { ui_push_all(); return; }             /* no room for the lines */
    const WdLine *dl = s_dm->dl;
    char (*lines)[3][UI_WRAP_LEN] = s_dm->lines;
    int nl[DL_MAX], total = 0;
    for (int i = 0; i < s_ndl; ++i) {
        if (shell_text_w(dl[i].v, 2) <= room) {
            strlcpy(lines[i][0], dl[i].v, UI_WRAP_LEN);
            nl[i] = 1;
        } else nl[i] = wrap2(dl[i].v, room, lines[i], 3);
        total += nl[i];
    }
    int pitch = 15;
    if (total > 1 && y0 + (total - 1) * pitch + 10 > UI_BODY_H - 1) pitch = (UI_BODY_H - 1 - 10 - y0) / (total - 1);
    int y = y0;
    for (int i = 0; i < s_ndl; ++i) {
        uc_text(c, 8, y, dl[i].k, 2, C_DIM);
        for (int j = 0; j < nl[i]; ++j, y += pitch) uc_text(c, DL_X, y, lines[i][j], 2, dl[i].c);
    }
    ui_push_all();
}

static void draw(void)
{
    if (ui_kb_active()) return;
    if (s_menu) ui_menu_draw();
    else if (s_detail[0]) drawDetail();
    else drawList();
    s_drawMs = millis();
}

/* ------------------------------------------------------------ the menu */
static void refresh(void) { s_top = 0; collect(true); }

static void v_on(char *o, size_t n) { snprintf(o, n, "%s", wdOn() ? "ON" : "OFF"); }
static void t_on(void)
{
    rbmesh_console_line(wdOn() ? "wd off" : "wd on");     /* the app's switch is the same one */
    shell_beep(wdOn() ? 1800 : 900, 60);
}
static void v_kind(char *o, size_t n) { snprintf(o, n, "%s", k_kind[s_kind]); }
static void t_kind(void) { s_kind = (s_kind + 1) % K_N; refresh(); }
static void v_secf(char *o, size_t n) { snprintf(o, n, "%s", k_secf[s_secf]); }
static void t_secf(void) { s_secf = (s_secf + 1) % SF_N; refresh(); }
static void v_band(char *o, size_t n) { snprintf(o, n, "%s", k_band[s_band]); }
static void t_band(void) { s_band = (s_band + 1) % B_N; refresh(); }
static void v_open(char *o, size_t n) { snprintf(o, n, "%s", s_secf == SF_OPEN ? "ON" : "OFF"); }
static void t_open(void) { s_secf = s_secf == SF_OPEN ? SF_ALL : SF_OPEN; refresh(); }
static void v_search(char *o, size_t n) { snprintf(o, n, "%s", s_search[0] ? s_search : "NONE"); }
static void search_done(const char *text, bool ok)
{
    if (ok) strlcpy(s_search, text, sizeof s_search);
    refresh();
    ui_menu_draw();
}
static void t_search(void) { ui_kb_open("SEARCH NAME / SSID / ADDRESS", s_search, 32, search_done); }
static void t_clear(void)
{
    s_kind = s_secf = s_band = 0;
    s_search[0] = 0;
    refresh();
    shell_toast("SHOWING EVERYTHING", C_CYAN, 1200);
}
static void v_sort(char *o, size_t n) { snprintf(o, n, "%s%s", k_col[s_col], s_desc ? " REVERSED" : ""); }
static void t_sort(void) { s_col = (s_col + 1) % C_N; s_desc = false; refresh(); }
/* The map, following you when there is a fix: the session's dots come in around you as you go. */
static void follow_if_fix(void)
{
    double la, lo;
    float acc;
    if (gpsFix(la, lo, acc, nullptr)) map_set_opt(MO_FOLLOW, 1);
}
/* The second page: the wardriving map, what the list shows. */
static void show_map(void)
{
    s_menu = false;
    s_detail[0] = 0;
    s_dragging = false;
    s_page = 1;
    map_set_opt(MO_WD, s_kind ? s_kind + 1 : 1);          /* the map shows what the list shows */
    map_set_opt(MO_OPEN, s_secf == SF_OPEN);
    follow_if_fix();
    dash_embed_map("WARDRIVE", 2, 1);
}
/* The first page: the list, streaming from the top. */
static void show_list(void)
{
    if (s_page == 1) dash_embed_close();
    s_page = 0;
    s_menu = false;
    s_dragging = false;
    s_top = 0;
    shell_drag_area(0, 0, LCD_W, LCD_H);                  /* all of it: a pull from the top is the menu */
    collect(true);
    draw();
}
static void t_map(void) { show_map(); }
/* SESSION ON MAP: the MAP's wardrive layer (MO_WD, kept) on, the list's kind, every device placed
 * this session drawn as it comes in; off, none. */
static void v_sesmap(char *o, size_t n) { snprintf(o, n, "%s", map_opt(MO_WD) ? "ON" : "OFF"); }
static void t_sesmap(void)
{
    bool on = !map_opt(MO_WD);
    map_set_opt(MO_WD, on ? (s_kind ? s_kind + 1 : 1) : 0);
    if (on) follow_if_fix();
    shell_toast(on ? "THE MAP SHOWS THIS SESSION" : "THE MAP SHOWS NO FINDS", C_CYAN, 1300);
}
static void v_session(char *o, size_t n)
{
    uint32_t m = (millis() - map_points_session_ms()) / 60000;
    if (m < 60) snprintf(o, n, "%lu MIN", (unsigned long)m);
    else snprintf(o, n, "%luH %02lu", (unsigned long)(m / 60), (unsigned long)(m % 60));
}
static void v_placed(char *o, size_t n)
{
    int p = 0, t = map_points_count();
    for (int i = 0; i < t; ++i) p += map_point(i)->hasPos;
    snprintf(o, n, "%d OF %d", p, t);
}
static void t_session(void)
{
    if (!ui_confirm("NEW SESSION")) return;
    map_points_reset();
    s_detail[0] = 0;
    refresh();
    shell_toast("NEW SESSION: LIST EMPTIED", C_CYAN, 1500);
}
static void v_ch(char *o, size_t n) { wdChannelsText(o, n); }
static void t_chAll(void) { rbmesh_console_line("wd ch all"); }
static void t_ch1611(void) { rbmesh_console_line("wd ch 1,6,11"); }
static void t_ch16(void) { rbmesh_console_line("wd ch 1-6"); }
static void t_ch711(void) { rbmesh_console_line("wd ch 7-11"); }
static const ui_mrow_t k_chs[] = {
    { "NOW", v_ch, NULL, NULL },
    { "ALL", NULL, t_chAll, NULL },
    { "1, 6, 11", NULL, t_ch1611, NULL },
    { "1 TO 6", NULL, t_ch16, NULL },
    { "7 TO 11", NULL, t_ch711, NULL },
};
static const ui_menu_t k_mch = { "2.4 GHZ CHANNELS", k_chs, sizeof k_chs / sizeof k_chs[0] };
static void v_counts(char *o, size_t n)
{
    snprintf(o, n, "W%lu B%lu Z%lu", (unsigned long)wdWifiCount(), (unsigned long)wdBleCount(), (unsigned long)wdZbCount());
}
static void v_gps(char *o, size_t n)
{
    double la, lo;
    float acc;
    GpsUse u;
    if (gpsFix(la, lo, acc, &u)) snprintf(o, n, "%s %.0fM", u == GPS_USE_PHONE ? "PHONE" : "ONBOARD", acc);
    else snprintf(o, n, "NO FIX");
}
static const ui_mrow_t k_show[] = {
    { "KIND", v_kind, t_kind, NULL },
    { "SECURITY", v_secf, t_secf, NULL },
    { "BAND", v_band, t_band, NULL },
    { "OPEN ONLY", v_open, t_open, NULL },
    { "SEARCH", v_search, t_search, NULL },
    { "SHOW EVERYTHING", NULL, t_clear, NULL },
};
static const ui_menu_t k_mshow = { "SHOW", k_show, sizeof k_show / sizeof k_show[0] };
static void close_menu(void);
static void t_back(void) { close_menu(); }
static const ui_mrow_t k_root[] = {
    { "WARDRIVE", v_on, t_on, NULL },
    { "SESSION ON MAP", v_sesmap, t_sesmap, NULL },
    { "SHOW", v_kind, NULL, &k_mshow },
    { "SEARCH", v_search, t_search, NULL },
    { "SORT BY", v_sort, t_sort, NULL },
    { "MAP OF FINDS", v_placed, t_map, NULL },
    { "NEW SESSION", v_session, t_session, NULL },
    { "2.4 GHZ CHANNELS", v_ch, NULL, &k_mch },
    { "FOUND (ALL TIME)", v_counts, NULL, NULL },
    { "GPS", v_gps, NULL, NULL },
    { "BACK TO THE LIST", NULL, t_back, NULL },
};
static const ui_menu_t k_mroot = { "MENU", k_root, sizeof k_root / sizeof k_root[0] };

static void open_menu(void)
{
    s_menuFrom = s_page;
    if (s_page == 1) {                                    /* the map goes under it; back brings it up again */
        dash_embed_close();
        s_page = 0;
    }
    s_dragging = false;
    shell_drag_area(0, 0, 0, 0);                          /* the menu's own swipes */
    s_menu = true;
    ui_menu_open(&k_mroot);
    shell_beep(1600, 15);
    draw();
}
/* Out of the menu: back to the page it came down over. */
static void close_menu(void)
{
    s_menu = false;
    shell_beep(900, 20);
    if (s_menuFrom == 1) show_map();
    else show_list();
}

/* ------------------------------------------------------------- the app */
static void setTop(int t)
{
    int last = lastTop();
    if (t > last) t = last;
    if (t < 0) t = 0;
    bool was = s_top;
    s_top = t;
    if (!t && was) collect(true);                     /* back at the top: stream again */
}

static void wd_enter(void)
{
    s_detail[0] = 0;
    s_page = 0;
    show_list();
}

static void wd_exit(void)
{
    ui_kb_abort();
    if (s_page == 1) dash_embed_close();
    s_page = 0;
    s_menu = false;
    shell_drag_area(0, 0, 0, 0);
}

static void name_done(const char *text, bool ok)
{
    if (ok && s_detail[0]) {
        char line[96];
        snprintf(line, sizeof line, "alias %s %s", s_detail, text[0] ? text : "-");
        rbmesh_console_line(line);                    /* the same path as the phone's: ALIAS goes out */
        shell_toast(text[0] ? "NAMED" : "NAME CLEARED", C_CYAN, 1200);
    }
    draw();
}

static bool wd_touch(touch_event_t ev, int x, int y)
{
    if (ui_kb_active()) return ui_kb_touch(ev, x, y);
    if (s_menu) {
        if (ui_menu_depth() == 0 && ((ev == TOUCH_TAP && y < UI_HDR_H + 2) || (ev == TOUCH_SWIPE_RIGHT && ui_menu_page() == 0))) {
            s_top = 0;
            close_menu();
            return true;
        }
        bool r = ui_menu_touch(ev, x, y);
        if (s_menu) collect(false);
        return r;
    }
    if (s_page == 1) {                                    /* the map: its own, but for a sideways swipe off it */
        if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {
            shell_beep(1200, 15);
            show_list();
            return true;
        }
        return dash_embed_touch(ev, x, y);
    }
    if (s_detail[0]) {
        if (ev == TOUCH_TAP && y < UI_HDR_H + 2 && x > LCD_W / 2) {
            ui_kb_open("NAME THIS DEVICE (EMPTY CLEARS)", dash_alias(s_detail), 32, name_done);
            return true;
        }
        if (ev == TOUCH_SWIPE_RIGHT || ev == TOUCH_TAP) {
            s_detail[0] = 0;
            if (!s_top) collect(true);
            draw();
        }
        return true;
    }
    if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {   /* the other page: the map */
        shell_beep(1200, 15);
        show_map();
        return true;
    }
    if (ev != TOUCH_TAP) return ev == TOUCH_HOLD;
    if (y < UI_HDR_H + 2) {
        if (x > LCD_W - UI_SAFE_X - shell_text_w("MENU", 2) - 6) open_menu();
        return true;
    }
    if (y < COL_Y) return true;                       /* the totals: nothing to tap */
    if (y < LIST_Y) {                                 /* a column: sort by it, again to turn it round */
        const int16_t *cx = k_cx[s_zoom.level], *cw = k_cw[s_zoom.level];
        int k = C_N - 1;
        while (k > 0 && (!cw[k] || x < cx[k] - 4)) k--;
        if (k == s_col) s_desc = !s_desc;
        else { s_col = k; s_desc = false; }
        shell_beep(1200, 15);
        refresh();
        draw();
        return true;
    }
    int k = 0;                                        /* the row drawn there (a long name's is taller) */
    while (k < s_shown && y >= s_rowY[k + 1]) ++k;
    int i = s_top + k;
    if (k < s_shown && i >= 0 && i < s_n) {           /* a whole row on screen; none under the bar */
        strlcpy(s_detail, s_rows[i].addr, sizeof s_detail);
        shell_beep(1600, 15);
        draw();
    }
    return true;
}

/* A held button zooms the list (ui_zoom.h), its first row staying first; two
 * fingers neither scroll nor swipe (nor on the detail). */
static bool zoomTick(void)
{
    const uz_rows_t m0 = rowsAt();
    int ay = 0, r = ui_zoom_poll(s_detail[0] ? NULL : &s_zoom, &ay);
    if (r == UZ_NONE) return false;
    s_dragging = false;
    if (r == UZ_STEP) {
        const uz_rows_t m = rowsAt();
        setTop(uz_top(s_top, ay, LIST_Y, m0.row_h, m.row_h, m.rows, s_n));
        draw();
    }
    return true;
}

static void wd_tick(void)
{
    if (ui_kb_active()) return;
    uint32_t now = millis();
    if (s_menu) {
        ui_menu_tick();
        return;
    }
    if (s_page == 1) {                                    /* the map: its tick, then what a swipe on it asked */
        dash_embed_tick();
        int sw = dash_embed_swipe();
        if (sw == DASH_SW_LEFT || sw == DASH_SW_RIGHT) {
            shell_beep(1200, 15);
            show_list();
        } else if (sw == DASH_SW_DOWN) {
            open_menu();
        }
        return;
    }
    if (zoomTick()) return;
    int x0, y0, x, y;
    if (shell_drag(&x0, &y0, &x, &y)) {
        if (!s_dragging) { s_dragging = true; s_dragTop = s_top; s_fromTop = y0 < UI_HDR_H + 8; }
        s_dx0 = x0, s_dy0 = y0, s_dx = x, s_dy = y;
        if (s_detail[0] || s_fromTop) return;            /* a pull from the top: no scroll, the menu at the lift */
        if (abs(x - x0) > 2 * abs(y - y0) && abs(x - x0) > 20) return;
        if (now - s_dragMs >= 40) {
            s_dragMs = now;
            int t = s_dragTop + (y0 - y) / rowsAt().row_h;
            if (t != s_top) {
                setTop(t);
                draw();
            }
        }
        return;
    }
    if (s_dragging) {
        s_dragging = false;
        int dx = s_dx - s_dx0, dy = s_dy - s_dy0;
        if (s_fromTop && dy >= 40 && dy > abs(dx)) {     /* pulled down from the top: the settings */
            open_menu();
            return;
        }
        if (abs(dx) >= 60 && abs(dy) < 40) {
            wd_touch(dx > 0 ? TOUCH_SWIPE_RIGHT : TOUCH_SWIPE_LEFT, s_dx, s_dy);
            return;
        }
    }
    if (now - s_drawMs < 300) return;
    uint32_t v = map_points_version() ^ (wdOn() ? 0x80000000u : 0);
    if (v != s_ver || now - s_drawMs > 1000) {
        s_ver = v;
        collect(false);
        draw();
    }
}

static bool wd_button(int btn, bool long_press)
{
    if (ui_kb_active()) return true;
    (void)long_press;                    /* a hold is the shell's: the list zooms */
    if (s_menu) return ui_menu_button(btn);
    if (s_page == 1) {                                    /* the map's: the top button back to the list */
        if (dash_embed_button(btn)) return true;
        show_list();
        return true;
    }
    if (s_detail[0]) {
        s_detail[0] = 0;
        draw();
        return true;
    }
    int rows = s_shown > 0 ? s_shown : 1;              /* a screenful, as drawn */
    if (btn == 1) setTop(s_top + rows < s_n ? s_top + rows : 0);
    else setTop(0);
    draw();
    return true;
}

/* WARDRIVE > the menu from elsewhere (console: uiopen app <wardrive>) */
void wardrive_open_menu(void)
{
    shell_launch(APP_IDX_wardrive);
    open_menu();
}

/* Back one level: a submenu to its menu, the menu to the page it came down over; a card on the map to
 * the map, the map to the list (as its top button); a device's detail to the list. The list is
 * WARDRIVE's top. */
static bool wd_back(void)
{
    if (s_menu) {
        if (ui_menu_depth() > 0) ui_menu_back();
        else {
            s_top = 0;
            close_menu();
        }
        return true;
    }
    if (s_page == 1) {
        if (!dash_embed_back()) show_list();
        return true;
    }
    if (!s_detail[0]) return false;
    s_detail[0] = 0;
    if (!s_top) collect(true);
    draw();
    return true;
}

const App k_app_wardrive = { "WARDRIVE", wd_enter, wd_exit, wd_tick, wd_touch, wd_button, false, false, NULL, wd_back };

#include "glass_list.h"
bool wardrive_glass_list(GlassList &out)
{
    if (s_menu || s_page || *s_detail) return false;
    out.title = "WARDRIVE";
    out.count = s_n;
    for (int i=0; s_rows && i<2 && s_top+i<s_n; ++i) {
        const MapPt &p=s_rows[s_top+i];
        GlassRow &r=out.rows[i];
        strlcpy(r.name,*p.name ? p.name : p.addr,sizeof r.name);
        if (!p.radio && p.ch) snprintf(r.tag,sizeof r.tag,"CH %u",p.ch);
        else strlcpy(r.tag,p.radio==1 ? "BLE" : p.radio==2 ? "ZIGBEE" : "WIFI",sizeof r.tag);
        r.rssi=p.rssiNow;
        r.seen=p.last;
    }
    return true;
}
