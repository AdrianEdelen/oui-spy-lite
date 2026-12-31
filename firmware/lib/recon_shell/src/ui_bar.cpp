/**
 * ui_bar.cpp - the bottom bar on every screen (ui_bar.h): the main menu's bottom row, moved here
 * whole from launcher.cpp, so the main menu and every module draw it through this one path.
 *
 * Its pixels are an overlay's (ui_kit.h, UI_OV_BAR): each part is drawn into the overlay's buffer
 * and only that part is sent again (shell_lcd_repaint), and a screen's own writes get the bar on
 * top of them in the shell's draw path. Each part is drawn again only when what it shows changed
 * (checked twice a second; the battery every pass, so a cable in or out shows at once), the ticker
 * a frame every TICK_MS while it rolls: a few 12-row strips, well inside a loop pass.
 */
#include "ui_bar.h"

#include <stdio.h>
#include <string.h>

#include "c5_coscan.h"
#include "ms_time.h"
#include "rb_ble.h"
#include "rb_dash.h"
#include "rb_gps.h"
#include "sd_log.h"
#include "ui_kit.h"

/* ------------------------------------------------------------ geometry */
#define RH      12                                     /* the row of runes and text */
#define ROW     (UI_BAR_ROW - UI_BAR_Y)                /* that row in the bar's own pixels */
#define LEFT_X  (UI_SAFE_X + 8)                        /* what the Recon has */
#define LEFT_W  64
#define BAT_W   72                                     /* its power */
#define BAT_X   (LCD_W - UI_SAFE_X - 8 - BAT_W + 2)
#define MID_X   (LEFT_X + LEFT_W + 6)                  /* between them: the page dots, or the ticker */
#define MID_R   (BAT_X - 6)
#define MID_W   (MID_R - MID_X)
#define DOT_Y   3                                      /* the dots, 6 px, in the row (the main menu's: 154) */

#define C_GREYED  rgb565_swapped(70, 80, 94)           /* a rune with nothing behind it: there, but clearly off */
/* The bar's lit things, in the battery's lime on every theme (the user, 2026-12-10: the crosshair,
 * Bluetooth, all of the bar in the battery's colour), but for the page dots: those are the theme's
 * brighter colour (2026-12-12) */
#define C_BAR     C_GREEN

static uint16_t *s_px;                                 /* the overlay's pixels, LCD_W x UI_BAR_H */
static uint16_t *s_part;                               /* a part drawn on its own (RH rows), then put in */
static bool s_on = true;
static bool s_quiet;                                   /* into the bar but not to the panel: a whole screen follows */

/* A part's canvas, w x RH, cleared. */
static ui_canvas_t part(int w)
{
    ui_canvas_t c = { s_part, w, RH };
    uc_fill(&c, 0, 0, w, RH, C_BLACK);
    return c;
}

/* The part just drawn into its place in the bar, and that place to the panel. */
static void part_put(int x, int w)
{
    for (int r = 0; r < RH; ++r) memcpy(s_px + (ROW + r) * LCD_W + x, s_part + r * w, (size_t)w * 2);
    if (s_on && !s_quiet) shell_lcd_repaint(x, UI_BAR_Y + ROW, w, RH);
}

/* --------------------------------------------------------------- runes */
/* The Bluetooth rune, 9 x 12, its top left at (x, y). Every stroke is drawn twice, a pixel
 * apart, so it has the same 2 px weight as the size-2 text beside it. */
static void bt_rune(ui_canvas_t *c, int x, int y, uint16_t col)
{
    for (int o = 0; o < 2; ++o) {
        int a = x + o;
        uc_line(c, a + 3, y, a + 3, y + 11, 1, col);       /* the stem */
        uc_line(c, a + 3, y, a + 7, y + 3, 1, col);         /* the upper arrow */
        uc_line(c, a + 7, y + 3, a, y + 8, 1, col);
        uc_line(c, a + 3, y + 11, a + 7, y + 8, 1, col);    /* the lower arrow */
        uc_line(c, a + 7, y + 8, a, y + 3, 1, col);
    }
}

/* The SD card rune, 9 x 12 like the Bluetooth one, its top left at (x, y): a solid card with
 * its corner cut and its contacts along the top, so it reads at this size. */
