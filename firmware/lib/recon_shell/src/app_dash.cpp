/**
 * app_dash.cpp - the OUI-SPY Mesh dashboard on the Recon's 320x172 screen:
 * the Tab5 wall display's views, one at a time, fed straight off the mesh
 * (rb_dash.h) instead of from the home dashboard. Views, left to right:
 *   OVERVIEW  nodes up, detections in 24 h, devices live, drones live, the
 *             hourly bars and the last alert (tap a tile to jump)
 *   LIVE      the detection feed, newest first
 *   TARGETS   devices heard in the last minute, and which nodes hear them
 *   FLEET     every node: kind, role, peers, link, uptime
 *   DRONES    Remote ID: altitude, speed, pilot distance
 *   MAP       GPS nodes, drones, pilots and tracks on map tiles (the SD
 *             card, else the home dashboard's tile server over Wi-Fi;
 *             map_tiles.h). Drag to pan, + / - to zoom, FIT frames all,
 *             the last block switches satellite / dark. The tiles' credit
 *             sits bottom right; a tap on it opens MAP DATA (all of it)
 * Tap a row for its card (device, node or drone) and its actions. Swipe
 * left / right (on MAP: from the header or the blocks) or USR1 changes view, the up / down blocks or USR2 page a list,
 * swipe down goes home. The top button held zooms a list in (ui_zoom.h): bigger
 * rows, fewer a page; the bottom one held, back to three a page. On MAP the same
 * holds zoom the map, and two fingers still pinch it. Everything is blocks (ui_kit.h), built in one
 * full-screen canvas and sent in one write: nothing is cleared on the panel,
 * nothing flickers.
 */
#include "shell.h"

#include <math.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "imu.h"
#include "launcher.h"
#include "map_tiles.h"
#include "map_points.h"
#include "map_fx.h"
#include "map_proj.h"
#include "map_dots.h"
#include "map_text_core.h"
#include "icon_m_quad.h"
#include "icon_m_skull.h"

void settings_open_map(void);            /* SETTINGS > MAPS > MAP OPTIONS, back returns to MAP (app_settings.cpp) */
void settings_open_card(void);           /* ... > FORMAT CARD, the same */
#include "rb_dash.h"
#include "glass_list.h"
#include "rb_gps.h"
#include "rb_mesh.h"
#include "sd_fmt.h"
#include "ui_pages.h"
#include "ui_kit.h"
#include "ui_zoom.h"
#include "ui_bar.h"
#include "loop_prof.h"
#include "rb_crash.h"

enum { V_OVER, V_LIVE, V_TARGETS, V_FLEET, V_DRONES, V_RADAR, V_COUNT };
static const char *const k_view[V_COUNT] = { "OVERVIEW", "ALERTS", "DEVICES", "FLEET", "DRONES", "MAP" };
static_assert((int)DV_ALERTS == (int)V_LIVE && (int)DV_DEVICES == (int)V_TARGETS && (int)DV_FLEET == (int)V_FLEET && (int)DV_DRONES == (int)V_DRONES && (int)DV_MAP == (int)V_RADAR,
              "launcher.h DV_* follow the views");
enum { CARD_NONE, CARD_DEV, CARD_NODE, CARD_DRONE, CARD_MAPDATA };

#define BODY_Y   UI_GY0                /* 21, as the menus' grid */
#define BODY_B   UI_BODY_H             /* 147: the bottom bar's top, nothing drawn from here down */
#define ROW_H    42                    /* a 40 px block and a 2 px gap: two lines of size-2 text, 3 a page (zoomed out: lrows()) */
#define LIST_X   UI_EDGE               /* the lists and the map, 4 px in as the menus' grid */
#define LIST_W   266
#define LIST_R   (LIST_X + LIST_W)     /* 270 */
#define STRIP_X  274
#define STRIP_W  (LCD_W - UI_EDGE - STRIP_X)
#define STRIP_H  ((BODY_B - BODY_Y - 4) / 2)   /* 61: the menus' two rows */

static uint16_t *cv;                   /* full-screen canvas (ui_screen), PSRAM */
static ui_canvas_t *K;                 /* the same, for ui_kit */
static int s_view, s_top[V_COUNT];
static const char *s_embApp;            /* FLEET as a page of another module (MESH): its name; NULL, DASH itself */
static bool s_embMap;                   /* the MAP as a page of another module (WARDRIVE): its swipes are that module's */
static int8_t s_embSwipe;               /* a swipe on that map for its module: DASH_SW_* */
static const dash_layer_t *s_layer;     /* that module's own layer over the map (FOXHUNTER's hunt), NULL none */
static int s_embN, s_embI;              /* that module's pages, and this one's place among them */
static ui_zoom_t s_zoom[V_COUNT];      /* each list's zoom (ui_zoom.h), for the session */
static int s_card;
static bool s_actions;                 /* the node card's actions grid */
static const char k_reboot[] = "REBOOT NODE";
static char s_key[18];                 /* the card's MAC or node id */
static char s_focus[18];               /* radar: centred on this drone */
static bool s_dirty;
static uint32_t s_drawn, s_drawnVer, s_askedAt;
static char s_locating[7];             /* node told to beep until stopped */
static uint8_t s_kbFor;                /* 1 device alias, 2 node alias */

/* -------------------------------------------------------------- canvas */
/* fill(), px() and line() keep within this window: the map's own rectangle while it is drawn (a
 * marker, a dot or a track at its edge goes under the edge, never onto the strip, the header or the
 * bottom bar's rows), else the screen. */
static int s_wx0 = 0, s_wy0 = 0, s_wx1 = LCD_W, s_wy1 = LCD_H;
static void fill(int x, int y, int w, int h, uint16_t c)
{
    if (x < s_wx0) { w -= s_wx0 - x; x = s_wx0; }
    if (y < s_wy0) { h -= s_wy0 - y; y = s_wy0; }
    if (x + w > s_wx1) w = s_wx1 - x;
    if (y + h > s_wy1) h = s_wy1 - y;
    for (int j = 0; j < h; ++j) {
        uint16_t *p = cv + (y + j) * LCD_W + x;
        for (int i = 0; i < w; ++i) p[i] = c;
    }
}
static void px(int x, int y, uint16_t c) { if (x >= s_wx0 && x < s_wx1 && y >= s_wy0 && y < s_wy1) cv[y * LCD_W + x] = c; }
/* A line, only where px() would draw it: clipped first (Liang-Barsky, in double: the
 * ends can be about 2^31 apart) to px()'s window grown by a pixel, so a line hugging
 * an edge keeps its edge pixels (px() still clips them), then stepped. A drone's track
 * or its pilot far off the map (at zoom 22 a degree is about 3 million pixels) used to
 * be stepped pixel by pixel the whole way, up to about 10^9 steps: the shell loop
 * stopped for seconds to minutes on one line. Dashes keep their phase from the true
 * start. A line wholly inside draws exactly as before; one cut by the edge may sit a
 * pixel off where it enters. */
static void line(int x0, int y0, int x1, int y1, uint16_t c, bool dashed = false)
{
    const double ddx = (double)x1 - x0, ddy = (double)y1 - y0;
    const double p[4] = { -ddx, ddx, -ddy, ddy };
    const double q[4] = { (double)x0 - (s_wx0 - 1), (double)s_wx1 - x0, (double)y0 - (s_wy0 - 1), (double)s_wy1 - y0 };
    double t0 = 0, t1 = 1;
    for (int i = 0; i < 4; ++i) {
        if (p[i] == 0) {
            if (q[i] < 0) return;                     /* parallel to this edge, outside it */
            continue;
        }
        double t = q[i] / p[i];
        if (p[i] < 0) { if (t > t1) return; if (t > t0) t0 = t; }
        else          { if (t < t0) return; if (t < t1) t1 = t; }
    }
    const int ax = (int)lround(x0 + t0 * ddx), ay = (int)lround(y0 + t0 * ddy);
    const int bx = (int)lround(x0 + t1 * ddx), by = (int)lround(y0 + t1 * ddy);
    long long skip = llabs((long long)ax - x0), skipY = llabs((long long)ay - y0);
    if (skipY > skip) skip = skipY;                   /* the steps from (x0, y0) to here */
    int k = (int)(skip % 6);                          /* the dash period is 6 steps */
    x0 = ax; y0 = ay; x1 = bx; y1 = by;
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) {
        if (!dashed || (k++ / 3) % 2 == 0) px(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}
/* A filled circle of radius r. */
static void disc(int cx, int cy, int r, uint16_t c)
{
    for (int j = -r; j <= r; ++j) {
        int w = (int)sqrtf((float)(r * r - j * j) + 0.5f);
        fill(cx - w, cy + j, 2 * w + 1, 1, c);
    }
}
static void circle(int cx, int cy, int r, uint16_t c)
{
    for (int a = 0; a < 360; a += 3) px(cx + (int)lroundf(r * cosf(a * (float)M_PI / 180)), cy + (int)lroundf(r * sinf(a * (float)M_PI / 180)), c);
}
static void txt(int x, int y, const char *s, int sc, uint16_t c) { shell_text_to(cv, LCD_W, LCD_W, LCD_H, x, y, s, sc, c); }
static void txtr(int xr, int y, const char *s, int sc, uint16_t c) { txt(xr - shell_text_w(s, sc), y, s, sc, c); }
static void txtc(int xc, int y, const char *s, int sc, uint16_t c) { txt(xc - shell_text_w(s, sc) / 2, y, s, sc, c); }
/* t at size s in lines of w px, at most max of them: broken between words (ui_wrap), else, for a
 * word longer than a line (a MAC run on, a long SSID), where the line is full. The lines used; 0 when
 * it needs more. Nothing is cut. */
static int wrapLines(const char *t, int s, int w, char lines[][UI_WRAP_LEN], int max)
{
    int n = ui_wrap(t, s, w, lines, max);
    if (n) return n;
    int per = (w + s) / (4 * s);                /* characters a line holds: shell_text_w(n, s) = 4sn - s */
    if (per < 1) per = 1;
    if (per > UI_WRAP_LEN - 1) per = UI_WRAP_LEN - 1;
    int len = (int)strlen(t), need = (len + per - 1) / per;
    if (!len || need > max) return 0;
    for (int i = 0; i < need; ++i) {
        int k = len - i * per < per ? len - i * per : per;
        memcpy(lines[i], t + i * per, k);
        lines[i][k] = 0;
    }
    return need;
}

/* ------------------------------------------------------------- helpers */
static void ago(char *o, size_t n, uint32_t ms)
{
    uint32_t s = (millis() - ms) / 1000;
    if (!ms) snprintf(o, n, "-");
    else if (s < 60) snprintf(o, n, "%luS", (unsigned long)s);
    else if (s < 3600) snprintf(o, n, "%luM", (unsigned long)(s / 60));
    else if (s < 86400) snprintf(o, n, "%luH", (unsigned long)(s / 3600));
    else snprintf(o, n, "%luD", (unsigned long)(s / 86400));
}
static void dur(char *o, size_t n, uint32_t s)
{
    if (s < 3600) snprintf(o, n, "%luM", (unsigned long)(s / 60));
    else if (s < 86400) snprintf(o, n, "%luH%02luM", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60));
    else snprintf(o, n, "%luD%02luH", (unsigned long)(s / 86400), (unsigned long)(s / 3600 % 24));
}
static void dist(char *o, size_t n, double m)
{
    if (m < 1000) snprintf(o, n, "%dM", (int)lround(m));
    else if (m < 10000) snprintf(o, n, "%.1fKM", m / 1000);
    else snprintf(o, n, "%dKM", (int)lround(m / 1000));
}
/* A signal: a number in white; a bar shaded in the theme (strong the title colour, then the
 * accent, weak dim). */
static uint16_t rssiColor(int r) { (void)r; return C_WHITE; }
static uint16_t rssiTone(int r) { return r >= -60 ? C_TITLE : r >= -80 ? C_ACCENT : C_DIM; }
static void rssiBar(int x, int y, int w, int h, int r)
{
    fill(x, y, w, h, C_DARK);
    if (!r) return;
    int f = (r + 100) * w / 65;
    if (f < 1) f = 1;
    if (f > w) f = w;
    fill(x, y, f, h, rssiTone(r));
}
/* A device: its alias, else the drone it is (an address a drone's Remote ID came from, its
 * own or one of its links: the Detector catching that drone), else what it matched. */
static const char *devName(const char *mac, const char *desc)
{
    const char *a = dash_alias(mac);
    if (a[0]) return a;
    const DashDrone *dr = dash_drone_by(mac);
    if (dr) {
        static char n[40];
        const char *da = dash_alias(dr->mac);
        snprintf(n, sizeof(n), "DRONE %s", da[0] ? da : dr->id[0] ? dr->id : dr->mac);
        return n;
    }
    return desc && desc[0] ? desc : mac;
}
static const char *uaType(uint8_t t)
{
    static const char *k[] = { "UNKNOWN", "PLANE", "MULTIROTOR", "GYROPLANE", "VTOL", "ORNITHOPTER", "GLIDER", "KITE",
                               "BALLOON", "AIRSHIP", "PARACHUTE", "ROCKET", "TETHERED", "GROUND", "OTHER" };
    return t < 15 ? k[t] : "OTHER";
}

/* -------------------------------------------------------------- chrome */
static void header(void)
{
    char t[40];
    static const char *const k_card[] = { "", "DEVICE", "NODE", "DRONE", "MAP DATA" };
    const char *app = s_embApp ? s_embApp : "DASH";
    if (s_card) {
        ui_header(K, app, s_actions ? "NODE ACTIONS" : k_card[s_card], s_key, C_ACCENT);
        return;
    }
    if (s_embMap && s_view == V_RADAR && s_layer && s_layer->status) {   /* the layer's: a hunt's signal */
        uint16_t c = C_ACCENT;
        t[0] = 0;
        s_layer->status(t, sizeof t, &c);
        ui_header(K, app, k_view[s_view], t, c);
        return;
    }
    if (s_embMap && s_view == V_RADAR) {                  /* WARDRIVE's map: what this session found */
        uint32_t tot[MPK_N], all = 0;
        map_session_totals(tot);
        for (int i = 0; i < MPK_N; ++i) all += tot[i];
        snprintf(t, sizeof(t), "%lu FOUND", (unsigned long)all);
        ui_header(K, app, k_view[s_view], t, C_ACCENT);
        return;
    }
    RbMeshState st = rbmesh_state();
    uint16_t c = st == RBM_UP ? C_ACCENT : st == RBM_OFF || st == RBM_PAUSED ? C_DIM : C_RED;
    if (st == RBM_UP) {
        RbMeshStats ms;
        rbmesh_stats(ms);
        snprintf(t, sizeof(t), "CH%u %uP", rbmesh_channel(), ms.peers);
    } else {
        snprintf(t, sizeof(t), "MESH %s", rbmesh_state_word());
        for (char *p = t; *p; ++p) *p = (char)toupper((unsigned char)*p);
    }
    ui_header(K, app, k_view[s_view], t, c);
}

static int s_rows;                     /* rows in the current list */

/* The current list's rows at its zoom: blocks sharing the list's height. */
static uz_rows_t lrows(void) { return uz_rows(&s_zoom[s_view], 2, ROW_H, 2, BODY_B - BODY_Y, true); }

/* Paging buttons right of a list, the menus' two rows: up on top, down under it, the page in the
 * down one. Dim when there is no page that way. */
static void strip(int rows)
{
    s_rows = rows;
    int per = lrows().rows;
    int pages = rows ? (rows + per - 1) / per : 1, page = s_top[s_view] / per + 1;
    bool up = page > 1, dn = page < pages;
    int y2 = BODY_Y + STRIP_H + 4;
    ui_button_block(K, STRIP_X, BODY_Y, STRIP_W, STRIP_H, up ? UI_NORMAL : UI_OFF);
    ui_chevron(K, STRIP_X + STRIP_W / 2, BODY_Y + STRIP_H / 2, 2, 10, up ? C_CYAN : C_DARK);
    ui_button_block(K, STRIP_X, y2, STRIP_W, STRIP_H, dn ? UI_NORMAL : UI_OFF);
    ui_chevron(K, STRIP_X + STRIP_W / 2, y2 + STRIP_H / 2 - 8, 3, 10, dn ? C_CYAN : C_DARK);
    char t[12];
    snprintf(t, sizeof(t), "%d/%d", page, pages);
    txtc(STRIP_X + STRIP_W / 2, y2 + STRIP_H - 15, t, 2, C_DIM);   /* "12/12" is 38 px: it fits */
}

/* A list row (a tap opens its card): no outline, a faint rule between it and the one above, as LIVE's
 * rows have; an alert (a drone in the air) is the alert block, its red frame the rule. Called for each
 * row drawn, from the top down. */
static int rowY(int i) { return BODY_Y + i * lrows().row_h; }
static void rowBg(int i, int state = UI_NORMAL)
{
    static bool s_alertAbove;
    const bool alert = state == UI_ALERT;
    if (alert) ui_button_block(K, LIST_X, rowY(i), LIST_W, lrows().row_h - 2, state);
    else if (i && !s_alertAbove) fill(LIST_X + 7, rowY(i) - 2, LIST_W - 13, 1, C_DARK);
    s_alertAbove = alert;
}