static void sd_rune(ui_canvas_t *c, int x, int y, uint16_t col)
{
    for (int r = 0; r < 12; ++r) {                 /* the body, its top-left corner cut */
        int cut = r < 3 ? 3 - r : 0;
        uc_fill(c, x + cut, y + r, 9 - cut, 1, col);
    }
    for (int k = 0; k < 3; ++k) uc_fill(c, x + 3 + 2 * k, y + 1, 1, 3, C_BLACK);   /* the contacts */
}

/* A bolt, 8 x 12, its top left at (x, y): charging. */
static void bolt_rune(ui_canvas_t *c, int x, int y, uint16_t col)
{
    static const char *const k[12] = {
        ".....##.", "....##..", "...##...", "..##....", ".#######", "#######.",
        "....##..", "...##...", "..##....", ".##.....", "##......", "#.......",
    };
    for (int r = 0; r < 12; ++r)
        for (int i = 0; i < 8; ++i)
            if (k[r][i] == '#') uc_fill(c, x + i, y + r, 1, 1, col);
}

/* A plug, 8 x 12, its top left at (x, y): on USB power. Two prongs, the body, the cable. */
static void plug_rune(ui_canvas_t *c, int x, int y, uint16_t col)
{
    uc_fill(c, x + 1, y, 2, 3, col);                 /* the prongs */
    uc_fill(c, x + 5, y, 2, 3, col);
    uc_fill(c, x, y + 3, 8, 3, col);                 /* the body, narrowing */
    uc_fill(c, x + 1, y + 6, 6, 1, col);
    uc_fill(c, x + 2, y + 7, 4, 1, col);
    uc_fill(c, x + 3, y + 8, 2, 4, col);             /* the cable */
}

/* GPS, 12 x 12, its top left at (x, y): the GPS-fix crosshair (the phone app's GPS icon), a
 * ring with four ticks out and the fix in the middle, strokes 2 px like the other runes. */
static void gpsfix_rune(ui_canvas_t *c, int x, int y, uint16_t col)
{
    for (int py = 0; py < 12; ++py)
        for (int px = 0; px < 12; ++px) {
            float dx = px - 5.5f, dy = py - 5.5f, d2 = dx * dx + dy * dy;
            bool ring = d2 >= 10.0f && d2 <= 20.5f;                         /* radius 3.2 to 4.5 */
            bool tick = (px == 5 || px == 6) && (py <= 1 || py >= 10);     /* up and down */
            tick = tick || ((py == 5 || py == 6) && (px <= 1 || px >= 10)); /* left and right */
            bool fix = d2 <= 2.6f;                                         /* the dot */
            if (ring || tick || fix) uc_fill(c, x + px, y + py, 1, 1, col);
        }
}

/* The phone, 8 x 12, its top left at (x, y): a solid body, a dark screen, and on the screen a
 * dot (its position). Where the Recon is comes from the phone's GPS. */
static void phone_rune(ui_canvas_t *c, int x, int y, uint16_t col)
{
    uc_fill(c, x + 1, y, 6, 12, col);                /* the body, its corners rounded off */
    uc_fill(c, x, y + 1, 8, 10, col);
    uc_fill(c, x + 2, y + 2, 4, 7, C_BLACK);         /* the screen */
    uc_fill(c, x + 3, y + 4, 2, 3, col);             /* its position on it */
    uc_fill(c, x + 3, y + 10, 2, 1, C_BLACK);        /* the button */
}

/* ------------------------------------------------------------- the left */
/* What the Recon has, lit in the battery's lime (C_BAR). The GPS crosshair with a fix, the phone beside
 * it when the fix is the phone's (the OUI-SPY app sends it), greyed out with none; the SD card
 * while it takes the log, amber when full, greyed out with none; Bluetooth while a phone is
 * linked, amber while one pairs, greyed out with none. */