/* Rows: the name large on top, its note (the age, a tag) right of it, the detail line under (at
 * level 0 of the zoom; lrows() for the others: text a size bigger a step, the lines lower as they
 * grow). R_NAME and R_SUB are the lines' tops in a 40 px block, R_X the text's left. */
#define R_NAME 6
#define R_SUB  24
#define R_X    (LIST_X + 7)
#define R_R    (LIST_R - 6)                /* the notes' right end */

/* A row's name on its top line at the list's size: a name too long for the line takes the second
 * as well, a size smaller if it must (never under 2), so nothing is cut; the detail line then goes
 * (the card has it), and *end, when asked, is where the name's second line ends: what the row
 * holds at its right end still goes beside it when it fits. True when the second line is free. */
static bool rowName(int y, const uz_rows_t &m, const char *name, uint16_t col, const char *note, uint16_t ncol,
                    int *end = NULL)
{
    const int yn = uz_line_y(&m, R_NAME, 0), ys = uz_line_y(&m, R_SUB, 1);
    const int w = R_R - R_X - (note[0] ? shell_text_w(note, m.s) + 6 * m.s : 0);   /* clear of the note: never read as one */
    if (note[0]) txtr(R_R, y + yn, note, m.s, ncol);
    if (shell_text_w(name, m.s) <= w) {
        txt(R_X, y + yn, name, m.s, col);
        return true;
    }
    char l[3][UI_WRAP_LEN];
    for (int s = m.s; s >= 2; --s)
        if (wrapLines(name, s, w, l, 2) == 2) {
            txt(R_X, y + yn, l[0], s, col);
            txt(R_X, y + ys, l[1], s, col);
            if (end) *end = R_X + shell_text_w(l[1], s);
            return false;
        }
    /* past two lines even at size 2 (a name this long does not come from the mesh): three, closer */
    int n = wrapLines(name, 2, w, l, 3), bh = m.row_h - 2, y0 = y + (bh - (n * 12 - 2)) / 2;
    for (int i = 0; i < n; ++i) txt(R_X, y0 + i * 12, l[i], 2, col);
    if (end) *end = R_R;                        /* the row is full */
    return false;
}
/* A row's detail line, left of what its right end holds (rw px): a size smaller if it must, never
 * under 2 (the callers build it to fit at 2), on the line's baseline. */
static void rowSub(int y, const uz_rows_t &m, const char *t, uint16_t col, int rw)
{
    const int w = R_R - R_X - rw;
    int s = m.s;
    while (s > 2 && shell_text_w(t, s) > w) --s;
    txt(R_X, y + uz_line_y(&m, R_SUB, 1) + 5 * (m.s - s), t, s, col);
}
/* Appends " part" to a row's detail line l (n bytes) when the line still fits w px at size s. */
static bool rowAdd(char *l, size_t n, const char *part, int s, int w)
{
    size_t k = strlen(l);
    if (k + 1 + strlen(part) >= n) return false;
    char t[96];
    snprintf(t, sizeof t, "%s%s%s", l, k ? " " : "", part);
    if (shell_text_w(t, s) > w) return false;
    strlcpy(l, t, n);
    return true;
}
/* The same for a node: its name, else its id when the name will not fit. */
static bool rowAddNode(char *l, size_t n, const char *id, int s, int w)
{
    const char *nm = dash_node_name(id);
    return (nm[0] && rowAdd(l, n, nm, s, w)) || rowAdd(l, n, id, s, w);
}

/* An empty list: what is missing and where it comes from, where the rows go. */
static void empty(const char *a, const char *b)
{
    txtc(LIST_X + LIST_W / 2, BODY_Y + 24, a, shell_text_w(a, 3) <= LIST_W - 12 ? 3 : 2, C_DIM);
    if (b) ui_text_box(K, LIST_X + 10, BODY_Y + 50, LIST_W - 20, 62, b, 2, C_DIM);
}

/* ------------------------------------------------------------ OVERVIEW */
/* Four tiles on the menus' columns (a tap jumps to that view), the hourly bars, the last alert
 * (a tap opens its card). */
#define KPI_Y   BODY_Y
#define KPI_H   46
#define KPI_W   75
#define BARS_Y  (KPI_Y + KPI_H + 4)
#define BARS_H  30
#define ALERT_Y (BARS_Y + BARS_H + 4)

static void kpi(int i, const char *label, const char *value, const char *sub, uint16_t c, int state)
{
    int x = LIST_X + i * (KPI_W + 4), y = KPI_Y, w = KPI_W, h = KPI_H;
    ui_button_block(K, x, y, w, h, state);
    txtc(x + w / 2, y + 4, label, 2, C_DIM);
    int s = ui_fit(value, w - 8, 3);
    if (s < 2) s = 2;
    txtc(x + w / 2, y + 16 + (15 - 5 * s) / 2, value, s, C_WHITE);
    txtc(x + w / 2, y + 33, sub, 2, c);
}

static void drawOverview(void)
{
    DashNode *nodes[DASH_NODES];
    int nn = dash_nodes(nodes), up = 0;
    const DashNode *home = nullptr;
    for (int i = 0; i < nn; ++i) {
        if (dash_node_up(*nodes[i])) up++;
        if (nodes[i]->home && !home) home = nodes[i];
    }
    char v[16], sub[40];
    snprintf(v, sizeof(v), "%d/%d", up, nn);
    /* the home node: its name when it fits the tile, else its id (six characters, always fits) */
    snprintf(sub, sizeof(sub), "%s", !home ? "NO HOME" : home->self ? "HOME"
                                     : home->alias[0] && shell_text_w(home->alias, 2) <= KPI_W - 6 ? home->alias : home->id);
    kpi(0, "NODES", v, sub, C_ACCENT, UI_NORMAL);
    snprintf(v, sizeof(v), "%lu", (unsigned long)dash_dets_24h());
    const DashDet *last = dash_det_at(0);
    char a[12];
    ago(a, sizeof(a), last ? last->ms : 0);
    snprintf(sub, sizeof(sub), "%s", last ? a : "-");
    kpi(1, "DETS 24H", v, sub, C_TITLE, UI_NORMAL);
    DashDev *devs[DASH_DEVS];
    int live = dash_devs(devs, true), all = dash_devs(devs, false);
    snprintf(v, sizeof(v), "%d", live);
    snprintf(sub, sizeof(sub), "%d SEEN", all);
    kpi(2, "DEVICES", v, sub, C_ACCENT, UI_NORMAL);            /* the theme's two colours, in turn */
    DashDrone *dr[DASH_DRONES];
    int nd = dash_drones(dr), ndl = dash_drones_live();
    snprintf(v, sizeof(v), "%d", ndl);
    snprintf(sub, sizeof(sub), "%d HEARD", nd);
    kpi(3, "DRONES", v, sub, ndl ? C_RED : C_TITLE, ndl ? UI_ALERT : UI_NORMAL);   /* one in the air: the alert's frame */

    /* detections per hour, the last 24: a read-out, what the bars are and their scale on its left */
    uint16_t h[24];
    dash_hourly(h);
    uint16_t mx = 1;
    for (int i = 0; i < 24; ++i) if (h[i] > mx) mx = h[i];
    const int bw0 = LCD_W - 2 * UI_EDGE;
    ui_block(K, LIST_X, BARS_Y, bw0, BARS_H, UI_NORMAL);
    char cap[16];
    snprintf(cap, sizeof(cap), "MAX %u", mx);
    txt(LIST_X + 8, BARS_Y + 4, "PER HOUR", 2, C_DIM);
    txt(LIST_X + 8, BARS_Y + 17, cap, 2, C_DIM);
    int bx = LIST_X + 8 + max(shell_text_w("PER HOUR", 2), shell_text_w(cap, 2)) + 10;
    const int room = LIST_X + bw0 - 8 - bx, pitch = room / 24, by = BARS_Y + 4, bh = BARS_H - 9;
    bx += (room - 24 * pitch) / 2;
    for (int i = 0; i < 24; ++i) {
        int hh = h[i] * bh / mx;
        if (h[i] && hh < 1) hh = 1;
        if (hh) fill(bx + i * pitch, by + bh - hh, pitch - 2, hh, i == 23 ? C_TITLE : C_ACCENT);
    }
    fill(bx, by + bh + 1, 24 * pitch - 2, 1, C_DARK);   /* the baseline: an hour with none reads as one */

    /* the last alert: a button to its card, red for a minute after it came in. The name has the
     * whole first line; what it was, who heard it and when go under it. */
    const int ay = ALERT_Y, ah = BODY_B - ALERT_Y, tx = LIST_X + 8, tr = LIST_X + bw0 - 8;
    const DashDet *al = dash_last_alert();
    if (!al) {
        ui_block(K, LIST_X, ay, bw0, ah, UI_OFF);
        txtc(LCD_W / 2, ay + (ah - 10) / 2, "NO ALERTS YET", 2, C_DIM);
        return;
    }
    bool fresh = millis() - al->ms < 60000;
    ui_button_block(K, LIST_X, ay, bw0, ah, fresh ? UI_ALERT : UI_NORMAL);
    ago(a, sizeof(a), al->ms);
    const char *nm = devName(al->mac, al->desc);
    char nl[2][UI_WRAP_LEN];
    int n = 1;
    if (shell_text_w(nm, 2) <= tr - tx) strlcpy(nl[0], nm, sizeof nl[0]);
    else if (!(n = wrapLines(nm, 2, tr - tx, nl, 2))) { n = 1; strlcpy(nl[0], nm, sizeof nl[0]); }
    char l[64];
    snprintf(l, sizeof(l), "%s BY", dash_type_code(al->type));
    rowAddNode(l, sizeof(l), al->node, 2, tr - tx - shell_text_w(a, 2) - 8);
    const int pitch2 = n == 1 ? 16 : 13, y0 = ay + (ah - (n * pitch2 + 10)) / 2;
    for (int i = 0; i < n; ++i) txt(tx, y0 + i * pitch2, nl[i], 2, C_WHITE);
    txt(tx, y0 + n * pitch2, l, 2, C_CYAN);
    txtr(tr, y0 + n * pitch2, a, 2, C_TITLE);
}

/* ---------------------------------------------------------------- LIVE */
static void drawLive(void)
{
    int n = dash_det_count();
    const uz_rows_t m = lrows();
    for (int i = 0; i < m.rows; ++i) {
        const DashDet *e = dash_det_at(s_top[V_LIVE] + i);
        if (!e) continue;
        int y = rowY(i);
        bool muted = dash_muted(e->mac);
        rowBg(i);
        char a[12], l[64];
        ago(a, sizeof(a), e->ms);
        const int bar = 36, by = y + uz_line_y(&m, R_SUB, 1) + m.s;   /* the signal's bar at the right end */
        int end;
        if (!rowName(y, m, devName(e->mac, e->desc), muted ? C_DIM : C_WHITE, a, C_DIM, &end)) {
            if (end + 8 <= R_R - bar) rssiBar(R_R - bar, by, bar, 3 * m.s, e->rssi);
            continue;
        }
        const int w = R_R - R_X - bar - 8;
        snprintf(l, sizeof(l), "%s", dash_type_code(e->type));
        rowAddNode(l, sizeof(l), e->node, m.s, w);
        if (muted) rowAdd(l, sizeof(l), "MUTED", m.s, w);
        rowSub(y, m, l, muted ? C_DIM : C_CYAN, bar + 8);
        rssiBar(R_R - bar, by, bar, 3 * m.s, e->rssi);
    }
    if (!n) empty("NO DETECTIONS YET", "LOCAL HITS AND THE FLEET'S SHOW UP HERE");
    strip(n);
}

/* ------------------------------------------------------------- TARGETS */
static DashDev *s_devs[DASH_DEVS];
static int s_ndevs;
static void drawTargets(void)
{
    s_ndevs = dash_devs(s_devs, true);
    const uz_rows_t m = lrows();
    for (int i = 0; i < m.rows; ++i) {
        int k = s_top[V_TARGETS] + i;
        if (k >= s_ndevs) continue;
        const DashDev *d = s_devs[k];
        int y = rowY(i);
        rowBg(i);
        char a[12], l[80], hits[16];
        ago(a, sizeof(a), d->last);
        int end;
        const bool sub = rowName(y, m, devName(d->mac, d->desc), dash_muted(d->mac) ? C_DIM : C_WHITE, a, C_DIM, &end);
        snprintf(hits, sizeof(hits), "%luX", (unsigned long)d->hits);
        const int hw = shell_text_w(hits, m.s) + 10, w = R_R - R_X - hw;
        if (sub || end + hw <= R_R) txtr(R_R, y + uz_line_y(&m, R_SUB, 1), hits, m.s, C_DIM);
        if (!sub) continue;
        /* who heard it and how well, as many as the line holds (the card has them all) */
        snprintf(l, sizeof(l), "%s", dash_type_code(d->type));
        for (int s = 0; s < d->nseen && s < 2; ++s) {
            char p[48];
            const char *nm = dash_node_name(d->seen[s].node);
            snprintf(p, sizeof(p), "%s %d", nm[0] ? nm : d->seen[s].node, d->seen[s].rssi);
            if (rowAdd(l, sizeof(l), p, m.s, w)) continue;
            snprintf(p, sizeof(p), "%s %d", d->seen[s].node, d->seen[s].rssi);
            if (!rowAdd(l, sizeof(l), p, m.s, w)) break;
        }
        rowSub(y, m, l, C_CYAN, hw);
    }
    if (!s_ndevs) empty("NOTHING HEARD LATELY", "DEVICES HEARD IN THE LAST MINUTE SHOW UP HERE");
    strip(s_ndevs);
}

/* --------------------------------------------------------------- FLEET */
static DashNode *s_nodes[DASH_NODES];
static int s_nnodes;
static void drawFleet(void)
{
    s_nnodes = dash_nodes(s_nodes);
    const uz_rows_t m = lrows();
    for (int i = 0; i < m.rows; ++i) {
        int k = s_top[V_FLEET] + i;
        if (k >= s_nnodes) continue;
        const DashNode *n = s_nodes[k];
        int y = rowY(i);
        bool up = dash_node_up(*n);
        rowBg(i);
        char l[80], a[12];
        snprintf(l, sizeof(l), "%s%s", n->alias[0] ? n->alias : n->id, n->self ? " (THIS)" : "");
        const char *tag = up ? dash_node_kind(*n) : "OFFLINE";
        if (!rowName(y, m, l, up ? C_WHITE : C_DIM, tag, up ? C_TITLE : C_DIM)) continue;
        ago(a, sizeof(a), n->heardMs);
        if (n->self)
            snprintf(l, sizeof(l), "%s %s CH%u", n->id, n->home ? "HOME" : "REMOTE", n->ch);
        else if (n->hasStatus)
            snprintf(l, sizeof(l), "%s CH%u %uP %s", n->home ? "HOME" : "REMOTE", n->ch, n->peers, a);
        else
            snprintf(l, sizeof(l), "%s %s %s", n->id, n->home ? "HOME" : "NODE", a);
        rowSub(y, m, l, up ? C_CYAN : C_DIM, 0);
    }
    if (!s_nnodes) empty("NO NODES YET", "THE MESH IS OFF OR NOTHING IS HEARD");
    strip(s_nnodes);
}

/* -------------------------------------------------------------- DRONES */
static DashDrone *s_drones[DASH_DRONES];
static int s_ndrones;
void glass_node_row(GlassRow &r,const DashNode &node)
{
    strlcpy(r.name,node.alias[0] ? node.alias : node.id,sizeof r.name);
    strlcpy(r.tag,node.self ? "SELF" : dash_node_up(node) ? "ONLINE" : "OFFLINE",sizeof r.tag);
    r.seen=node.self ? millis() : node.heardMs;
}