static void left_draw(bool force)
{
    static char shown[16] = "x";
    GpsUse u = gpsUse();
    int sd = sdlog_card();
    const char *bs = rb_ble_state();
    int bt = !strcmp(bs, "connected") ? 2 : !strcmp(bs, "pairing") ? 1 : 0;
    char key[16];
    snprintf(key, sizeof key, "%d|%d|%d", (int)u, sd, bt);
    if (!force && !strcmp(key, shown)) return;
    strlcpy(shown, key, sizeof shown);
    ui_canvas_t c = part(LEFT_W);
    int x = 0;
    gpsfix_rune(&c, x, 0, u == GPS_USE_NONE ? C_GREYED : C_BAR);
    x += 16;
    if (u == GPS_USE_PHONE) {
        phone_rune(&c, x, 0, C_BAR);
        x += 14;
    }
    sd_rune(&c, x, 0, sd == 2 ? C_BAR : sd == 1 ? C_YELLOW : C_GREYED);
    x += 14;
    bt_rune(&c, x, 0, bt == 2 ? C_BAR : bt == 1 ? C_YELLOW : C_GREYED);
    part_put(LEFT_X, LEFT_W);
}

/* ------------------------------------------------------------ the right */
/* The battery, always there (batt_core.h, c5_coscan.cpp):
 *   on its battery   the charge, "87%", and a battery with it drawn in: green above 30 %,
 *                    amber to 15, red below
 *   charging         a bolt before them, in the same colour (USB in: a host or a wall charger)
 *   full             a plug before "100%" (on USB, the cell topped up)
 *   on USB, no cell  a plug and "USB"; when a cell is there but cannot be read (the battery
 *                    switch, SW1, off: both chips read after it), a plug and "OFF" by an empty,
 *                    dim battery
 *   not known yet    nothing (a plug and "USB" while the display's own USB has a host): the S3
 *                    reads the cell itself within 2 s of starting
 * It follows a plug going in or out within seconds (a host at once). */
static void battery_draw(bool force)
{
    static char shown[24] = "x";
    const batt_t *b = coscan_batt();
    int st = b->state;
    bool cell = st == BATT_DISCHARGING || st == BATT_CHARGING || st == BATT_FULL;
    bool host = HWCDC::isPlugged();
    int pct = b->pct < 0 ? 0 : b->pct > 100 ? 100 : b->pct;
    /* a cell there that cannot be read: one seen on this unit (or set as fitted), no reading now */
    bool unread = st == BATT_NO_CELL && (b->learned || b->mode == BATT_FITTED);
    int rune = 0;                                  /* 1 a bolt (charging), 2 a plug (on USB) */
    bool outline = cell || unread;                 /* the battery drawn: a cell's charge, or the cell switched off */
    char t[8] = "";
    if (cell) {
        snprintf(t, sizeof t, "%d%%", pct);
        rune = st == BATT_CHARGING ? 1 : st == BATT_FULL ? 2 : 0;
    } else if (unread) {
        snprintf(t, sizeof t, "OFF");               /* on USB, the battery switched off */
        rune = 2;
    } else if (st == BATT_NO_CELL || host) {
        snprintf(t, sizeof t, "USB");
        rune = 2;
    }
    char key[24];
    snprintf(key, sizeof key, "%s|%d|%d|%d", t, rune, cell ? pct : -1, outline);
    if (!force && !strcmp(key, shown)) return;
    strlcpy(shown, key, sizeof(shown));
    ui_canvas_t c = part(BAT_W);
    uint16_t col = !cell ? C_DIM : pct > 30 ? C_GREEN : pct > 15 ? C_YELLOW : C_RED;
    /* the battery: an outline 20 x 10 with its tip, the charge filled in from the left */
    const int bx = BAT_W - 24, by = 1, bw = 20, bh = 10;
    if (outline) {
        uc_frame(&c, bx, by, bw, bh, 1, col);
        uc_fill(&c, bx + bw, by + 3, 2, bh - 6, col);
    }
    int fill = cell ? (bw - 4) * pct / 100 : 0;
    if (cell && pct > 0 && fill < 1) fill = 1;
    if (fill) uc_fill(&c, bx + 2, by + 2, fill, bh - 4, col);
    /* the text right-aligned to the battery, the bolt or plug before it: "100%" and a rune fit */
    if (t[0]) {
        uc_text_r(&c, bx - 5, 1, t, 2, cell ? col : C_BAR);
        int rx = bx - 5 - shell_text_w(t, 2) - 3 - 8;
        if (rune == 1) bolt_rune(&c, rx, 0, col);
        else if (rune == 2) plug_rune(&c, rx, 0, cell ? col : C_BAR);
    }
    part_put(BAT_X, BAT_W);
}