bool dash_glass_list(GlassList &out)
{
    if (s_card!=CARD_NONE || s_actions) return false;
    if (s_view==V_TARGETS) {
        out.title="DEVICES";
        out.count=s_ndevs;
        for(int i=0;i<2 && s_top[V_TARGETS]+i<s_ndevs;++i) {
            const auto &d=*s_devs[s_top[V_TARGETS]+i];
            GlassRow &r=out.rows[i];
            strlcpy(r.name,devName(d.mac,d.desc),sizeof r.name);
            strlcpy(r.tag,dash_type_code(d.type),sizeof r.tag);
            r.rssi=d.lastRssi;
            r.seen=d.last;
        }
        return true;
    }
    if (s_view==V_FLEET) {
        out.title="FLEET";
        out.count=s_nnodes;
        for(int i=0;i<2 && s_top[V_FLEET]+i<s_nnodes;++i)
            glass_node_row(out.rows[i],*s_nodes[s_top[V_FLEET]+i]);
        return true;
    }
    if (s_view==V_DRONES) {
        out.title="DRONES";
        out.count=s_ndrones;
        double lat=0,lon=0;
        float acc=0;
        bool fix=gpsFix(lat,lon,acc);
        for(int i=0;i<2 && s_top[V_DRONES]+i<s_ndrones;++i) {
            const auto &d=*s_drones[s_top[V_DRONES]+i];
            GlassRow &r=out.rows[i];
            const char *alias=dash_alias(d.mac);
            strlcpy(r.name,*alias ? alias : *d.id ? d.id : d.mac,sizeof r.name);
            if (!(d.has & DASH_H_LOC)) strlcpy(r.tag,"NO POS",sizeof r.tag);
            else if (!fix) strlcpy(r.tag,"NO FIX",sizeof r.tag);
            else dist(r.tag,sizeof r.tag,dash_dist_m(lat,lon,d.lat,d.lon));
            r.rssi=d.rssi;
            r.seen=d.last;
        }
        return true;
    }
    if (s_view!=V_LIVE) return false;
    out.title="DETECTIONS";
    out.count=dash_det_count();
    for (int i=0;i<2;++i) {
        const DashDet *e=dash_det_at(s_top[V_LIVE]+i);
        if (!e) break;
        GlassRow &r=out.rows[i];
        strlcpy(r.name,devName(e->mac,e->desc),sizeof r.name);
        strlcpy(r.tag,dash_type_code(e->type),sizeof r.tag);
        r.rssi=e->rssi;
        r.seen=e->ms;
    }
    return true;
}

static void drawDrones(void)
{
    s_ndrones = dash_drones(s_drones);
    const uz_rows_t m = lrows();
    for (int i = 0; i < m.rows; ++i) {
        int k = s_top[V_DRONES] + i;
        if (k >= s_ndrones) continue;
        const DashDrone *d = s_drones[k];
        int y = rowY(i);
        bool live = millis() - d->last < DASH_LIVE_MS;
        rowBg(i, live ? UI_ALERT : UI_NORMAL);
        char l[96], a[12];
        const char *al = dash_alias(d->mac);
        ago(a, sizeof(a), d->last);
        if (!rowName(y, m, al[0] ? al : d->id[0] ? d->id : d->mac, live ? C_WHITE : C_DIM, a, live ? C_WHITE : C_DIM)) continue;
        const int w = R_R - R_X;
        if (d->has & DASH_H_LOC) snprintf(l, sizeof(l), "%dM %.0fM/S", (int)d->alt, d->spd);
        else snprintf(l, sizeof(l), "NO POS");
        if ((d->has & DASH_H_LOC) && (d->plat || d->plon)) {
            char ds[16], p[24];
            dist(ds, sizeof(ds), dash_dist_m(d->lat, d->lon, d->plat, d->plon));
            snprintf(p, sizeof(p), "PILOT %s", ds);
            rowAdd(l, sizeof(l), p, m.s, w);
        } else if (rowAdd(l, sizeof(l), "BY", m.s, w) && !rowAddNode(l, sizeof(l), d->node, m.s, w)) {
            l[strlen(l) - 3] = 0;                       /* no room for who: not "BY" alone */
        }
        rowSub(y, m, l, live ? C_CYAN : C_DIM, 0);
    }
    if (!s_ndrones) empty("NO DRONES HEARD", "SKY SPY NODES AND THE RECON'S SKY SPY MODE REPORT HERE");
    strip(s_ndrones);
}

/* ----------------------------------------------------------------- MAP */
/* Web Mercator, the tiles' own projection (map_tiles.h): a point and its
 * tile pixel come from the same formula, so markers sit on the imagery.
 * The view is a centre in world pixels at an integer zoom. FIT (the default)
 * frames every position; a drag or +/- holds the view where it is put; a
 * drone's ON MAP centres on it and follows it as it flies (at the zoom +/-
 * put, once they put one) until a drag, FIT or ME. Tiles are drawn from the
 * PSRAM cache only, a missing one from its nearest cached ancestor, scaled up. */
#define MP_X LIST_X                      /* the map is a picture area where the lists go, its corners rounded */
#define MP_Y BODY_Y
#define MP_W LIST_W
#define MP_H (BODY_B - BODY_Y)
#define MP_ZMIN 2
#define MP_ZMAX 22                       /* the app's mega zoom: past a layer's deepest tiles they are over-zoomed */
#define MB_N 5                             /* the strip's blocks: + - FIT ME OPT */
#define MB_GAP 4
#define MB_H ((MP_H - (MB_N - 1) * MB_GAP) / MB_N)   /* 22: the five fill the body, the menus' gap apart */
enum { MB_IN, MB_OUT, MB_FIT, MB_ME, MB_OPT };
#define LAYER_TAP_W 120                    /* the corner's layer name: a tap changes the layer */

struct RadarPt { int x, y; uint8_t kind; char key[18]; };   /* kind 1 node, 2 drone, 3 pilot */
/* The session's dots of a frame (drawRadar, map_dots.h): newest first, a pixel each once. */
struct WdDots {
    map_dots_t d;
    map_dots_win_t w;
    int n;                                 /* dots drawn */
};
static uint32_t *s_dotMask;                /* MP_H rows, twice: the map's pixels painted, the dots' middles (map_dots.h) */
static RadarPt s_pts[DASH_NODES + 2 * DASH_DRONES];
static int s_npts;
static int s_mz;                       /* zoom; 0 = not placed yet */
static double s_mcx, s_mcy;            /* centre, world pixels at s_mz */
static double s_fcx, s_fcy;            /* a frame's: on a whole pixel, so its tiles, dots and markers round alike; each by
                                        * itself, a slow glide had them cross to the next pixel one after the other */
static bool s_mfree;                   /* placed by hand (drag, +/-) */
static uint32_t s_mapVer;
static bool s_dragOn;
static int s_dragLx, s_dragLy;

/* MAP's timing for `mapperf` (launcher.h): its frames since the last reset, what each took part by
 * part (us), and how far apart they came while something moved the map. */
enum { MPP_HEAD, MPP_VIEW, MPP_TILES, MPP_WD, MPP_DRONES, MPP_NODES, MPP_OVER, MPP_STRIP, MPP_REST, MPP_PUSH, MPP_N };
static const char *const k_mpp[MPP_N] = { "head", "view", "tiles", "wardrive", "drones", "nodes", "over", "strip", "rest", "push" };
struct mp_run_t { uint32_t n, us, gaps, gapUs, gapMax, last; };   /* frames one after another: each one's time, how far apart */
static struct {
    uint32_t from;                                /* millis() of the reset */
    uint32_t frames, frameUs, frameMax;
    uint32_t us[MPP_N], max[MPP_N];
    mp_run_t finger, two, glide;                  /* while a finger moves the map; a pinch's, scaled live; our place gliding */
    mp_run_t mark;                                /* our own marker's moves on the map, and how far (px) ... */
    int markOff;                                  /* ... off the middle FOLLOW had it at most */
    uint32_t wdPts, trkPts;                       /* the last frame's: devices and track points walked */
} s_mp;
static uint32_t s_mpFr[MPP_N], s_mpT, s_mpF0;
static bool s_mpOn;
static bool s_mapShown;                           /* the panel has the map's last frame (draw) */
static void mpBegin(void)
{
    memset(s_mpFr, 0, sizeof s_mpFr);
    s_mpT = s_mpF0 = micros();
    s_mpOn = true;
}
static void mpMark(int part)                      /* the time since the last mark is this part's */
{
    uint32_t t = micros();
    s_mpFr[part] += t - s_mpT;
    s_mpT = t;
}
static void mpRun(mp_run_t &r, bool on, uint32_t t0, uint32_t us)   /* a frame begun at t0; off: the run is over */
{
    if (!on) { r.last = 0; return; }
    r.n++;
    r.us += us;
    if (r.last) {
        const uint32_t g = t0 - r.last;
        r.gaps++;
        r.gapUs += g;
        if (g > r.gapMax) r.gapMax = g;
    }
    r.last = t0 | 1;
}
static void mpEnd(bool finger, bool glide)
{
    if (!s_mpOn) return;
    s_mpOn = false;
    uint32_t f = micros() - s_mpF0;
    for (int i = 0; i < MPP_N; ++i) {
        s_mp.us[i] += s_mpFr[i];
        if (s_mpFr[i] > s_mp.max[i]) s_mp.max[i] = s_mpFr[i];
    }
    s_mp.frames++;
    s_mp.frameUs += f;
    if (f > s_mp.frameMax) s_mp.frameMax = f;
    mpRun(s_mp.finger, finger, s_mpF0, f);
    mpRun(s_mp.glide, glide && !finger, s_mpF0, f);
}

static void mpMe(int x, int y, bool follow)       /* a frame's: our own marker at x, y */
{
    static double wx0, wy0;
    const double wx = s_fcx + x, wy = s_fcy + y;
    if (wx != wx0 || wy != wy0) mpRun(s_mp.mark, true, micros(), 0);
    wx0 = wx, wy0 = wy;
    const int off = max(abs(x - (MP_X + MP_W / 2)), abs(y - (MP_Y + MP_H / 2)));
    if (follow && off > s_mp.markOff) s_mp.markOff = off;
}

static void addPt(int x, int y, uint8_t kind, const char *key)
{
    if (s_npts >= (int)(sizeof(s_pts) / sizeof(s_pts[0]))) return;
    RadarPt &p = s_pts[s_npts++];
    p.x = x;
    p.y = y;
    p.kind = kind;
    strlcpy(p.key, key, sizeof(p.key));
}

static void world(double la, double lo, int z, double &wx, double &wy)
{
    double n = ldexp(MT_TILE, z), s = sin(fmax(-85.0511, fmin(85.0511, la)) * M_PI / 180);
    wx = (lo + 180.0) / 360.0 * n;
    wy = (0.5 - log((1 + s) / (1 - s)) / (4 * M_PI)) * n;
}

/* A screen offset held within +-10^8 px, far off the map either way, so the int math
 * on it (fill, labels, line) can't overflow, and a NaN position lands off the map
 * instead of wherever lround puts it. */
static int offPx(double v) { return v > -1e8 ? (v < 1e8 ? (int)lround(v) : 100000000) : -100000000; }

/* The view's centre as a latitude (for the scale bar). */
static double centreLat(void)
{
    double n = ldexp(MT_TILE, s_mz);
    return atan(sinh(M_PI * (1 - 2 * s_mcy / n))) * 180 / M_PI;
}

/* The frame's projection (projSetup, once the frame's view is placed): Web Mercator expanded about
 * the view's middle, to the cube in latitude (longitude is linear), in float on the S3's FPU from
 * 1e-7 degree steps (map_proj.h). It replaced world() and offPx() per point, sums in double with a
 * sine and a log (soft float, tens of microseconds a point): a drone's path is up to 8,000 points a
 * frame, the labels up to 512. */
static map_proj_t s_pj;
static void projSetup(void)
{
    const double n = ldexp(MT_TILE, s_mz);
    map_proj_setup(&s_pj, s_mz, s_fcx, s_fcy, centreLat(), s_mcx / n * 360.0 - 180.0);
}

static void project7(int32_t lat7, int32_t lon7, int &x, int &y)
{
    int dx, dy;
    map_proj7(&s_pj, lat7, lon7, &dx, &dy);
    x = MP_X + MP_W / 2 + dx;
    y = MP_Y + MP_H / 2 + dy;
}

static void project(double la, double lo, int &x, int &y)
{
    int dx, dy;
    map_proj(&s_pj, la, lo, &dx, &dy);
    x = MP_X + MP_W / 2 + dx;
    y = MP_Y + MP_H / 2 + dy;
}

/* Zoom by dz keeping the centre where it is. */
static void zoomBy(int dz)
{
    int z = constrain(s_mz + dz, MP_ZMIN, MP_ZMAX);
    s_mcx = ldexp(s_mcx, z - s_mz);
    s_mcy = ldexp(s_mcy, z - s_mz);
    s_mz = z;
}

/* The tiles under the map, from the cache: the tile itself, else its
 * nearest cached ancestor scaled up, else dark. Asks for the missing ones,
 * the centre's last (the loader takes the newest first). */
static void drawTiles(int layer)
{
    const int z = s_mz, zs = min(z, map_layer_max(layer)), over = z - zs;
    const long n = 1L << z;
    const double left = s_fcx - MP_W / 2, top = s_fcy - MP_H / 2;      /* whole pixels */
    const long tx0 = (long)floor(left / MT_TILE), ty0 = (long)floor(top / MT_TILE);
    const long tx1 = (long)floor((left + MP_W - 1) / MT_TILE), ty1 = (long)floor((top + MP_H - 1) / MT_TILE);
    const uint16_t dark = rgb565_swapped(12, 16, 26);
    const int gx = MP_X + (int)(tx0 * (double)MT_TILE - left), gy = MP_Y + (int)(ty0 * (double)MT_TILE - top);   /* where the first one starts */
    struct Ask { long x, y; long d; } ask[16];
    int nask = 0;
    map_tiles_lock();
    map_tiles_frame();
    for (long ty = ty0; ty <= ty1; ++ty)
        for (long tx = tx0; tx <= tx1; ++tx) {
            /* this tile's part of the screen */
            int sx0 = gx + (int)(tx - tx0) * MT_TILE, sy0 = gy + (int)(ty - ty0) * MT_TILE;
            int xa = max(sx0, MP_X), xb = min(sx0 + MT_TILE, MP_X + MP_W);
            int ya = max(sy0, MP_Y), yb = min(sy0 + MT_TILE, MP_Y + MP_H);
            if (xa >= xb || ya >= yb) continue;
            if (ty < 0 || ty >= n) { fill(xa, ya, xb - xa, yb - ya, C_BLACK); continue; }
            long wx = ((tx % n) + n) % n;
            const uint16_t *img = map_tile_peek(layer, zs, wx >> over, ty >> over);
            int k = over;
            if (!img && nask < 16) {
                long dx = tx * MT_TILE + MT_TILE / 2 - (long)s_fcx, dy = ty * MT_TILE + MT_TILE / 2 - (long)s_fcy;
                ask[nask++] = { wx >> over, ty >> over, dx * dx + dy * dy };
            }
            for (int a = 1; !img && a <= 6 && zs - a >= 0 && over + a < 8; ++a) {
                img = map_tile_peek(layer, zs - a, wx >> (over + a), ty >> (over + a));
                k = over + a;
            }
            if (!img) { fill(xa, ya, xb - xa, yb - ya, dark); continue; }
            /* source pixel = sub-tile offset + display pixel >> k */
            int sub = MT_TILE >> k;
            int ox = (int)(wx & ((1L << k) - 1)) * sub, oy = (int)(ty & ((1L << k) - 1)) * sub;
            for (int y = ya; y < yb; ++y) {
                const uint16_t *src = img + (size_t)(oy + ((y - sy0) >> k)) * MT_TILE + ox;
                uint16_t *d = cv + y * LCD_W;
                if (!k) memcpy(d + xa, src + (xa - sx0), (size_t)(xb - xa) * 2);   /* the tile itself: its rows */
                else
                    for (int x = xa; x < xb; ++x) d[x] = src[(x - sx0) >> k];
            }
        }
    /* farthest first, so the centre's tile is the newest request */
    for (int i = 0; i < nask; ++i)
        for (int j = i + 1; j < nask; ++j)
            if (ask[j].d > ask[i].d) { Ask t = ask[i]; ask[i] = ask[j]; ask[j] = t; }
    for (int i = 0; i < nask; ++i) map_tile(layer, zs, ask[i].x, ask[i].y);
    map_tiles_unlock();
}

/* A map marker from the board's art (a 4-bit alpha mask) centred on x, y:
 * a black edge round it so it reads on imagery, then the colour. */
static void marker(int x, int y, const uint8_t *m, int w, int h, uint16_t col)
{
    int x0 = x - w / 2, y0 = y - h / 2;
    auto in = [&](int px, int py) { return px >= s_wx0 && px < s_wx1 && py >= s_wy0 && py < s_wy1; };
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i)
            if (m[j * w + i] > 6)
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        if (in(x0 + i + dx, y0 + j + dy)) cv[(y0 + j + dy) * LCD_W + x0 + i + dx] = C_BLACK;
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i)
            if (m[j * w + i] > 6 && in(x0 + i, y0 + j)) cv[(y0 + j) * LCD_W + x0 + i] = col;
}

/* Text with a black outline, readable on imagery; kept on the map (a label by a marker at its edge
 * goes under the edge, never over the header, the strip or the bar). */
static void txtOut(int x, int y, const char *t, uint16_t c)
{
    static const uint8_t *g;                 /* size 2's glyphs */
    if (!g) {
        const uint8_t *px;
        const uint32_t *off;
        int smin, smax;
        shell_font_aa(&px, &off, &smin, &smax);
        g = px + off[2 - smin];
    }
    map_text(cv + MP_Y * LCD_W + MP_X, LCD_W, MP_W, MP_H, x - MP_X, y - MP_Y, t, g, 2, c, C_BLACK);   /* each pixel once */
}
/* A marker's label dx right of it, or as far left of it when it would run off the map's right edge,
 * always whole inside the frame: by the top or bottom edge it moves in, and with room on neither side
 * (or its marker off the map) there is none, never a label cut by the edge. */