/* ------------------------------------------------------------ the dots */
/* The screen's pages: 6 px dots on a 16 px pitch, the current one long, in the brighter of the theme's
 * two colours (ui_bar_redraw draws them again as the theme changes), centred
 * on the screen as the main menu always had them; closer together when there are many. */
static int s_dotsN, s_dotsCur;
static bool s_dotsSet;                                 /* set since the last whole screen (ui_bar_frame) */
static int s_tkKind;                                   /* the ticker has the middle (s_tk.kind) */

static void dots_draw(void)
{
    if (s_tkKind) return;                              /* the ticker has the middle until it ends */
    ui_canvas_t c = part(MID_W);
    int n = s_dotsN;
    if (n >= 2) {
        int pitch = 16, dw = 6;
        if ((n - 1) * pitch + 12 > MID_W) {            /* many pages: closer, and smaller past that */
            pitch = (MID_W - 12) / (n - 1);
            if (pitch < 4) pitch = 4;
            if (dw > pitch - 2) dw = pitch - 2;
        }
        int span = (n - 1) * pitch + dw;
        int x0 = LCD_W / 2 - span / 2 - MID_X;
        if (x0 < 3) x0 = 3;                            /* the long one reaches 3 px left of its dot */
        for (int i = 0; i < n; ++i) {
            bool on = i == s_dotsCur;
            int x = x0 + i * pitch;
            if (on) uc_fill(&c, x - 3, DOT_Y, dw + 6, 6, C_BRIGHT);
            else uc_fill(&c, x, DOT_Y, dw, 6, C_DARK);
        }
    }
    part_put(MID_X, MID_W);
}

void ui_bar_dots(int n, int cur)
{
    if (shell_glass_drawing()) return;
    s_dotsSet = true;
    if (n < 2) n = cur = 0;
    if (n == s_dotsN && cur == s_dotsCur) return;
    s_dotsN = n;
    s_dotsCur = cur;
    if (s_px) dots_draw();
}

/* ------------------------------------------------------------ the ticker */
/* The middle, between what the Recon has and its power: what was just found, as a ticker. A
 * new detection (the warning triangle, red) or a drone just spotted (a drone is a detection
 * too: the quad, the app's hot pink) rolls in from the right; a name that fits settles in the
 * middle, a longer one keeps rolling, so nothing is cut. It stays ALERT_MS (longer when a long
 * name needs a full pass); while a drone is in the air (heard within DASH_LIVE_MS) it stays on
 * the drone. Then the middle is blank and the page dots are back. */
#define ALERT_MS     10000UL
#define TK_AHEAD_MAX 600000UL                          /* s_tk.until is never set further ahead (ms_time.h) */
#define TICK_MS      40                                /* a frame while it rolls */
#define TICK_PXS     48.0f                             /* how fast it rolls (px a second) */

static uint32_t s_previewMs;
static int s_previewKind;                              /* 1 a drone, 2 a detection */
static char s_previewText[40];

void ui_bar_alert_preview(int kind, const char *text)
{
    s_previewKind = kind == 1 ? 1 : 2;
    strlcpy(s_previewText, text ? text : "", sizeof s_previewText);
    s_previewMs = ms_stamp(millis());
}

static void bits_rune(ui_canvas_t *c, int x, int y, uint16_t col, const char *const rows[12])
{
    for (int r = 0; r < 12; ++r)
        for (int k = 0; k < 12; ++k)
            if (rows[r][k] == '#') uc_fill(c, x + k, y + r, 1, 1, col);
}

/* A quad from above: four rotors, the arms, the body. */
static void drone_rune(ui_canvas_t *c, int x, int y, uint16_t col)
{
    static const char *const k[12] = {
        ".##......##.", "#..#....#..#", "#..#....#..#", ".##.#..#.##.",
        "....####....", ".....##.....", ".....##.....", "....####....",
        ".##.#..#.##.", "#..#....#..#", "#..#....#..#", ".##......##.",
    };
    bits_rune(c, x, y, col, k);
}

/* The warning triangle with its mark: a detection. */
static void alert_rune(ui_canvas_t *c, int x, int y, uint16_t col)
{
    static const char *const k[12] = {
        ".....##.....", "....#..#....", "....#..#....", "...#.##.#...",
        "...#.##.#...", "..#..##..#..", "..#..##..#..", ".#...##...#.",
        ".#........#.", "#....##....#", "#....##....#", "############",
    };
    bits_rune(c, x, y, col, k);
}

static struct {
    int kind;                  /* 0 nothing, 1 a drone, 2 a detection */
    char text[40];
    char key[48];
    int textW;
    float off;                 /* where the text is, in the text area */
    bool settled;              /* a short name that has rolled in */
    uint32_t frameMs, until;   /* until: 0 while it follows a live drone */
} s_tk;

/* The text area: the middle less the rune. */
#define TK_AREA_X (MID_X + 16)
#define TK_AREA_W (MID_W - 16)

static void tk_icon(void)
{
    ui_canvas_t c = part(16);
    uint16_t col = s_tk.kind == 1 ? C_MAGENTA : C_RED;
    if (s_tk.kind == 1) drone_rune(&c, 0, 0, col);
    else alert_rune(&c, 0, 0, col);
    part_put(MID_X, 16);
}

static void tk_text(void)
{
    ui_canvas_t c = part(TK_AREA_W);
    uint16_t col = s_tk.kind == 1 ? C_MAGENTA : C_RED;
    uc_text(&c, (int)s_tk.off, 1, s_tk.text, 2, col);
    if (s_tk.textW > TK_AREA_W)                        /* rolling: the next pass follows a gap behind */
        uc_text(&c, (int)s_tk.off + s_tk.textW + 40, 1, s_tk.text, 2, col);
    part_put(TK_AREA_X, TK_AREA_W);
}

/* What the ticker should show now: the newest new thing, else a live drone, else nothing. */
static int alert_pick(char *text, size_t n, uint32_t now, bool *fresh)
{
    *fresh = false;
    if (s_previewMs && now - s_previewMs < ALERT_MS) {
        strlcpy(text, s_previewText, n);
        *fresh = true;
        return s_previewKind;
    }
    s_previewMs = 0;
    DashDrone *drs[DASH_DRONES];
    int nd = dash_drones(drs);
    const DashDrone *nw = nullptr, *live = nullptr;
    int nlive = 0;
    for (int i = 0; i < nd; ++i) {
        if (now - drs[i]->last < DASH_LIVE_MS) {
            if (!live) live = drs[i];                  /* newest heard first */
            nlive++;
        }
        if (now - drs[i]->first < ALERT_MS && (!nw || (int32_t)(drs[i]->first - nw->first) > 0)) nw = drs[i];
    }
    const DashDet *d = dash_last_alert();
    if (d && now - d->ms < ALERT_MS && (!nw || (int32_t)(d->ms - nw->first) > 0)) {
        strlcpy(text, d->desc[0] ? d->desc : d->mac, n);
        *fresh = true;
        return 2;
    }
    const DashDrone *s = nw ? nw : live;
    if (!s) return 0;
    const char *al = dash_alias(s->mac);
    const char *name = al && al[0] ? al : s->desc[0] ? s->desc : s->id[0] ? s->id : "DRONE";
    if (nlive > 1) snprintf(text, n, "%s +%d", name, nlive - 1);
    else strlcpy(text, name, n);
    *fresh = nw != nullptr;
    return 1;
}