static void mapLabel(int x, int y, int dx, const char *t, uint16_t c)
{
    const int in = 3;                                            /* clear of the frame and its corners */
    if (x < MP_X || x >= MP_X + MP_W || y < MP_Y || y >= MP_Y + MP_H) return;
    int w = shell_text_w(t, 2), lx = x + dx, ly = y - 5;
    if (lx + w > MP_X + MP_W - in) lx = x - dx - w;
    if (lx < MP_X + in) return;
    if (ly < MP_Y + in) ly = MP_Y + in;
    if (ly + 10 > MP_Y + MP_H - in) ly = MP_Y + MP_H - in - 10;
    txtOut(lx, ly, t, c);
}

/* A 1-2-5 distance whose bar fits in max px. */
static void scaleBar(void)
{
    double mpp = 156543.03392 * cos(centreLat() * M_PI / 180) / ldexp(1, s_mz);
    double t = mpp * 60, dec = pow(10, floor(log10(t))), d = dec;
    for (double st : { 5.0, 2.0, 1.0 })
        if (st * dec <= t) { d = st * dec; break; }
    int w = (int)lround(d / mpp);
    char l[16];
    dist(l, sizeof(l), d);
    int x = MP_X + 6, y = MP_Y + MP_H - 7;   /* bottom left, clear of the frame's corner */
    fill(x - 1, y - 1, w + 2, 4, C_BLACK);
    fill(x, y, w, 2, C_WHITE);
    fill(x - 1, y - 5, 3, 5, C_BLACK);
    fill(x + w - 1, y - 5, 3, 5, C_BLACK);
    fill(x, y - 4, 1, 4, C_WHITE);
    fill(x + w - 1, y - 4, 1, 4, C_WHITE);
    txtOut(x + 4, y - 13, l, C_WHITE);
}

/* The strip's buttons: dim when they would do nothing, lit while their mode is on (ME following). */
static void mapBlock(int i, const char *label, int sc, int state, uint16_t c)
{
    int y = BODY_Y + i * (MB_H + MB_GAP);
    ui_button_block(K, STRIP_X, y, STRIP_W, MB_H, state);
    if (shell_text_w(label, sc) > STRIP_W - 6) sc = 2;
    txtc(STRIP_X + STRIP_W / 2, y + (MB_H - 5 * sc) / 2, label, sc, state == UI_OFF ? C_DARK : c);
}

/* This Recon's position on the map, in real time between fixes (the app's
 * MapGlide, the same way): dead reckoning. The marker heads for where we are
 * now, worked out from the last fix (at the time it was taken: gpsFix's fixMs,
 * a phone fix back-dated by its age) plus our speed and heading for the time
 * since, up to half again the usual gap between fixes (4 to 5 s, so a
 * Bluetooth stall of a few seconds does not stop it; braking, the next fix
 * pulls it back).
 *
 * Speed and heading are the GPS's own when it gives them (gpsMotion: RMC's, or
 * the phone's, Doppler and true at the fix); otherwise they are worked out
 * from fixes half a second or more apart. Between fixes the heading turns as
 * we do: by the IMU's gyro (imu.h, read every 10 ms) when the board has one,
 * else at the rate the last two headings turned, so the marker follows a bend
 * instead of running straight off it. The marker rides that point: it moves
 * as the point moves and closes only the error (a new fix landing elsewhere)
 * over 0.35 s, so at a steady speed it is not behind us. Standing still
 * (under 0.8 m/s) it settles on the fix. A jump of over 300 m snaps. */
static bool s_meMoving;
static uint32_t s_glideAt, s_glideMs = 80;   /* its last frame's start; the next is due this long after (glidePace) */
static uint8_t s_glideGap;                   /* the loop's passes since that frame */

/* `mapdrive` (launcher.h): the MAP as if this Recon drove, a fix a second as a GPS gives them, for its
 * timing on the bench. The map alone: the GPS, the wardrive and the logs keep the real fix. */
#define DRV_MS 180000UL                  /* over by itself */
static struct { bool on; double la, lo; float mps, crs; uint32_t t0; } s_drv;
static bool drvOn(void)
{
    if (s_drv.on && millis() - s_drv.t0 > DRV_MS) s_drv.on = false;
    return s_drv.on;
}
static bool meFix(double &la, double &lo, float &acc, uint32_t *ms)
{
    if (!drvOn()) return gpsFix(la, lo, acc, nullptr, ms);
    const uint32_t s = (millis() - s_drv.t0) / 1000;
    const double d = (double)s_drv.mps * s, h = s_drv.crs * M_PI / 180;
    la = s_drv.la + d * cos(h) / 111195.0;
    lo = s_drv.lo + d * sin(h) / (111195.0 * cos(s_drv.la * M_PI / 180));
    acc = 5;
    *ms = s_drv.t0 + s * 1000;
    return true;
}
static bool meMotion(float &mps, float &crs)
{
    if (!drvOn()) return gpsMotion(mps, crs);
    mps = s_drv.mps;
    crs = s_drv.crs;
    return true;
}

/* Our place on the map, this frame's: the next is due when it has moved a pixel, and GLIDE_REST passes
 * of the loop have gone by: a drive goes on for hours, and the wardrive takes so many devices a pass, the
 * C5's link so many bytes (as many a second as when a frame came every 140 ms: the passes between two are
 * short ones, shell_hurry). At 80 ms whatever it did, walking drew a dozen frames for each that looked
 * any different, and a car's map went in jumps. */
#define GLIDE_MIN 40
#define GLIDE_MAX 250
#define GLIDE_REST 3
static void glidePace(double wx, double wy)      /* it, in world pixels at s_mz */
{
    static double wx0, wy0;
    static int z0;
    const uint32_t now = millis(), dt = now - s_glideAt;
    const double px = hypot(wx - wx0, wy - wy0);
    s_glideMs = 80;                      /* nothing to go by yet: a zoom, or the first in a while */
    if (z0 == s_mz && dt && dt < 1000) s_glideMs = (uint32_t)fmin(GLIDE_MAX, fmax(GLIDE_MIN, dt / fmax(px, 1e-3)));
    wx0 = wx, wy0 = wy, z0 = s_mz, s_glideAt = now, s_glideGap = 0;
}

static double metresBetween(double la1, double lo1, double la2, double lo2)
{
    double k = M_PI / 180, x = (lo2 - lo1) * k * cos((la1 + la2) * k / 2), y = (la2 - la1) * k;
    return sqrt(x * x + y * y) * 6371000.0;
}
static bool smoothFix(double &la, double &lo, float &acc)
{
    static bool have;
    static double sla, slo;              /* shown */
    static double fla, flo, vfla, vflo;  /* the last fix, the one speed was last worked out from */
    static double tla, tlo;              /* where we are by dead reckoning, run on each frame */
    static double mps, crs, turn;        /* m/s, degrees from north, deg/s */
    static double gapS = 1.0;            /* the usual time between fixes */
    static float gyro0;                  /* the IMU's heading at the fix */
    static uint32_t fms, vfms, cms, frameMs;
    double a, b;
    float c;
    uint32_t ms = 0;
    s_meMoving = false;
    if (!meFix(a, b, c, &ms)) { have = false; return false; }
    uint32_t now = millis();
    acc = c;
    bool gyro = imu_ok();
    if (!have || metresBetween(sla, slo, a, b) > 300) {
        have = true;
        sla = fla = vfla = tla = a;
        slo = flo = vflo = tlo = b;
        mps = crs = turn = 0;
        fms = vfms = cms = ms;
        frameMs = now;
        la = a, lo = b;
        return true;
    }
    if (ms != fms) {                     /* a new fix */
        float gm, gc;
        bool measured = meMotion(gm, gc);
        double dt = (int32_t)(ms - vfms) / 1000.0;
        if (dt >= 0.5 && dt <= 5) gapS = gapS * 0.7 + dt * 0.3;
        double nm = mps, nc = crs;
        if (measured) {                  /* the GPS's own: Doppler */
            nm = gm;
            if (gc >= 0) nc = gc;
            else if (nm >= 0.8) measured = false;   /* moving with no course: from the fixes */
        }
        if (!measured && dt >= 0.5) {    /* fixes closer together say where, not how fast */
            double d = metresBetween(vfla, vflo, a, b);
            nm = dt > 5 ? 0 : d / dt;
            if (nm >= 0.8) nc = fmod(atan2((b - vflo) * cos(a * M_PI / 180), a - vfla) * 180 / M_PI + 360, 360);
        }
        if (dt >= 0.5) vfla = a, vflo = b, vfms = ms;
        if (nm < 0.8) nm = 0;
        double cdt = (int32_t)(ms - cms) / 1000.0;
        if (nm > 2 && mps > 2 && cdt >= 0.3 && cdt <= 3) {   /* how fast the heading turns */
            double d = fmod(nc - crs + 540, 360) - 180;
            turn = turn * 0.3 + fmax(-60.0, fmin(60.0, d / cdt)) * 0.7;
        } else turn = 0;
        if (nc != crs || nm != mps) cms = ms;
        mps = nm, crs = nc;
        fla = tla = a, flo = tlo = b, fms = ms;
        gyro0 = gyro ? imu_heading() : 0;
        /* the time since the fix was taken: run on from it at once */
        double since = fmin(fmax(0.0, (int32_t)(now - fms) / 1000.0), 4.0);
        if (mps > 0) {
            double h = crs * M_PI / 180;
            tla += mps * since * cos(h) / 111195.0;
            tlo += mps * since * sin(h) / (111195.0 * cos(tla * M_PI / 180));
        }
    }
    double maxAhead = fmin(fmax(gapS * 1.5, 4.0), 5.0);   /* 4 s: rides out a Bluetooth stall */
    double dt = fmin(fmax(0.0, (now - frameMs) / 1000.0), 0.25);
    frameMs = now;
    bool ahead = mps > 0 && (int32_t)(now - fms) < (int32_t)(maxAhead * 1000);
    double rla = 0, rlo = 0;             /* how far the dead-reckoned point moved this frame */
    if (ahead) {
        double h = crs + (gyro && mps > 2 ? imu_heading() - gyro0 : turn * (int32_t)(now - fms) / 1000.0);
        h *= M_PI / 180;
        rla = mps * dt * cos(h) / 111195.0;
        rlo = mps * dt * sin(h) / (111195.0 * cos(tla * M_PI / 180));
        tla += rla, tlo += rlo;
    }
    double k = 1 - exp(-dt / 0.35);
    double bla = sla + rla, blo = slo + rlo;   /* ride it, then close a share of the error */
    sla = bla + (tla - bla) * k;
    slo = blo + (tlo - blo) * k;
    if (!ahead && metresBetween(sla, slo, tla, tlo) < 0.05) sla = tla, slo = tlo;
    else s_meMoving = true;
    la = sla, lo = slo;
    return true;
}

/* In NO MAP TILES' place when there is a card but not one the Recon reads: the way to FORMAT CARD, a button (on a
 * layer's map, which has taps of its own, where to find it), and while it formats how far it is. */
static struct { int x, y, w, h; } s_cardBtn;                /* w 0: not shown */
static bool cardBlock(int x, int y, int w, int h)
{
    sdfmt_info_t f;
    sdfmt_info(&f);
    if (!f.running && map_sd_in() != 1) return false;
    if (f.running) {
        char t[8];
        snprintf(t, sizeof t, "%u%%", f.pct);
        ui_button(K, x, y, w, h, UI_ARMED, "FORMATTING THE CARD", C_WHITE, t, C_YELLOW);
    } else if (!s_layer) {
        ui_button(K, x, y, w, h, UI_NORMAL, "CARD NOT FAT32", C_TITLE, "FORMAT CARD", C_WHITE);
    } else {
        ui_block(K, x, y, w, h, UI_NORMAL);
        txtc(x + w / 2, y + 6, "CARD NOT FAT32", 2, C_TITLE);
        txtc(x + w / 2, y + 22, "FORMAT IT IN", 2, C_WHITE);
        txtc(x + w / 2, y + 36, "SETTINGS > MAPS", 2, C_WHITE);
    }
    if (!s_layer) s_cardBtn = { x, y, w, h };
    return true;
}