/* Twice a second: a new thing rolls in, or the ticker ends and the dots are back. */
static void alert_check(bool force)
{
    uint32_t now = millis();
    char text[40] = "";
    bool fresh = false;
    int kind = alert_pick(text, sizeof text, now, &fresh);
    for (char *p = text; *p; ++p)
        if (*p >= 'a' && *p <= 'z') *p -= 32;          /* the font is capitals */
    char key[48];
    snprintf(key, sizeof key, "%d|%s", kind, text);
    bool same = !strcmp(key, s_tk.key);
    if (kind && s_tk.kind && !same && !fresh && ms_ahead(s_tk.until, now, TK_AHEAD_MAX))
        return;                                        /* a long name finishing its pass */
    if (!kind) {
        if (s_tk.kind && !ms_ahead(s_tk.until, now, TK_AHEAD_MAX)) {
            s_tk.kind = s_tkKind = 0;
            s_tk.key[0] = 0;
            dots_draw();                               /* the middle back to the page dots */
        }
        return;
    }
    if (same && !force) return;
    if (!same) {                                       /* a new one: it rolls in from the right */
        s_tk.kind = s_tkKind = kind;
        strlcpy(s_tk.text, text, sizeof s_tk.text);
        strlcpy(s_tk.key, key, sizeof s_tk.key);
        s_tk.textW = shell_text_w(text, 2);
        s_tk.off = (float)TK_AREA_W;
        s_tk.settled = false;
        s_tk.frameMs = now;
        uint32_t pass = (uint32_t)((TK_AREA_W + s_tk.textW) * 1000.0f / TICK_PXS);
        s_tk.until = fresh ? now + (pass + 2000 > ALERT_MS ? pass + 2000 : ALERT_MS) : 0;
    }
    tk_icon();
    tk_text();
}

/* Every pass of the loop: the ticker's frames while it rolls. */
static void alert_frame(uint32_t now)
{
    if (!s_tk.kind || s_tk.settled || now - s_tk.frameMs < TICK_MS) return;
    float dt = (now - s_tk.frameMs) / 1000.0f;
    s_tk.frameMs = now;
    s_tk.off -= TICK_PXS * dt;
    if (s_tk.textW <= TK_AREA_W) {                     /* fits: it settles in the middle */
        float home = (TK_AREA_W - s_tk.textW) / 2.0f;
        if (s_tk.off <= home) {
            s_tk.off = home;
            s_tk.settled = true;
        }
    } else if (s_tk.off + s_tk.textW + 40 <= 0) {
        s_tk.off += s_tk.textW + 40;                   /* the next pass is already on screen */
    }
    tk_text();
}

/* ------------------------------------------------------------ the bar */
void ui_bar_init(void)
{
    if (s_px) return;
    s_part = shell_px_alloc(LCD_W * RH);
    if (!s_part) return;
    s_px = ui_overlay_begin(UI_OV_BAR, 0, UI_BAR_Y, LCD_W, UI_BAR_H);
    if (!s_px) return;
    for (int i = 0; i < LCD_W * UI_BAR_H; ++i) s_px[i] = C_BLACK;
    s_on = true;
    ui_bar_redraw();
    ui_overlay_show(UI_OV_BAR);
}

void ui_bar_redraw(void)
{
    if (!s_px) return;
    left_draw(true);
    battery_draw(true);
    if (s_tk.kind) alert_check(true);
    else dots_draw();
}

void ui_bar_show(bool on)
{
    if (shell_glass_drawing()) return;
    if (!s_px || on == s_on) return;
    s_on = on;
    if (on) ui_overlay_show(UI_OV_BAR);
    else ui_overlay_hide(UI_OV_BAR);
}

bool ui_bar_shown(void) { return s_px && s_on; }

#if defined(RB_DOOM) && RB_DOOM
int ui_bar_alert(char *text, size_t n)
{
    strlcpy(text, s_tk.kind ? s_tk.text : "", n);
    return s_tk.kind;
}
#endif

void ui_bar_frame(void)
{
    if (shell_glass_drawing()) return;
    if (!s_dotsSet) {                                  /* a screen with no pages: none */
        s_quiet = true;
        ui_bar_dots(0, 0);
        s_quiet = false;
    }
    s_dotsSet = false;
}

void ui_bar_tick(uint32_t now)
{
    static uint32_t s_checkMs;
    if (!s_px) return;
    alert_frame(now);
    battery_draw(false);                               /* every pass (drawn only as it changes): a cable in or out at once */
    if (now - s_checkMs < 500) return;
    s_checkMs = now;
    left_draw(false);
    alert_check(false);
}

void ui_bar_exchange(bool *on, int *dots, int *current)
{
    bool was = s_on;
    int n = s_dotsN, cur = s_dotsCur;
    ui_bar_show(*on);
    ui_bar_dots(*dots, *current);
    *on = was;
    *dots = n;
    *current = cur;
}

const char *ui_bar_alert_text(int *kind)
{
    *kind = s_tk.kind;
    return s_tk.kind ? s_tk.text : "";
}