static void drawRadar(void)
{
    DashNode *nodes[DASH_NODES];
    int nn = dash_nodes(nodes);
    DashDrone *dr[DASH_DRONES];
    int nd = dash_drones(dr);
    int layer = map_layer();
    /* what has a position */
    double la[64], lo[64];
    int np = 0;
    for (int i = 0; !s_layer && i < nn && np < 64; ++i)
        if (nodes[i]->hasPos) { la[np] = nodes[i]->lat; lo[np] = nodes[i]->lon; np++; }
    const DashDrone *focus = s_focus[0] ? dash_drone_by(s_focus) : nullptr;
    if (focus && !(focus->has & DASH_H_LOC)) focus = nullptr;
    if (s_layer && s_layer->frame) np = s_layer->frame(la, lo, 64);   /* a layer's map frames its own places */
    for (int i = 0; !s_layer && i < nd && np < 62; ++i) {
        if (!(dr[i]->has & DASH_H_LOC) || millis() - dr[i]->last > 10 * 60000UL) continue;
        la[np] = dr[i]->lat; lo[np] = dr[i]->lon; np++;
        if (dr[i]->plat || dr[i]->plon) { la[np] = dr[i]->plat; lo[np] = dr[i]->plon; np++; }
    }
    /* wardriven devices, per WD / OPEN (none under a layer: its map is its own) */
    const int wdf = s_layer ? 0 : map_opt(MO_WD), wopen = map_opt(MO_OPEN);
    auto wdShown = [&](const MapPt *p) {
        if (!p->hasPos || !wdf || (wdf >= 2 && p->radio != wdf - 2)) return false;
        return !wopen || (p->radio == 0 && p->open);
    };
    if (!np && wdf)
        for (int i = 0; i < map_points_count() && np < 64; ++i) {
            const MapPt *p = map_point(i);
            if (wdShown(p)) { la[np] = p->lat; lo[np] = p->lon; np++; }
        }
    /* this Recon's own fix: FOLLOW keeps it in the middle */
    double mla = 0, mlo = 0;
    float macc = 0;
    bool me = smoothFix(mla, mlo, macc);
    bool follow = me && map_opt(MO_FOLLOW) && !focus;
    /* a layer's band and buttons cover the map's top and foot (lt, lb px): what is framed or
     * followed goes in the middle of the rest */
    const int lt = s_layer ? s_layer->top : 0, lb = s_layer ? s_layer->bottom : 0;
    if (follow) {
        if (!s_mz) s_mz = 17;
        world(mla, mlo, s_mz, s_mcx, s_mcy);
        s_mcy -= (lt - lb) / 2.0;
    }
    if (focus && s_mfree && s_mz) {           /* on a drone at a zoom put by hand (+, -, a pinch): it moves, the map with it */
        world(focus->lat, focus->lon, s_mz, s_mcx, s_mcy);
        s_mcy -= (lt - lb) / 2.0;
    }
    /* where the view is */
    if (!follow && (!s_mfree || !s_mz)) {
        if (np) {
            double x0 = 1e18, x1 = -1e18, y0 = 1e18, y1 = -1e18;
            for (int i = 0; i < np; ++i) {
                double wx, wy;
                world(la[i], lo[i], 0, wx, wy);
                x0 = fmin(x0, wx); x1 = fmax(x1, wx); y0 = fmin(y0, wy); y1 = fmax(y1, wy);
            }
            double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
            if (focus) {                           /* centred on the drone, everything still framed */
                world(focus->lat, focus->lon, 0, cx, cy);
                x0 = cx - fmax(cx - x0, x1 - cx); x1 = 2 * cx - x0;
                y0 = cy - fmax(cy - y0, y1 - cy); y1 = 2 * cy - y0;
            }
            int z = 17;                            /* one point, or a few metres apart */
            double sx = x1 - x0, sy = y1 - y0;
            if (sx > 0 || sy > 0) {
                double zx = sx > 0 ? log2((MP_W - 28) / sx) : 30, zy = sy > 0 ? log2(fmax(16.0, MP_H - 28 - lt - lb) / sy) : 30;
                z = (int)floor(fmin(zx, zy));
            }
            s_mz = constrain(z, MP_ZMIN, 18);
            s_mcx = ldexp(cx, s_mz);
            s_mcy = ldexp(cy, s_mz) - (lt - lb) / 2.0;
        } else if (!s_mz) {
            double hla, hlo;
            int hz;
            if (!map_home(&hla, &hlo, &hz)) { hla = 20; hlo = 0; hz = MP_ZMIN; }
            s_mz = constrain(hz, MP_ZMIN, MP_ZMAX);
            world(hla, hlo, s_mz, s_mcx, s_mcy);
        }
    }

    s_fcx = floor(s_mcx + 0.5);
    s_fcy = floor(s_mcy + 0.5);
    double mwx = 0, mwy = 0;                  /* this Recon's place in world pixels */
    if (me) {
        world(mla, mlo, s_mz, mwx, mwy);
        glidePace(mwx, mwy);
    }
    s_wx0 = MP_X, s_wy0 = MP_Y, s_wx1 = MP_X + MP_W, s_wy1 = MP_Y + MP_H;   /* everything of the map stays on it */
    projSetup();
    mpMark(MPP_VIEW);
    drawTiles(layer);
    mpMark(MPP_TILES);
    s_mp.wdPts = s_mp.trkPts = 0;
    s_npts = 0;
    const bool optTracks = map_opt(MO_TRACKS), optPilots = map_opt(MO_PILOTS), optLabels = map_opt(MO_LABELS),
               optAcc = map_opt(MO_ACC);
    int nwd = 0;
    if (wdf) {
        /* the whole session (map_session_pt: every device placed since NEW SESSION, past the
         * WARDRIVE table's 512), dots as they come in, in the theme's title colour (the layer
         * picks a radio); their positions are kept projected (0 .. 2^32), so each is a multiply,
         * not a Mercator sum */
        const int nw = map_dots_words(MP_W);
        if (!s_dotMask) s_dotMask = (uint32_t *)heap_caps_malloc(2 * MP_H * nw * 4, MALLOC_CAP_SPIRAM);
        WdDots wd = {};
        map_dots_setup(&wd.d, s_mz >= 18 ? 4 : 2);   /* a circle, a little bigger zoomed in close */
        wd.w = { cv, LCD_W, MP_X, MP_Y, MP_W, MP_H, s_dotMask, s_dotMask + MP_H * nw, C_TITLE, C_BLACK };
        if (s_dotMask) memset(s_dotMask, 0, 2 * MP_H * nw * 4);
        s_mp.wdPts = map_session_count();
        if (s_dotMask)
            map_session_each(s_mz, mfx_centre(s_fcx), mfx_centre(s_fcy), MP_W / 2 + 4, MP_H / 2 + 4,
                             wdf >= 2 ? wdf - 2 : -1, wopen, [](int dx, int dy, void *c) {
                                 WdDots &w = *(WdDots *)c;
                                 int x = MP_X + MP_W / 2 + dx, y = MP_Y + MP_H / 2 + dy;
                                 if (x < MP_X - 4 || x >= MP_X + MP_W + 4 || y < MP_Y - 4 || y >= MP_Y + MP_H + 4) return;
                                 w.n++;
                                 map_dots_paint(&w.d, &w.w, x, y);
                             }, &wd);
        nwd = wd.n;
        /* names, zoomed in close: the table's (the devices heard lately) */
        for (int i = 0; optLabels && s_mz >= 18 && i < map_points_count(); ++i) {
            const MapPt *p = map_point(i);
            if (!wdShown(p) || !p->name[0]) continue;
            int x, y;
            project(p->lat, p->lon, x, y);
            if (x < MP_X - 4 || x >= MP_X + MP_W + 4 || y < MP_Y - 4 || y >= MP_Y + MP_H + 4) continue;
            mapLabel(x, y, 6, p->name, C_TITLE);
        }
    }
    mpMark(MPP_WD);
    /* the drones; the one the map is on (s_focus) last, over the rest, and it and its path
     * whatever DRONES and TRACKS say, however long ago it was heard */
    for (int k2 = 0; k2 < 2 * nd; ++k2) {
        const DashDrone *d = dr[k2 % nd];
        const bool on = s_focus[0] && !strcasecmp(d->mac, s_focus);
        if (on != (k2 >= nd) || (!on && !map_opt(MO_DRONES))) continue;
        if (!(d->has & DASH_H_LOC) || (!on && millis() - d->last > 10 * 60000UL)) continue;
        bool live = millis() - d->last < DASH_LIVE_MS;
        int x, y, px0, py0;
        uint16_t tc = live ? C_RED : C_DIM;
        /* its path, the whole flight (dash_track.h), a solid line (2 px for the drone the map is
         * on), a stretch flown unseen too: a point within a pixel of the last one drawn is passed
         * over, so a long flight costs what its length on screen does */
        const DashTrk &t = d->trk;
        if ((optTracks || on) && t.n > 1) {
            s_mp.trkPts += t.n;
            project7(t.pt[0].lat7, t.pt[0].lon7, px0, py0);
            for (uint32_t k = 1; k < t.n; ++k) {
                project7(t.pt[k].lat7, t.pt[k].lon7, x, y);
                if (abs(x - px0) <= 1 && abs(y - py0) <= 1 && k + 1 < t.n) continue;
                dash_map_line(px0, py0, x, y, tc, false, on);
                px0 = x;
                py0 = y;
            }
        }
        project(d->lat, d->lon, x, y);
        if (optPilots && (d->plat || d->plon)) {
            int qx, qy;
            project(d->plat, d->plon, qx, qy);
            line(x, y, qx, qy, C_TITLE, true);
            fill(qx - 3, qy - 3, 7, 7, C_BLACK);
            fill(qx - 2, qy - 2, 5, 5, C_TITLE);
            if (qx >= MP_X && qx < MP_X + MP_W && qy >= MP_Y && qy < MP_Y + MP_H) addPt(qx, qy, 3, d->mac);
        }
        uint16_t c = live ? C_RED : C_DIM;
        marker(x, y, k_icon_m_quad, ICON_M_QUAD_W, ICON_M_QUAD_H, c);   /* the FPV board's quad: drones, on every map */
        if (live && d->spd > 0.5f) {               /* heading tick */
            float r = d->hdg * (float)M_PI / 180;
            line(x, y, x + (int)lroundf(12 * sinf(r)), y - (int)lroundf(12 * cosf(r)), c);
        }
        if (on) { circle(x, y, 8, C_BLACK); circle(x, y, 7, C_WHITE); }
        const char *al = dash_alias(d->mac);
        if (optLabels) mapLabel(x, y, 8, al[0] ? al : d->id[0] ? d->id : d->mac, c);
        if (x >= MP_X && x < MP_X + MP_W && y >= MP_Y && y < MP_Y + MP_H) addPt(x, y, 2, d->mac);
    }
    mpMark(MPP_DRONES);
    /* This Recon, and what rides with it, are where our place has glided to by now. The node list has
     * the last fix, put there once a second: our own marker jumped once a second at every zoom, and
     * under FOLLOW slid back from the middle between two. */
    const int mex = MP_X + MP_W / 2 + offPx(mwx - s_fcx), mey = MP_Y + MP_H / 2 + offPx(mwy - s_fcy);
    if (me) {
        mpMe(mex, mey, follow);
        /* off the map, a marker's size and its accuracy's circle past the edge, it glides unseen: no frames for that */
        const double mpp = 156543.03392 * cos(mla * M_PI / 180) / ldexp(1, s_mz);
        const int past = 40 + (optAcc && macc > 0 ? (int)fmin(1e6, macc / mpp) : 0);
        if (!follow && (mex < MP_X - past || mex >= MP_X + MP_W + past || mey < MP_Y - past || mey >= MP_Y + MP_H + past))
            s_meMoving = false;
    }
    for (int i = 0; i < nn; ++i) {
        const DashNode *n = nodes[i];
        if (!n->hasPos || !map_opt(MO_NODES)) continue;
        int x = mex, y = mey;
        if (!me || !(n->self || gpsRides(n->id))) project(n->lat, n->lon, x, y);
        double mpp = 156543.03392 * cos(n->lat * M_PI / 180) / ldexp(1, s_mz);
        if (optAcc && n->acc > 0 && n->acc / mpp > 6) circle(x, y, (int)(n->acc / mpp), C_ACCENT);
        uint16_t c = C_ACCENT;                     /* every node the theme's accent */
        marker(x, y, k_icon_m_skull, ICON_M_SKULL_W, ICON_M_SKULL_H, c);   /* the mesh's skull */
        char self[7];
        rbmesh_self_id(self);
        if (optLabels && strcmp(n->id, self)) mapLabel(x, y, 7, dash_node_name(n->id), c);   /* not our own name */
        if (x >= MP_X && x < MP_X + MP_W && y >= MP_Y && y < MP_Y + MP_H) addPt(x, y, 1, n->id);
    }
    if (s_layer && s_layer->draw) s_layer->draw();   /* over the tiles, drones and nodes; under this Recon */
    bool selfShown = false;
    for (int i = 0; i < nn; ++i)
        if (nodes[i]->self && nodes[i]->hasPos && map_opt(MO_NODES)) selfShown = true;
    if (me && !selfShown) {                  /* this Recon: a ring and a dot */
        const int x = mex, y = mey;
        double mpp = 156543.03392 * cos(mla * M_PI / 180) / ldexp(1, s_mz);
        if (optAcc && macc > 0 && macc / mpp > 8) circle(x, y, (int)(macc / mpp), C_CYAN);
        circle(x, y, 6, C_BLACK);
        circle(x, y, 5, C_WHITE);
        fill(x - 3, y - 3, 7, 7, C_BLACK);
        fill(x - 2, y - 2, 5, 5, C_CYAN);
    }

    mpMark(MPP_NODES);
    /* the map is the screen: no layer, zoom, tile or count text over it; only a lock
     * says itself (centred on a drone, following you), in the corner, and the tiles'
     * credit sits bottom right, as Esri's terms want it where its tiles show (a tap on
     * it opens MAP DATA, the rest of it) */
    const char *credit = map_layer_credit(layer);     /* size 2, the smallest that reads on this panel */
    const int cy = MP_Y + MP_H - 14, cr = MP_X + MP_W - 5;
    txtOut(cr - shell_text_w(credit, 2), cy, credit, C_WHITE);
    if (wdf && nwd) {                     /* the wardrive count, bottom right of the map, over the credit */
        char w[16];
        snprintf(w, sizeof w, "WD %d", nwd);
        txtOut(cr - shell_text_w(w, 2), cy - 13, w, C_WHITE);
    }
    if (focus) txtOut(MP_X + 5, MP_Y + 4, "ON DRONE", C_RED);
    else if (follow) txtOut(MP_X + 5, MP_Y + 4, "FOLLOWING", C_CYAN);
    s_cardBtn.w = 0;
    if (map_tiles_none()) {                /* nothing to draw a map from: say so, and how (a layer's band over the top: above its buttons) */
        int bw = 210, bh = 50, bx = MP_X + (MP_W - bw) / 2, by = lt ? MP_Y + MP_H - lb - bh - 4 : MP_Y + 14;
        if (!cardBlock(bx, by, bw, bh)) {
            ui_block(K, bx, by, bw, bh, UI_NORMAL);
            txtc(bx + bw / 2, by + 6, "NO MAP TILES", 2, C_TITLE);
            txtc(bx + bw / 2, by + 22, "ADD AN SD CARD OF MAPS", 2, C_WHITE);
            txtc(bx + bw / 2, by + 36, "THE APP MAKES ONE", 2, C_WHITE);
        }
    }
    if (map_opt(MO_SCALE)) scaleBar();
    if (s_layer && s_layer->over) s_layer->over();   /* the layer's band and buttons, over all of it, in the map's window */
    s_wx0 = 0, s_wy0 = 0, s_wx1 = LCD_W, s_wy1 = LCD_H;
    mpMark(MPP_OVER);
    ui_area_round(K, MP_X, MP_Y, MP_W, MP_H);

    /* the strip */
    mapBlock(MB_IN, "+", 3, s_mz < MP_ZMAX ? UI_NORMAL : UI_OFF, C_CYAN);
    mapBlock(MB_OUT, "-", 3, s_mz > MP_ZMIN ? UI_NORMAL : UI_OFF, C_CYAN);
    mapBlock(MB_FIT, "FIT", 2, (s_mfree || focus || follow) && np ? UI_NORMAL : UI_OFF, C_CYAN);
    mapBlock(MB_ME, "ME", 2, follow ? UI_LIVE : UI_NORMAL, follow ? ui_ink(UI_LIVE) : C_ACCENT);
    mapBlock(MB_OPT, s_layer && s_layer->last ? s_layer->last : "OPT", 2, UI_NORMAL, C_ACCENT);   /* a layer's own last block */
    s_mapVer = map_tiles_version();
    mpMark(MPP_STRIP);
}

/* --------------------------------------------------------------- cards */
/* Lines (a small label, the value beside it, wrapped under itself: nothing is cut) over one row of
 * up to four buttons. A card longer than its room has pages: the bar's dots, a swipe, a tap on its
 * lines or USR2 turn them. The node card's actions are a 4 x 2 grid of buttons of their own
 * (ACTIONS), the menus' eight a page. */
#define CL_Y0  (BODY_Y + 1)
#define CL_DY  13
#define CL_N   7                            /* lines a page, over the buttons */
#define CL_LX  8                            /* the labels: "HEARD BY" and "OPERATOR", the longest, 62 px */
#define CL_VX  80                           /* the values, 10 px clear of the longest label */
#define CL_MAX 32
#define BT_H   32
#define BT_Y   (BODY_B - BT_H)
#define AG_W   75
#define AG_H   UI_TH
struct Btn { const char *label; uint16_t color; uint8_t act; };
static Btn s_btns[8];
static int s_nbtn;
enum { A_BACK = 1, A_MUTE, A_ALIAS, A_PROX, A_N_STATUS, A_N_IDENT, A_N_LOCATE, A_N_MUTE, A_N_UNMUTE, A_N_ALIAS, A_N_REBOOT,
       A_D_RADAR, A_D_ALIAS, A_N_ACTIONS };

/* The card's lines, a value's wrapped lines one after another (n, on its first: how many). */
struct CLine { const char *label; char text[UI_WRAP_LEN]; uint16_t c; uint8_t n; bool wide; };
/* The lines and the room to lay them out (3.4 KB) in PSRAM, made on the first card: internal RAM
 * is the Bluetooth controller's. */
struct ClMem { CLine cl[CL_MAX]; char l[CL_MAX][UI_WRAP_LEN]; int8_t pg[CL_MAX], row[CL_MAX]; };
static ClMem *s_cm;
static int s_ncl, s_cpage, s_cpages = 1;

/* A label and its value; wide: no label, the value across the card (MAP DATA's sources). */
static void cline(const char *label, const char *value, uint16_t c = C_WHITE, bool wide = false)
{
    if (!s_cm) s_cm = (ClMem *)heap_caps_calloc(1, sizeof(ClMem), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int room = CL_MAX - s_ncl, n = 1;
    if (!s_cm || room <= 0) return;
    char (*l)[UI_WRAP_LEN] = s_cm->l;
    const int w = wide ? LCD_W - 2 * CL_LX : LCD_W - 8 - CL_VX;
    if (!value || !value[0]) l[0][0] = 0;
    else if (shell_text_w(value, 2) <= w) strlcpy(l[0], value, UI_WRAP_LEN);   /* as it is, its double spaces kept */
    else n = wrapLines(value, 2, w, l, room);
    if (!n) return;                            /* past CL_MAX lines: no card comes near it */
    for (int i = 0; i < n; ++i) {
        CLine &e = s_cm->cl[s_ncl++];
        e.label = i ? "" : label;
        strlcpy(e.text, l[i], sizeof e.text);
        e.c = c;
        e.n = i ? 0 : n;
        e.wide = wide;
    }
}

/* The card's page of lines: a value's lines kept on one page when they fit on one. */
static void clDraw(void)
{
    if (!s_cm) return;                          /* no lines made */
    const CLine *cl = s_cm->cl;
    int8_t *pg = s_cm->pg, *row = s_cm->row;
    int page = 0, r = 0;
    for (int i = 0; i < s_ncl; ++i) {
        if (cl[i].n && r && r + cl[i].n > CL_N) { page++; r = 0; }
        if (r == CL_N) { page++; r = 0; }   /* a value longer than a page */
        pg[i] = page;
        row[i] = r++;
    }
    s_cpages = page + 1;
    if (s_cpage >= s_cpages) s_cpage = s_cpages - 1;
    for (int i = 0; i < s_ncl; ++i) {
        if (pg[i] != s_cpage) continue;
        const CLine &e = cl[i];
        int y = CL_Y0 + row[i] * CL_DY;
        if (e.label[0]) txt(CL_LX, y, e.label, 2, C_DIM);
        txt(e.wide ? CL_LX : CL_VX, y, e.text, 2, e.c);
    }
}

static void btn(const char *label, uint16_t c, uint8_t act) { if (s_nbtn < 8) s_btns[s_nbtn++] = { label, c, act }; }

static void btnRect(int i, int &x, int &y, int &w, int &h)
{
    if (s_actions) {                              /* the actions grid: the menus' eight a page */
        x = UI_EDGE + (i % 4) * (AG_W + 4);
        y = BODY_Y + (i / 4) * (AG_H + 4);
        w = AG_W;
        h = AG_H;
        return;
    }
    const int n = s_nbtn > 0 ? s_nbtn : 1, span = LCD_W - 2 * UI_EDGE;
    w = (span - (n - 1) * 4) / n;
    x = UI_EDGE + i * (w + 4);
    if (i == n - 1) w = UI_EDGE + span - x;       /* the last one to the edge */
    y = BT_Y;
    h = BT_H;
}
/* The button under a tap: half the gap round each counts, and the bar's rows under the bottom row
 * are that row's (the nearest above). -1 none. */
static int btnHit(int x, int y)
{
    for (int i = 0; i < s_nbtn; ++i) {
        int bx, by, bw, bh;
        btnRect(i, bx, by, bw, bh);
        if (by + bh >= BODY_B) bh = LCD_H - by;
        if (x >= bx - 2 && x < bx + bw + 2 && y >= by - 2 && y < by + bh + 2) return i;
    }
    return -1;
}
static void drawBtns(void)
{
    const char *pend = ui_confirm_pending();
    for (int i = 0; i < s_nbtn; ++i) {
        int x, y, w, h;
        btnRect(i, x, y, w, h);
        bool armed = s_btns[i].act == A_N_REBOOT && pend == k_reboot;
        bool live = s_btns[i].act == A_N_LOCATE && !strcmp(s_locating, s_key);
        if (armed) ui_button(K, x, y, w, h, UI_ARMED, "TAP AGAIN", C_YELLOW, s_btns[i].label, C_YELLOW);
        else ui_button(K, x, y, w, h, live ? UI_LIVE : UI_NORMAL, s_btns[i].label, live ? ui_ink(UI_LIVE) : s_btns[i].color, NULL, 0);
    }
}

static void drawDevCard(void)
{
    const DashDev *d = dash_dev(s_key);
    bool muted = dash_muted(s_key), prox = !strcasecmp(dash_prox(), s_key);
    s_nbtn = 0;
    btn("BACK", C_TITLE, A_BACK);
    btn(muted ? "UNMUTE" : "MUTE", C_TITLE, A_MUTE);
    btn("ALIAS", C_TITLE, A_ALIAS);
    btn(prox ? "PROX OFF" : "PROX", C_TITLE, A_PROX);
    char l[96], a[12], b[12];
    const char *al = dash_alias(s_key);
    const char *name = al[0] ? al : (d && d->desc[0] ? d->desc : "-");
    cline("NAME", name, C_TITLE);
    const DashDrone *dr = dash_drone_by(s_key);
    if (dr) {   /* a drone's address: the Detector caught that drone */
        const char *da = dash_alias(dr->mac);
        snprintf(l, sizeof(l), "%s%s%s", dr->id[0] ? dr->id : dr->mac, da[0] ? "  " : "", da);
        cline("DRONE", l, C_TITLE);
    }
    cline("MAC", s_key);
    if (d) {
        if (d->desc[0] && strcmp(d->desc, name)) cline("WHAT", d->desc);   /* not again when NAME says it */
        snprintf(l, sizeof(l), "%s %s  %s%s", dash_type_code(d->type), d->match, d->wifi ? "WIFI" : "BLE", muted ? "  MUTED" : "");
        cline("MATCH", l, C_CYAN);
        ago(a, sizeof(a), d->first);
        ago(b, sizeof(b), d->last);
        snprintf(l, sizeof(l), "FIRST %s  LAST %s  %lu HITS", a, b, (unsigned long)d->hits);
        cline("SEEN", l);
        for (int s = 0; s < d->nseen; ++s) {
            ago(a, sizeof(a), d->seen[s].ms);
            snprintf(l, sizeof(l), "%s  %d DB  %s AGO", dash_node_name(d->seen[s].node), d->seen[s].rssi, a);
            cline(s ? "" : "HEARD BY", l, rssiColor(d->seen[s].rssi));
        }
    }
    if (prox) {
        int r = dash_prox_rssi();
        snprintf(l, sizeof(l), r ? "%d DB  BEEPS FASTER AS IT GETS CLOSER" : "WAITING FOR A HIT", r);
        cline("PROX", l, C_ACCENT);
    }
}

static void drawNodeCard(void)
{
    const DashNode *n = dash_node(s_key);
    s_nbtn = 0;
    btn("BACK", C_TITLE, A_BACK);
    if (n && !n->self) {
        bool loc = !strcmp(s_locating, s_key);
        btn("STATUS", C_TITLE, A_N_STATUS);
        if (s_actions) {
            btn("IDENTIFY", C_TITLE, A_N_IDENT);
            btn(loc ? "STOP LOCATE" : "LOCATE", C_TITLE, A_N_LOCATE);
            btn("MUTE", C_TITLE, A_N_MUTE);
            btn("UNMUTE", C_TITLE, A_N_UNMUTE);
            btn("ALIAS", C_TITLE, A_N_ALIAS);
            btn("REBOOT", C_RED, A_N_REBOOT);
            return;
        }
        btn("ACTIONS", C_TITLE, A_N_ACTIONS);
    }
    s_actions = false;
    if (!n) { cline("NODE", s_key); cline("", "NOT HEARD", C_DIM); return; }
    char l[96], a[12], u[16];
    snprintf(l, sizeof(l), "%s  %s", n->id, n->alias[0] ? n->alias : "");
    cline("NODE", l, C_TITLE);
    snprintf(l, sizeof(l), "%s  %s", dash_node_kind(*n), n->fw[0] ? n->fw : "");
    cline("KIND", l);
    if (n->self) {
        snprintf(l, sizeof(l), "%s CH%u", n->home ? "HOME" : "REMOTE", n->ch);
        cline("ROLE", l);
        cline("", "THIS RECON: SEE MESH SETUP", C_DIM);
        return;
    }
    ago(a, sizeof(a), n->heardMs);
    if (n->hasStatus) {
        snprintf(l, sizeof(l), "%s CH%u  KEY %08lX", n->home ? "HOME" : "REMOTE", n->ch, (unsigned long)n->kfp);
        cline("ROLE", l);
        dur(u, sizeof(u), n->up);
        snprintf(l, sizeof(l), "%s  %lu KB FREE", u, (unsigned long)(n->heap / 1024));
        cline("UP", l);
        snprintf(l, sizeof(l), "%u PEERS  %d DB  HEARD %s AGO", n->peers, n->lrssi, a);
        cline("LINK", l, dash_node_up(*n) ? C_WHITE : C_RED);
        snprintf(l, sizeof(l), "BUZZER %s  LED %s", n->buzzer == 1 ? "ON" : n->buzzer == 0 ? "OFF" : "?",
                 n->led == 1 ? "ON" : n->led == 0 ? "OFF" : "?");
        cline("AUDIO", l);
    } else {
        snprintf(l, sizeof(l), "HEARD %s AGO  NO STATUS YET: TAP STATUS", a);
        cline("LINK", l, dash_node_up(*n) ? C_WHITE : C_RED);
    }
    snprintf(l, sizeof(l), "%lu SINCE BOOT", (unsigned long)n->dets);
    cline("DETECTS", l);
    if (n->hasPos) {
        GpsUse gu = n->self ? gpsUse() : GPS_USE_NONE;
        if (gu == GPS_USE_PHONE)   /* this Recon on the phone's fix: no satellites to count */
            snprintf(l, sizeof(l), "%.6f %.6f  %.0fM  PHONE", n->lat, n->lon, n->acc);
        else
            snprintf(l, sizeof(l), "%.6f %.6f  %.0fM  %u SATS", n->lat, n->lon, n->acc, n->sats);
        cline("GPS", l, C_WHITE);
    }
    uint16_t id = rbmesh_last_cmd();
    if (id) {
        snprintf(l, sizeof(l), "%u ACKS FOR THE LAST COMMAND", rbmesh_ack_count(id));
        cline("ACK", l, C_DIM);
    }
}

static void drawDroneCard(void)
{
    const DashDrone *d = dash_drone_by(s_key);
    s_nbtn = 0;
    btn("BACK", C_TITLE, A_BACK);
    btn("ON MAP", C_TITLE, A_D_RADAR);
    btn("ALIAS", C_TITLE, A_D_ALIAS);
    if (!d) { cline("DRONE", s_key); return; }
    char l[96], a[12];
    const char *al = dash_alias(d->mac);
    snprintf(l, sizeof(l), "%s%s%s", d->id[0] ? d->id : "NO ID", al[0] ? "  " : "", al);
    cline("ID", l, C_TITLE);
    snprintf(l, sizeof(l), "%s  %s", d->mac, uaType(d->uaType));
    cline("RADIO", l);
    if (d->op[0] || d->desc[0]) {
        snprintf(l, sizeof(l), "%s  %s", d->op[0] ? d->op : "-", d->desc);
        cline("OPERATOR", l);
    }
    if (d->has & DASH_H_LOC) {
        snprintf(l, sizeof(l), "%.6f %.6f", d->lat, d->lon);
        cline("AT", l, C_WHITE);
        snprintf(l, sizeof(l), "%dM MSL  %dM AGL  %.1fM/S  %+.1fM/S  %03.0f", (int)d->alt, (int)d->hagl, d->spd, d->vspd, d->hdg);
        cline("FLIGHT", l);
    } else {
        cline("AT", "NO POSITION YET", C_DIM);
    }
    if (d->plat || d->plon) {
        char ds[16] = "";
        if (d->has & DASH_H_LOC) dist(ds, sizeof(ds), dash_dist_m(d->lat, d->lon, d->plat, d->plon));
        snprintf(l, sizeof(l), "%.6f %.6f  %s AWAY", d->plat, d->plon, ds);
        cline("PILOT", l, C_TITLE);
    }
    static const char *src[] = { "WIFI BEACON", "WIFI NAN", "BLE" };
    /* the same drone on its other radios (the same ID), all of them, on the card's pages */
    for (int i = 0; i < d->links.n; ++i) {
        snprintf(l, sizeof(l), "%s  %s", d->links.mac[i], d->links.src[i] < 3 ? src[d->links.src[i]] : "?");
        cline(i ? "" : "ALSO AS", l);
    }
    ago(a, sizeof(a), d->last);
    snprintf(l, sizeof(l), "%s %d DB  %s  %lu REPORTS  %s AGO", dash_node_name(d->node), d->rssi, d->src < 3 ? src[d->src] : "?",
             (unsigned long)d->reports, a);
    cline("HEARD", l, rssiColor(d->rssi));
}

/* MAP DATA, from a tap on the map's credit: whose tiles the map shows. The corner has
 * room for the provider's name only; on a screen this small Esri's terms let "Powered
 * by Esri" and the service's sources sit a tap away, all of them, so here they are (on
 * the card's pages when they run past one). */
static void drawMapDataCard(void)
{
    const int layer = map_layer();
    s_nbtn = 0;
    btn("BACK", C_TITLE, A_BACK);
    if (map_layer_esri(layer)) cline("", "Powered by Esri", C_CYAN, true);
    cline("", map_layer_sources(layer), C_WHITE, true);
}

/* ---------------------------------------------------------------- draw */
/* The canvas round a map frame: drawTiles writes every pixel of the map's window, header() its own
 * rows. The whole canvas cleared each frame, 110 KB of PSRAM, took 5 ms of it. */
static void clearAround(void)
{
    fill(0, UI_HDR_H, LCD_W, MP_Y - UI_HDR_H, C_BLACK);
    fill(0, MP_Y, MP_X, MP_H, C_BLACK);
    fill(MP_X + MP_W, MP_Y, LCD_W - MP_X - MP_W, MP_H, C_BLACK);
    fill(0, MP_Y + MP_H, LCD_W, LCD_H - MP_Y - MP_H, C_BLACK);
}

static void draw(void)
{
    if (!cv || ui_kb_active()) return;
    const bool timed = !s_card && s_view == V_RADAR;   /* `mapperf` */
    if (timed) mpBegin();
    if (timed) clearAround();
    else fill(0, 0, LCD_W, LCD_H, C_BLACK);
    header();
    if (timed) mpMark(MPP_HEAD);
    s_cpages = 1;
    if (s_card) {
        s_ncl = 0;
        switch (s_card) {
            case CARD_DEV: drawDevCard(); break;
            case CARD_NODE: drawNodeCard(); break;
            case CARD_DRONE: drawDroneCard(); break;
            case CARD_MAPDATA: drawMapDataCard(); break;
        }
        clDraw();
        drawBtns();
    } else {
        switch (s_view) {
            case V_OVER: drawOverview(); break;
            case V_LIVE: drawLive(); break;
            case V_TARGETS: drawTargets(); break;
            case V_FLEET: drawFleet(); break;
            case V_DRONES: drawDrones(); break;
            case V_RADAR: drawRadar(); break;
        }
    }
    if (s_cpages > 1) ui_bar_dots(s_cpages, s_cpage);   /* a card's own pages, while it shows */
    else if (s_embApp) ui_bar_dots(s_embN, s_embI);   /* the module's pages, where its own dots go */
    else ui_bar_dots(V_COUNT, s_view);
    /* the map's own drag (pan) area; tiles download only while it shows */
    bool onMap = !s_card && s_view == V_RADAR;
    if (s_embMap) shell_drag_area(MP_X, 0, onMap ? MP_W : 0, MP_Y + MP_H);   /* from the top: a pull down there is the module's */
    else shell_drag_area(MP_X, MP_Y, onMap ? MP_W : 0, MP_H);
    map_tiles_active(onMap);
    if (timed) mpMark(MPP_REST);
    /* the map's next frame: only what changed goes out (shell_lcd_blit_changed), the strip, header
     * and bar that stay as they were don't; a whole screen after anything else was on it */
    if (timed && s_mapShown) ui_push_changed();
    else ui_push_all();
    s_mapShown = timed;
    if (timed) {
        mpMark(MPP_PUSH);
        mpEnd(s_dragOn, s_meMoving);
    }
    s_drawn = millis();
    s_drawnVer = dash_version();
    s_dirty = false;
}

void dash_map_perf(bool reset)
{
    const uint32_t ms = millis() - s_mp.from;
    const float sec = ms / 1000.0f, n = s_mp.frames ? (float)s_mp.frames : 1.0f;
    char parts[320];
    int k = 0;
    parts[0] = 0;
    for (int i = 0; i < MPP_N && k < (int)sizeof parts; ++i)
        k += snprintf(parts + k, sizeof parts - k, "%s%s %.1f (max %.1f)", i ? ", " : "", k_mpp[i], s_mp.us[i] / 1000.0f / n,
                      s_mp.max[i] / 1000.0f);
    auto apart = [](const mp_run_t &r) { return r.gaps ? r.gapUs / 1000.0f / r.gaps : 0.0f; };
    Serial.printf("OK mapperf: over %.1f s: %lu frames (%.1f/s), each %.1f ms (max %.1f): %s ms; a finger on it: %lu "
                  "frames, %.1f ms apart (max %.1f); two: %lu frames, each %.1f ms, %.1f ms apart (max %.1f); gliding: "
                  "%lu frames, %.1f ms apart (max %.1f); our marker: %lu moves, %.1f ms apart (max %.1f), %d px off "
                  "the middle at most; last frame %lu devices, %lu track points; zoom %d\n",
                  sec, (unsigned long)s_mp.frames, sec > 0 ? s_mp.frames / sec : 0.0f, s_mp.frameUs / 1000.0f / n,
                  s_mp.frameMax / 1000.0f, parts, (unsigned long)s_mp.finger.n, apart(s_mp.finger),
                  s_mp.finger.gapMax / 1000.0f, (unsigned long)s_mp.two.n,
                  s_mp.two.n ? s_mp.two.us / 1000.0f / s_mp.two.n : 0.0f, apart(s_mp.two), s_mp.two.gapMax / 1000.0f,
                  (unsigned long)s_mp.glide.n, apart(s_mp.glide), s_mp.glide.gapMax / 1000.0f,
                  (unsigned long)s_mp.mark.n, apart(s_mp.mark), s_mp.mark.gapMax / 1000.0f, s_mp.markOff,
                  (unsigned long)s_mp.wdPts, (unsigned long)s_mp.trkPts, s_mz);
    map_tiles_perf_t t;
    map_tiles_perf(&t, reset);
    Serial.printf("OK mapperf tiles: service %lu calls, %.1f ms each (max %.1f); card %lu, %.1f ms each (max %.1f), "
                  "%.1f KB each, index blocks %lu (%.1f ms each); decode %lu, %.1f ms each (max %.1f), %s (%lu on the "
                  "loop; task's stack left %lu); not on the card %lu\n",
                  (unsigned long)t.calls, t.calls ? t.callUs / 1000.0f / t.calls : 0.0f, t.callMax / 1000.0f,
                  (unsigned long)t.card, t.card ? t.cardUs / 1000.0f / t.card : 0.0f, t.cardMax / 1000.0f,
                  t.card ? t.bytes / 1024.0f / t.card : 0.0f, (unsigned long)t.idx, t.idx ? t.idxUs / 1000.0f / t.idx : 0.0f,
                  (unsigned long)t.dec, t.dec ? t.decUs / 1000.0f / t.dec : 0.0f, t.decMax / 1000.0f,
                  t.task ? "on its task" : "no task", (unsigned long)t.noRoom, (unsigned long)t.stackFree,
                  (unsigned long)t.miss);
    shell_lcd_perf_t lp;                               /* the panel's writes, every screen's (the bar's too) */
    shell_lcd_perf(&lp, reset);
    const float lc = lp.calls ? (float)lp.calls : 1.0f;
    Serial.printf("OK mapperf push: %lu writes, %.1f ms each for %.0f px: bus wait %.2f, copy %.2f, wire wait %.2f, "
                  "commands %.2f ms; %lu strips, %.2f ms each on the wire; bus clock %.1f MHz\n",
                  (unsigned long)lp.calls, lp.us / 1000.0f / lc, lp.px / lc, lp.lockUs / 1000.0f / lc,
                  lp.fillUs / 1000.0f / lc, lp.waitUs / 1000.0f / lc,
                  (lp.us - lp.lockUs - lp.fillUs - lp.waitUs) / 1000.0f / lc, (unsigned long)lp.strips,
                  lp.strips ? lp.dmaUs / 1000.0f / lp.strips : 0.0f, lp.spiHz / 1e6f);
    if (const loop_prof_t *p = loop_prof_last()) {   /* the loop's last whole window (10 s): its passes, the steps */
        int top[5];
        int m = loop_prof_top(p, top, 5), mode = blue_mode_running();
        char steps[260];
        k = 0;
        steps[0] = 0;
        for (int i = 0; i < m && k < (int)sizeof steps; ++i) {
            const loop_prof_step_t &st = p->step[top[i]];
            k += snprintf(steps + k, sizeof steps - k, "%s%s %.0f%% (max %.1f ms)", i ? ", " : "", st.what,
                          p->ms ? st.us / 10.0f / p->ms : 0.0f, st.max / 1000.0f);
        }
        Serial.printf("OK mapperf loop: over %.1f s: %.1f passes a second, %.1f ms each (max %.1f); most of the time: %s; "
                      "mode %s\n",
                      p->ms / 1000.0f, p->ms ? p->passes * 1000.0f / p->ms : 0.0f,
                      p->passes ? p->passUs / 1000.0f / p->passes : 0.0f, p->passMax / 1000.0f, steps,
                      mode >= 0 ? blue_mode_id(mode) : "none");
    }
    if (reset) {
        memset(&s_mp, 0, sizeof s_mp);
        s_mp.from = millis();
    }
}

void dash_map_drive(float mps, float crs)
{
    s_drv = { mps > 0, centreLat(), s_mcx / ldexp(MT_TILE, s_mz) * 360.0 - 180.0, mps, crs, millis() };
    s_dirty = true;
}

int dash_map_testfill(int n)
{
    const uint32_t u = (uint32_t)fmin(4294967295.0, fmax(0.0, ldexp(s_mcx, 24 - s_mz))),
                   v = (uint32_t)fmin(4294967295.0, fmax(0.0, ldexp(s_mcy, 24 - s_mz)));
    int got = map_session_test_fill(n, u, v, 8u << 17);
    s_dirty = true;
    return got;
}

static void wrapView(void);
void dash_map_goto(int z, double wx, double wy)
{
    s_mz = constrain(z, MP_ZMIN, MP_ZMAX);
    s_mcx = ldexp(wx, s_mz - z);
    s_mcy = ldexp(wy, s_mz - z);
    wrapView();
    s_mfree = true;                                       /* as a drag leaves it: put by hand */
    if (map_opt(MO_FOLLOW)) map_set_opt(MO_FOLLOW, 0);
    s_focus[0] = 0;
    s_dirty = true;
}

/* ------------------------------------------------------------- actions */
static void openCard(int kind, const char *key)
{
    s_card = kind;
    s_actions = false;
    s_cpage = 0;
    strlcpy(s_key, key, sizeof(s_key));
    if (kind == CARD_NODE && rbmesh_state() == RBM_UP) {
        const DashNode *n = dash_node(key);
        if (n && !n->self && (!n->statusMs || millis() - n->statusMs > 30000)) rbmesh_node_cmd(key, RBN_STATUS, 0, nullptr);
    }
    s_dirty = true;
}

static void sent(bool ok, const char *what)
{
    char t[24];
    snprintf(t, sizeof(t), ok ? "%s SENT" : "MESH BUSY OR DOWN", what);
    shell_toast(t, ok ? C_ACCENT : C_RED, 2000);
    shell_beep(ok ? 2400 : 600, 30);
}

static void kbDone(const char *text, bool ok)
{
    if (ok) {
        if (s_kbFor == 1) {
            if (!dash_set_alias(s_key, text)) shell_toast("ALIAS LIST FULL", C_RED, 2000);
        } else if (s_kbFor == 2) {
            sent(rbmesh_node_cmd(s_key, RBN_ALIAS, 0, text), "ALIAS");
        }
    }
    s_kbFor = 0;
    s_dirty = true;
    draw();
}

static void act(uint8_t a)
{
    switch (a) {
        case A_BACK:
            if (s_actions) s_actions = false;
            else s_card = CARD_NONE;
            break;
        case A_N_ACTIONS: s_actions = true; break;
        case A_MUTE: dash_mute_toggle(s_key); break;
        case A_ALIAS:
        case A_D_ALIAS:
            s_kbFor = 1;
            ui_kb_open("ALIAS: EMPTY CLEARS", dash_alias(s_key), 23, kbDone);
            return;
        case A_PROX:
            dash_set_prox(!strcasecmp(dash_prox(), s_key) ? "" : s_key);
            break;
        case A_N_STATUS: sent(rbmesh_node_cmd(s_key, RBN_STATUS, 0, nullptr), "STATUS"); break;
        case A_N_IDENT: sent(rbmesh_node_cmd(s_key, RBN_IDENTIFY, 0, nullptr), "IDENTIFY"); break;
        case A_N_LOCATE: {
            bool stop = !strcmp(s_locating, s_key);
            bool ok = rbmesh_node_cmd(s_key, RBN_LOCATE, stop ? 0 : 2, nullptr);
            if (ok) strlcpy(s_locating, stop ? "" : s_key, sizeof(s_locating));
            sent(ok, stop ? "STOP" : "LOCATE");
            break;
        }
        case A_N_MUTE: sent(rbmesh_node_cmd(s_key, RBN_MUTE, 0, nullptr), "MUTE"); break;
        case A_N_UNMUTE: sent(rbmesh_node_cmd(s_key, RBN_UNMUTE, 0, nullptr), "UNMUTE"); break;
        case A_N_ALIAS: {
            const DashNode *n = dash_node(s_key);
            s_kbFor = 2;
            ui_kb_open("NODE ALIAS: EMPTY CLEARS", n ? n->alias : "", 32, kbDone);
            return;
        }
        case A_N_REBOOT:
            if (ui_confirm(k_reboot)) sent(rbmesh_node_cmd(s_key, RBN_REBOOT, 0, nullptr), "REBOOT");
            break;
        case A_D_RADAR:
            strlcpy(s_focus, s_key, sizeof(s_focus));
            s_card = CARD_NONE;
            s_view = V_RADAR;
            break;
    }
    s_dirty = true;
}

/* A paged card: its next (dir 1) or previous page, round to the first with wrap; false when it has
 * none that way (a swipe then does what it does on a card of one page). */
static bool cardPage(int dir, bool wrap)
{
    if (!s_card || s_actions || s_cpages < 2) return false;
    int p = s_cpage + dir;
    if (p < 0 || p >= s_cpages) {
        if (!wrap) return false;
        p = (p + s_cpages) % s_cpages;
    }
    s_cpage = p;
    s_dirty = true;
    return true;
}

static void page(int dir)
{
    int t = s_top[s_view] + dir * lrows().rows;
    if (t >= s_rows) t = dir > 0 ? 0 : t;
    if (t < 0) t = 0;
    s_top[s_view] = t;
    s_dirty = true;
}

static void tapList(int x, int y)
{
    if (x >= STRIP_X - 2) {
        page(y < BODY_Y + STRIP_H + 2 ? -1 : 1);
        return;
    }
    const uz_rows_t m = lrows();
    int row = (y - BODY_Y) / m.row_h;
    if (y < BODY_Y || row >= m.rows || x >= LIST_R) return;
    int k = s_top[s_view] + row;
    switch (s_view) {
        case V_LIVE: { const DashDet *e = dash_det_at(k); if (e) openCard(CARD_DEV, e->mac); break; }
        case V_TARGETS: if (k < s_ndevs) openCard(CARD_DEV, s_devs[k]->mac); break;
        case V_FLEET: if (k < s_nnodes) openCard(CARD_NODE, s_nodes[k]->id); break;
        case V_DRONES: if (k < s_ndrones) openCard(CARD_DRONE, s_drones[k]->mac); break;
    }
}

static void tapRadar(int x, int y)
{
    if (x >= STRIP_X - 2) {
        int i = (y - BODY_Y) / (MB_H + MB_GAP);
        if (y < BODY_Y) return;
        if (i >= MB_N) i = MB_N - 1;              /* the bar's rows: the block above them */
        switch (i) {
            case MB_IN: if (s_mz < MP_ZMAX) { zoomBy(1); s_mfree = true; } break;
            case MB_OUT: if (s_mz > MP_ZMIN) { zoomBy(-1); s_mfree = true; } break;
            case MB_FIT: s_mfree = false; s_focus[0] = 0; map_set_opt(MO_FOLLOW, 0); break;
            case MB_ME: {
                double a, b;
                float c;
                bool on = !map_opt(MO_FOLLOW);
                map_set_opt(MO_FOLLOW, on);
                if (on) { s_focus[0] = 0; s_mfree = true; }
                if (on && !gpsFix(a, b, c)) shell_toast("NO GPS FIX YET", C_TITLE, 1500);
                break;
            }
            case MB_OPT:
                shell_beep(2200, 10);
                if (s_layer && s_layer->last) s_embSwipe = DASH_SW_LAST;   /* the module's, read as a swipe is */
                else settings_open_map();
                return;
        }
        shell_beep(2200, 10);
        s_dirty = true;
        return;
    }
    if (s_cardBtn.w && x >= s_cardBtn.x - 6 && x < s_cardBtn.x + s_cardBtn.w + 6 && y >= s_cardBtn.y - 6 &&
        y < s_cardBtn.y + s_cardBtn.h + 6) {       /* CARD NOT FAT32: FORMAT CARD */
        shell_beep(2200, 10);
        settings_open_card();
        return;
    }
    int best = -1, bd = 14 * 14;
    for (int i = 0; i < s_npts; ++i) {
        int dx = s_pts[i].x - x, dy = s_pts[i].y - y;
        if (dx * dx + dy * dy < bd) { bd = dx * dx + dy * dy; best = i; }
    }
    /* a layer's own: its buttons, or a drone (its mark or its pilot's) that it takes */
    if (s_layer && s_layer->tap && s_layer->tap(x, y, best >= 0 && s_pts[best].kind != 1 ? s_pts[best].key : NULL)) {
        s_dirty = true;
        return;
    }
    /* the credit, bottom right, with a finger's room round it: MAP DATA. (The layer is
     * OPT > LAYER now its name is gone from the corner.) */
    if (x >= MP_X + MP_W - 5 - shell_text_w(map_layer_credit(map_layer()), 2) - 16 && y >= MP_Y + MP_H - 24) {
        openCard(CARD_MAPDATA, map_layer_name(map_layer()));
        return;
    }
    if (best < 0) return;
    openCard(s_pts[best].kind == 1 ? CARD_NODE : CARD_DRONE, s_pts[best].key);
}

/* Fingers on the map. One finger pans (the map follows it, a redraw a pass
 * of the loop). Two pinch: the last frame is scaled about the fingers live,
 * a pass too (no tile work while the fingers move), and on the lift the zoom is
 * the nearest whole level with the point under the fingers kept under them.
 * Whenever a finger lands or lifts the anchors are taken again from where
 * the fingers are (shell_touches' gen), so nothing jumps: the controller's
 * first point can become the other finger then. */
static struct { bool on; uint32_t gen; double d0, s; int m0x, m0y, mx, my; } s_pz;
static uint16_t *s_snap;                 /* the map area at the pinch's start (PSRAM) */
static uint32_t s_dragGen;
static int s_dragSx, s_dragSy;           /* where this finger's pan began (the tap threshold) */
/* The map as another module's page: a drag, once it moves, pans; or (begun at the top) pulls
 * the module's settings down; or (sideways) turns the module's page. */
enum { DM_NONE, DM_PAN, DM_PAGE, DM_TOP };
static uint8_t s_dragMode;
static int s_dragX0, s_dragY0;           /* where it began */

static void wrapView(void)
{
    double n = ldexp(MT_TILE, s_mz);
    s_mcx = fmod(fmod(s_mcx, n) + n, n);
    s_mcy = fmax(0, fmin(n, s_mcy));
}

static void pinchShow(void)
{
    const uint32_t t0 = micros();
    const uint16_t dark = rgb565_swapped(12, 16, 26);
    int32_t inv = (int32_t)lround(65536.0 / s_pz.s);
    for (int y = MP_Y; y < MP_Y + MP_H; ++y) {
        int sy = s_pz.m0y + (int)(((int64_t)(y - s_pz.my) * inv) >> 16);
        uint16_t *d = cv + y * LCD_W;
        if (sy < MP_Y || sy >= MP_Y + MP_H) { for (int x = MP_X; x < MP_X + MP_W; ++x) d[x] = dark; continue; }
        const uint16_t *src = s_snap + (size_t)(sy - MP_Y) * MP_W;
        int32_t fx = (int32_t)(s_pz.m0x - MP_X) * 65536 - (int32_t)(s_pz.mx - MP_X) * inv;
        for (int x = MP_X; x < MP_X + MP_W; ++x, fx += inv) {
            int sx = fx >> 16;
            d[x] = sx >= 0 && sx < MP_W ? src[sx] : dark;
        }
    }
    char z[16];
    snprintf(z, sizeof z, "Z%d", constrain(s_mz + (int)lround(log2(s_pz.s)), MP_ZMIN, MP_ZMAX));
    txtOut(MP_X + MP_W / 2 - shell_text_w(z, 2) / 2, MP_Y + 4, z, C_WHITE);
    ui_area_round(K, MP_X, MP_Y, MP_W, MP_H);
    ui_push(MP_X, MP_Y, MP_W, MP_H);             /* the map alone: it ends where the body does */
    mpRun(s_mp.two, true, t0, micros() - t0);
}

static void pinchCommit(void)
{
    if (!s_pz.on) return;
    s_pz.on = false;
    int dz = (int)lround(log2(s_pz.s));
    dz = constrain(s_mz + dz, MP_ZMIN, MP_ZMAX) - s_mz;
    const double cx = MP_X + MP_W / 2, cy = MP_Y + MP_H / 2;
    double wx = s_mcx + (s_pz.m0x - cx), wy = s_mcy + (s_pz.m0y - cy);   /* under the fingers at the start */
    s_mz += dz;
    s_mcx = ldexp(wx, dz) - (s_pz.mx - cx);
    s_mcy = ldexp(wy, dz) - (s_pz.my - cy);
    wrapView();
    s_mfree = true;
    draw();
}

static void dragTick(void)
{
    int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    uint32_t gen = 0;
    int f = s_card || s_view != V_RADAR ? 0 : shell_touches(&x1, &y1, &x2, &y2, &gen);
    if (!f) {
        if (s_pz.on) pinchCommit();
        if (s_dragOn) {
            s_dragOn = false;
            s_dirty = true;
            int dx = s_dragLx - s_dragX0, dy = s_dragLy - s_dragY0;
            if (s_dragMode == DM_PAGE && abs(dx) >= 50) s_embSwipe = dx < 0 ? DASH_SW_LEFT : DASH_SW_RIGHT;
            else if (s_dragMode == DM_TOP && dy >= 40 && dy > abs(dx)) s_embSwipe = DASH_SW_DOWN;
        }
        s_dragMode = DM_NONE;
        return;
    }
    shell_hurry();                                        /* its frames first: the loop's own waits and the card's log after */
    if (f == 2) {
        int mx = (x1 + x2) / 2, my = (y1 + y2) / 2;
        double d = fmax(24.0, hypot(x2 - x1, y2 - y1));
        if (s_pz.on && gen != s_pz.gen) pinchCommit();     /* the fingers changed under us: start again from here */
        if (!s_pz.on) {
            if (!s_snap) s_snap = (uint16_t *)heap_caps_malloc(MP_W * MP_H * 2, MALLOC_CAP_SPIRAM);
            if (!s_snap) return;
            for (int y = 0; y < MP_H; ++y) memcpy(s_snap + y * MP_W, cv + (MP_Y + y) * LCD_W + MP_X, MP_W * 2);
            s_pz = { true, gen, d, 1.0, mx, my, mx, my };
            s_mp.two.last = 0;
            s_dragOn = false;
            return;
        }
        double sc = d / s_pz.d0;
        sc = fmax(ldexp(1.0, MP_ZMIN - s_mz), fmin(ldexp(1.0, MP_ZMAX - s_mz), sc));
        if (fabs(sc - s_pz.s) < 0.01 && mx == s_pz.mx && my == s_pz.my) return;
        s_pz.s = sc;
        s_pz.mx = mx;
        s_pz.my = my;
        pinchShow();
        return;
    }
    if (s_pz.on) {                                        /* one finger left: the pinch ends, a pan goes on from here */
        pinchCommit();
        s_dragOn = true;
        s_dragGen = gen;
        s_dragLx = x1;
        s_dragLy = y1;
        s_dragSx = x1 + 1000;                             /* past the tap threshold already */
        s_dragSy = y1;
        s_dragMode = DM_PAN;
        return;
    }
    if (!s_dragOn || gen != s_dragGen) {                  /* a new finger, or the other one: anchors here */
        bool fresh = !s_dragOn;
        s_dragOn = true;
        s_dragGen = gen;
        s_dragLx = x1;
        s_dragLy = y1;
        if (fresh) {
            int x0, y0, xx, yy;
            if (shell_drag(&x0, &y0, &xx, &yy)) { s_dragLx = x0; s_dragLy = y0; }
            s_dragSx = s_dragX0 = s_dragLx;
            s_dragSy = s_dragY0 = s_dragLy;
            s_dragMode = DM_NONE;
        } else {
            s_dragSx = x1 + 1000;                         /* already panning */
            s_dragSy = y1;
            s_dragMode = DM_PAN;
        }
        return;
    }
    int dx = x1 - s_dragLx, dy = y1 - s_dragLy;
    if (!dx && !dy) return;
    if (abs(x1 - s_dragSx) < SHELL_DRAG_TAP && abs(y1 - s_dragSy) < SHELL_DRAG_TAP) return;   /* maybe a tap */
    if (s_dragMode == DM_NONE) {                          /* it moves: what it is, from where and which way */
        int mx = x1 - s_dragX0, my = y1 - s_dragY0;
        s_dragMode = !s_embMap ? DM_PAN : s_dragY0 < MP_Y + 6 ? DM_TOP : abs(mx) > 2 * abs(my) ? DM_PAGE : DM_PAN;
    }
    if (s_dragMode != DM_PAN) {                           /* the module's swipe: the map stays where it is */
        s_dragLx = x1;
        s_dragLy = y1;
        return;
    }
    s_dragSx = x1 + 1000;                                 /* past it: every move pans now */
    s_mfree = true;
    if (map_opt(MO_FOLLOW)) map_set_opt(MO_FOLLOW, 0);    /* moved by hand: no longer following */
    s_focus[0] = 0;                                       /* nor on a drone */
    s_mcx -= dx;
    s_mcy -= dy;
    wrapView();
    s_dragLx = x1;
    s_dragLy = y1;
    s_dirty = true;                                       /* drawn in this pass (app_tick), once */
}

static void tapOverview(int x, int y)
{
    if (y >= KPI_Y && y < KPI_Y + KPI_H + 2) {
        static const int jump[4] = { V_FLEET, V_LIVE, V_TARGETS, V_DRONES };
        s_view = jump[constrain((x - LIST_X + 2) / (KPI_W + 4), 0, 3)];
        s_dirty = true;
    } else if (y >= ALERT_Y - 2) {
        const DashDet *al = dash_last_alert();
        if (al) openCard(CARD_DEV, al->mac);
    }
}

static void setView(int v)
{
    s_view = (v + V_COUNT) % V_COUNT;
    s_card = CARD_NONE;
    s_actions = false;
    ui_confirm_cancel();
    s_dirty = true;
    if (s_view == V_FLEET && rbmesh_state() == RBM_UP && millis() - s_askedAt > 30000) {
        s_askedAt = millis();
        rbmesh_fleet_status();
    }
}

/* ----------------------------------------------------------------- app */
/* The home screen's dashboard tiles open the dashboard on one view. */
int dash_glass_view(int view) {
    if (view >= 0 && view < V_COUNT) {
        s_view = view; s_card = CARD_NONE; s_actions = false;
    }
    return s_view;
}

void dash_open(int view)
{
    s_embApp = NULL;                       /* DASH itself, not a page of MESH */
    s_embMap = false;
    s_layer = NULL;
    s_view = view >= 0 && view < V_COUNT ? view : V_OVER;
    s_card = CARD_NONE;
    s_actions = false;
    ui_confirm_cancel();
    shell_launch(APP_IDX_dash);
}

static void app_enter(void)
{
    s_embApp = NULL;
    s_embMap = false;
    s_layer = NULL;
    s_mapShown = false;                    /* another screen was on the panel */
    map_tiles_begin();
    K = ui_screen();
    cv = K->px;
    s_dirty = true;
    draw();
}

static void app_exit(void)
{
    ui_kb_abort();
    map_tiles_active(false);
}

/* A held button zooms a list (ALERTS, DEVICES, FLEET, DRONES) (ui_zoom.h),
 * onto the page that holds its first row. The map takes the same steps in
 * app_tick, and has its own pinch (dragTick). */
static void zoomTick(void)
{
    if (s_card || s_view < V_LIVE || s_view > V_DRONES) return;
    const uz_rows_t m0 = lrows();
    int ay = 0;
    if (ui_zoom_poll(&s_zoom[s_view], &ay) != UZ_STEP) return;
    s_top[s_view] = uz_page_top(s_top[s_view], ay, BODY_Y, m0.row_h, m0.rows, lrows().rows, s_rows);
    s_dirty = true;
}

static void app_tick(void)
{
    if (ui_kb_active()) return;
    uint32_t now = millis();
    /* While the dashboard is open, ask the fleet for STATUS now and then. */
    if (rbmesh_state() == RBM_UP && now - s_askedAt > 120000) {
        s_askedAt = now;
        rbmesh_fleet_status();
    }
    rb_crash_phase("dash: drag");         /* a finger on the map: its frames are drawn from here */
    dragTick();
    rb_crash_phase("loop: app");
    if (s_pz.on) return;                  /* pinching: the scaled frame stays until the lift */
    zoomTick();
    if (!s_card && s_view == V_RADAR) {   /* a held button: the map a zoom in (top) or out (bottom) */
        int dz = ui_zoom_take();
        if (dz && s_mz && s_mz + dz >= MP_ZMIN && s_mz + dz <= MP_ZMAX) {
            zoomBy(dz);
            s_mfree = true;
            s_dirty = true;
            shell_beep(dz > 0 ? 1800 : 1200, 12);
        }
    }
    rb_crash_phase("dash: tiles");        /* the loop's profile and the crash record (loop_prof.h) */
    map_tiles_service();                  /* one tile from the card or the server */
    rb_crash_phase("dash: draw");
    now = millis();                       /* not the pass's start: a frame drawn meanwhile is not older than it */
    bool onMap = !s_card && s_view == V_RADAR;
    bool tiles = onMap && map_tiles_version() != s_mapVer && now - s_drawn > 120;
    const bool gliding = onMap && s_meMoving;                          /* our position, to the new fix and on */
    if (s_glideGap < 255) s_glideGap++;
    if (gliding && s_glideMs < 100) shell_hurry();
    bool glide = gliding && now - s_glideAt >= s_glideMs && s_glideGap > GLIDE_REST;
    if (s_dirty || tiles || glide || now - s_drawn > 1000 || (dash_version() != s_drawnVer && now - s_drawn > 300)) draw();
    rb_crash_phase("loop: app");
}

static bool app_touch(touch_event_t ev, int x, int y)
{
    if (ui_kb_active()) return ui_kb_touch(ev, x, y);
    if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {
        if (cardPage(ev == TOUCH_SWIPE_LEFT ? 1 : -1, false)) return true;   /* a paged card's pages first */
        setView(s_view + (ev == TOUCH_SWIPE_LEFT ? 1 : -1));
        return true;
    }
    if (ev != TOUCH_TAP) return ev == TOUCH_HOLD;
    if (s_card) {
        int i = btnHit(x, y);
        if (i >= 0) {
            shell_beep(2200, 10);
            if (s_btns[i].act != A_N_REBOOT) ui_confirm_cancel();
            act(s_btns[i].act);
        } else if (!s_actions && y >= BODY_Y && y < BT_Y - 2) {
            cardPage(1, true);                    /* a tap on a paged card's lines: its next page */
        }
        return true;
    }
    switch (s_view) {
        case V_OVER: tapOverview(x, y); break;
        case V_RADAR: tapRadar(x, y); break;
        default: tapList(x, y); break;
    }
    return true;
}

static bool app_button(int btn, bool long_press)
{
    (void)long_press;
    if (ui_kb_active()) return true;
    if (btn == 0) setView(s_view + 1);
    else if (!s_card) page(1);
    else cardPage(1, true);
    return true;
}

/* Back one level: a node's actions to its card, a card to the view under it (as its BACK); the views
 * are DASH's top, side by side. */
static bool app_back(void)
{
    if (!s_card) return false;
    act(A_BACK);                          /* drawn by the next tick (s_dirty) */
    return true;
}

const App k_app_dash = { "DASH", app_enter, app_exit, app_tick, app_touch, app_button, false, false, NULL, app_back };

/* ------------------------------------------------------------ embedded */
/* FLEET as a page of another module (MESH): the list and its node cards under that module's
 * name and page dots (launcher.h). Its swipes and its top button are that module's (its
 * pages); the bottom button pages the list, a tap opens a node, as in DASH. */
void dash_embed_open(const char *app, int npages, int idx)
{
    s_embApp = app;
    s_embN = npages;
    s_embI = idx;
    s_mapShown = false;
    s_view = V_FLEET;
    s_card = CARD_NONE;
    s_actions = false;
    ui_confirm_cancel();
    K = ui_screen();
    cv = K->px;
    if (rbmesh_state() == RBM_UP && millis() - s_askedAt > 30000) {
        s_askedAt = millis();
        rbmesh_fleet_status();
    }
    s_dirty = true;
    draw();
}

/* The MAP as a page of another module (WARDRIVE's map): the map with its own buttons and pan,
 * under that module's name and page dots. A sideways swipe and a pull down from the top are the
 * module's (dash_embed_swipe); every other drag pans, two fingers zoom. */
static void embed_map(const char *app, int npages, int idx, const dash_layer_t *layer, const char *drone = NULL)
{
    s_layer = layer;
    if (layer) {                           /* the layer's places framed, unless following: not where DASH was left */
        s_mfree = false;
        strlcpy(s_focus, drone ? drone : "", sizeof(s_focus));   /* or on that drone */
    }
    s_embApp = app;
    s_embMap = true;
    s_mapShown = false;                    /* the module's own page was on the panel */
    s_embSwipe = DASH_SW_NONE;
    s_embN = npages;
    s_embI = idx;
    s_view = V_RADAR;
    s_card = CARD_NONE;
    s_actions = false;
    s_dragOn = false;
    s_dragMode = DM_NONE;
    ui_confirm_cancel();
    map_tiles_begin();
    K = ui_screen();
    cv = K->px;
    s_dirty = true;
    draw();
}

void dash_embed_map(const char *app, int npages, int idx) { embed_map(app, npages, idx, NULL); }

void dash_embed_map_layer(const char *app, const dash_layer_t *layer) { embed_map(app, 0, 0, layer); }

void dash_embed_map_drone(const char *app, const dash_layer_t *layer, const char *mac) { embed_map(app, 0, 0, layer, mac); }

void dash_map_focus(const char *mac)
{
    strlcpy(s_focus, mac ? mac : "", sizeof(s_focus));
    s_mfree = false;                       /* framed again, round it */
    s_dirty = true;
}

const char *dash_map_focused(void) { return s_focus; }

int dash_embed_swipe(void)
{
    int s = s_embSwipe;
    s_embSwipe = DASH_SW_NONE;
    return s;
}

void dash_embed_close(void)
{
    if (s_embMap) {
        map_tiles_active(false);
        shell_drag_area(0, 0, 0, 0);
    }
    s_embApp = NULL;
    s_embMap = false;
    s_layer = NULL;
    s_mapShown = false;
    s_embSwipe = DASH_SW_NONE;
    s_card = CARD_NONE;
    s_actions = false;
    ui_confirm_cancel();
}

bool dash_embed_touch(touch_event_t ev, int x, int y)
{
    if (!ui_kb_active() && (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT))   /* the module's pages, but a paged */
        return cardPage(ev == TOUCH_SWIPE_LEFT ? 1 : -1, false);                 /* card's own while it has one that way */
    return app_touch(ev, x, y);
}

bool dash_embed_button(int btn)
{
    if (btn == 0 && !ui_kb_active()) return false;   /* the module's: its next page */
    return app_button(btn, false);
}

void dash_embed_tick(void) { app_tick(); }

bool dash_embed_back(void) { return app_back(); }

void dash_embed_redraw(void)
{
    K = ui_screen();
    cv = K->px;
    s_dirty = true;
    draw();
}

/* ----------------------------------------------------- a layer's drawing */
/* For a layer's draw (dash_layer_t), while drawRadar runs it: the view's projection and the map's
 * own drawing, clipped to the map (the strip and the header stay as they are). */
void dash_map_xy(double lat, double lon, double *x, double *y)
{
    double wx, wy;
    world(lat, lon, s_mz, wx, wy);
    *x = MP_X + MP_W / 2 + (wx - s_fcx);
    *y = MP_Y + MP_H / 2 + (wy - s_fcy);
}

double dash_map_mpp(double lat) { return 156543.03392 * cos(lat * M_PI / 180) / ldexp(1, s_mz); }

void dash_map_rect(int *x, int *y, int *w, int *h)
{
    *x = MP_X;
    *y = MP_Y;
    *w = MP_W;
    *h = MP_H;
}

/* A line with both ends on the map: stepped as line() steps it, with no clipping to work out
 * (line()'s sums are in double, soft float on this chip: a few hundred cycles a line, and a track
 * is thousands of them); thick, a second pixel beside each. */
static void lineIn(int x0, int y0, int x1, int y1, uint16_t c, bool dashed, bool thick)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy, k = 0;
    const int ox = dx >= -dy ? 0 : 1, oy = 1 - ox;
    for (;;) {
        if (!dashed || (k++ / 3) % 2 == 0) {
            px(x0, y0, c);
            if (thick) px(x0 + ox, y0 + oy, c);
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

void dash_map_line(int x0, int y0, int x1, int y1, uint16_t c, bool dashed, bool thick)
{
    /* both ends past the same edge: nothing of it shows (most of a long track, zoomed in) */
    if ((x0 < s_wx0 - 1 && x1 < s_wx0 - 1) || (x0 > s_wx1 && x1 > s_wx1) || (y0 < s_wy0 - 1 && y1 < s_wy0 - 1) ||
        (y0 > s_wy1 && y1 > s_wy1))
        return;
    auto in = [](int x, int y) { return x >= s_wx0 - 2 && x <= s_wx1 + 1 && y >= s_wy0 - 2 && y <= s_wy1 + 1; };
    if (in(x0, y0) && in(x1, y1)) {
        lineIn(x0, y0, x1, y1, c, dashed, thick);
        return;
    }
    line(x0, y0, x1, y1, c, dashed);
    if (!thick) return;
    if (abs(x1 - x0) >= abs(y1 - y0)) line(x0, y0 + 1, x1, y1 + 1, c, dashed);
    else line(x0 + 1, y0, x1 + 1, y1, c, dashed);
}

void dash_map_fill(int x, int y, int w, int h, uint16_t c)
{
    fill(x, y, w, h, c);                  /* kept within the map's window */
}

void dash_map_disc(int cx, int cy, int r, uint16_t c)
{
    if (cx + r < s_wx0 || cx - r >= s_wx1 || cy + r < s_wy0 || cy - r >= s_wy1) return;
    for (int j = -r; j <= r; ++j) {
        int w = (int)sqrtf((float)(r * r - j * j) + 0.5f);
        dash_map_fill(cx - w, cy + j, 2 * w + 1, 1, c);
    }
}

/* A circle as short chords, the map's line clipping them: any radius, shown or not (a circle
 * round the whole map, or none of it on it, costs nothing). */
void dash_map_ring(int cx, int cy, int r, uint16_t c, bool dashed)
{
    if (r <= 0) return;
    const double x0 = s_wx0, x1 = s_wx1, y0 = s_wy0, y1 = s_wy1;
    const double nx = fmax(x0, fmin((double)cx, x1)), ny = fmax(y0, fmin((double)cy, y1));
    if (hypot(nx - cx, ny - cy) > r + 1) return;                       /* the map is outside it */
    const double fx = fmax(fabs(x0 - cx), fabs(x1 - cx)), fy = fmax(fabs(y0 - cy), fabs(y1 - cy));
    if (hypot(fx, fy) < r - 1) return;                                 /* the map is inside it */
    int n = r / 3;
    n = n < 16 ? 16 : n > 180 ? 180 : n;
    int px = cx + r, py = cy;
    for (int k = 1; k <= n; ++k) {
        float a = 2.0f * (float)M_PI * k / n;
        int x = cx + (int)lroundf(r * cosf(a)), y = cy + (int)lroundf(r * sinf(a));
        if (!dashed || (k & 1)) dash_map_line(px, py, x, y, c, false, false);
        px = x;
        py = y;
    }
}

void dash_map_text(int x, int y, const char *s, uint16_t c)
{
    if (y < MP_Y + 2 || y > MP_Y + MP_H - 13 || x >= MP_X + MP_W) return;   /* whole, on the map: never cut at its top or bottom */
    txtOut(x, y, s, c);
}
