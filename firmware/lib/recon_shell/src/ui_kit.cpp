/**
 * ui_kit.cpp - see ui_kit.h. No hardware here: everything reaches the panel
 * through shell_lcd_blit / shell_lcd_repaint.
 */
#include "ui_kit.h"
#include "ui_bar.h"

#include <stdio.h>
#include <string.h>

/* -------------------------------------------------------------- canvas */
void uc_fill(ui_canvas_t *c, int x, int y, int w, int h, uint16_t col)
{
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    for (int yy = y; yy < y1; ++yy) {
        uint16_t *p = c->px + yy * c->w;
        for (int xx = x; xx < x1; ++xx) p[xx] = col;
    }
}

void uc_frame(ui_canvas_t *c, int x, int y, int w, int h, int t, uint16_t col)
{
    uc_fill(c, x, y, w, t, col);
    uc_fill(c, x, y + h - t, w, t, col);
    uc_fill(c, x, y, t, h, col);
    uc_fill(c, x + w - t, y, t, h, col);
}

/* uc_round's corners; keep: what is inside the frame stays as it is (a picture's area); t 0: no frame */
static void round_corners(ui_canvas_t *c, int x, int y, int w, int h, const int r[4], int t, bool keep, uint16_t fill,
                          uint16_t frame, uint16_t bg)
{
    for (int k = 0; k < 4; ++k) {
        int rr = r[k];
        if (rr <= 0) continue;
        if (rr > w / 2) rr = w / 2;
        if (rr > h / 2) rr = h / 2;
        bool right = k & 1, bottom = k & 2;
        /* the arc's centre, and the corner square it rounds */
        int cx = right ? x + w - rr : x + rr - 1, cy = bottom ? y + h - rr : y + rr - 1;
        int sx = right ? x + w - rr : x, sy = bottom ? y + h - rr : y;
        int r2o = rr * rr, ri = rr - t, r2i = t <= 0 ? r2o + 1 : ri > 0 ? ri * ri : -1;
        for (int yy = sy; yy < sy + rr; ++yy) {
            if (yy < 0 || yy >= c->h) continue;
            uint16_t *p = c->px + yy * c->w;
            for (int xx = sx; xx < sx + rr; ++xx) {
                if (xx < 0 || xx >= c->w) continue;
                int dx = xx - cx, dy = yy - cy;
                /* only the quarter away from the block's middle is rounded */
                if ((right ? dx < 0 : dx > 0) || (bottom ? dy < 0 : dy > 0)) continue;
                int d = dx * dx + dy * dy;
                /* on the inner circle is still the frame: the pixel where the
                 * arc meets a straight side sits exactly on it (dx or dy 0),
                 * and taking it for the fill broke every frame there */
                if (d > r2o) p[xx] = bg;
                else if (d >= r2i) p[xx] = frame;
                else if (!keep) p[xx] = fill;
            }
        }
    }
}

void uc_round(ui_canvas_t *c, int x, int y, int w, int h, const int r[4], int t, uint16_t fill, uint16_t frame,
              uint16_t bg)
{
    round_corners(c, x, y, w, h, r, t, false, fill, frame, bg);
}

void ui_area_round(ui_canvas_t *c, int x, int y, int w, int h) { ui_area_frame(c, x, y, w, h, 0, C_BLACK); }

void ui_area_frame(ui_canvas_t *c, int x, int y, int w, int h, int t, uint16_t frame)
{
    if (t > 0) uc_frame(c, x, y, w, h, t, frame);
    int r[4] = { UI_RADIUS, UI_RADIUS, UI_RADIUS, UI_RADIUS };
    if (c->w == LCD_W && c->h == LCD_H) ui_corner_radii(x, y, w, h, r);
    round_corners(c, x, y, w, h, r, t, true, 0, frame, C_BLACK);
}

void ui_corner_radii(int sx, int sy, int w, int h, int r[4])
{
    const int px[4] = { sx, sx + w, sx, sx + w }, py[4] = { sy, sy, sy + h, sy + h };
    for (int k = 0; k < 4; ++k) {
        /* how far this corner sits in from the panel's matching corner */
        int dx = k & 1 ? LCD_W - px[k] : px[k], dy = k & 2 ? LCD_H - py[k] : py[k];
        int d = dx > dy ? dx : dy;
        r[k] = d < UI_PANEL_R - UI_RADIUS ? UI_PANEL_R - d : UI_RADIUS;
    }
}

void uc_line(ui_canvas_t *c, int x0, int y0, int x1, int y1, int t, uint16_t col)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        uc_fill(c, x0 - t / 2, y0 - t / 2, t, t, col);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void uc_ring(ui_canvas_t *c, int cx, int cy, int r_out, int r_in, uint16_t col)
{
    for (int y = -r_out; y <= r_out; ++y)
        for (int x = -r_out; x <= r_out; ++x) {
            int d = x * x + y * y;
            if (d <= r_out * r_out + r_out && (r_in < 0 || d > r_in * r_in + r_in)) uc_fill(c, cx + x, cy + y, 1, 1, col);
        }
}

void uc_text(ui_canvas_t *c, int x, int y, const char *t, int s, uint16_t col)
{
    shell_text_to(c->px, c->w, c->w, c->h, x, y, t, s, col);
}

void uc_text_c(ui_canvas_t *c, int x, int w, int y, const char *t, int s, uint16_t col)
{
    uc_text(c, x + (w - shell_text_w(t, s)) / 2, y, t, s, col);
}

void uc_text_r(ui_canvas_t *c, int xr, int y, const char *t, int s, uint16_t col)
{
    uc_text(c, xr - shell_text_w(t, s), y, t, s, col);
}

void uc_text_w(ui_canvas_t *c, int x, int y, const char *t, int s, uint16_t col, int maxw)
{
    char b[80];
    int n = (maxw + s) / (4 * s);
    if (n < 0) n = 0;
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    snprintf(b, (size_t)n + 1, "%s", t);
    uc_text(c, x, y, b, s, col);
}

int ui_fit(const char *t, int maxw, int smax)
{
    int s = smax;
    while (s > 1 && shell_text_w(t, s) > maxw) --s;
    return s;
}

/* Greedy word wrap at size s into lines of at most w pixels. Returns the
 * line count, 0 when it does not fit (too many lines, or a word longer than
 * a line with nowhere to break it); with cut, words are cut and the lines
 * stop at max instead. A word longer than a line (a MAC, an IP address, a
 * path) breaks after a ':' '.' '-' '/' or '_', the rest on the next line:
 * whole, at the size, rather than one size down or cut. */
#define WRAP_MAX 6
#define WRAP_LEN UI_WRAP_LEN
static bool soft_break(char c) { return c == ':' || c == '.' || c == '-' || c == '/' || c == '_'; }

static int wrap(const char *t, int s, int w, char lines[][WRAP_LEN], int max, bool cut)
{
    int per = (w + s) / (4 * s);              /* characters per line */
    if (per < 1) return 0;
    if (per > WRAP_LEN - 1) per = WRAP_LEN - 1;
    int n = 0, len = 0;
    lines[0][0] = 0;
    const char *p = t;
    while (*p) {
        while (*p == ' ') ++p;
        if (!*p) break;
        int wl = 0;
        while (p[wl] && p[wl] != ' ') ++wl;
        const char *q = p;
        p += wl;
        for (bool first = true; wl > 0; first = false) {
            int pl = wl;                        /* this piece of the word */
            if (pl > per) {
                int j = per;
                while (j > 0 && !soft_break(q[j - 1])) --j;
                if (j > 0) pl = j;
                else if (!cut) return 0;
                else pl = wl = per;             /* cut: the rest of the word goes */
            }
            if (len && (!first || len + 1 + pl > per)) {   /* next line (the rest of a broken word always) */
                if (++n >= max) return cut ? n : 0;
                len = 0;
                lines[n][0] = 0;
            }
            if (len) lines[n][len++] = ' ';
            memcpy(&lines[n][len], q, (size_t)pl);
            len += pl;
            lines[n][len] = 0;
            q += pl;
            wl -= pl;
        }
    }
    return len || n ? n + 1 : 0;
}

int ui_wrap(const char *t, int s, int w, char lines[][UI_WRAP_LEN], int max)
{
    return t && t[0] && max > 0 ? wrap(t, s, w, lines, max, false) : 0;
}

void ui_text_box(ui_canvas_t *c, int x, int y, int w, int h, const char *t, int smax, uint16_t col)
{
    char lines[WRAP_MAX][WRAP_LEN];
    if (!t || !t[0]) return;
    for (int s = smax; s >= 1; --s) {
        int max = (h + 2 * s) / (7 * s);
        if (max > WRAP_MAX) max = WRAP_MAX;
        if (max < 1) continue;
        int n = wrap(t, s, w, lines, max, s == 1);
        if (!n) continue;
        int th = n * 7 * s - 2 * s, ty = y + (h - th) / 2;
        for (int i = 0; i < n; ++i) uc_text_c(c, x, w, ty + i * 7 * s, lines[i], s, col);
        return;
    }
}

/* -------------------------------------------------------------- blocks */
uint16_t ui_block_bg(int state)
{
    return state == UI_LIVE ? ui_live_px : state == UI_ALERT ? UI_NAVY_ALERT : UI_NAVY;   /* live: the theme's (ui_theme.cpp) */
}

uint16_t ui_ink(int state)
{
    switch (state) {
        case UI_SEL: return C_CYAN;
        case UI_LIVE: return C_ACCENT;
        case UI_ARMED: return C_YELLOW;
        case UI_ALERT: return C_RED;
        case UI_OFF: return C_DIM;
        default: return C_WHITE;
    }
}

void ui_block(ui_canvas_t *c, int x, int y, int w, int h, int state)
{
    uint16_t bg = ui_block_bg(state);
    bool thin = state == UI_NORMAL || state == UI_OFF;
    uint16_t fr = thin ? C_DARK : ui_ink(state);
    int t = thin ? 1 : 2;
    uc_fill(c, x, y, w, h, bg);
    uc_frame(c, x, y, w, h, t, fr);
    /* the full-screen canvas is the screen: follow the panel's corners there */
    int r[4] = { UI_RADIUS, UI_RADIUS, UI_RADIUS, UI_RADIUS };
    if (c->w == LCD_W && c->h == LCD_H) ui_corner_radii(x, y, w, h, r);
    uc_round(c, x, y, w, h, r, t, bg, fr, C_BLACK);
}

void ui_tile(ui_canvas_t *c, int x, int y, int w, int h, int state, const char *label, uint16_t lcol,
             const char *value, uint16_t vcol)
{
    ui_block(c, x, y, w, h, state);
    if (!value) {
        ui_text_box(c, x + 4, y + 4, w - 8, h - 8, label, 2, lcol);
        return;
    }
    int ls = ui_fit(label, w - 8, 2);
    uc_text_c(c, x, w, y + 7, label, ls, lcol);
    /* size 3 only for a value that fits on one line: two lines of it crowd the label */
    ui_text_box(c, x + 4, y + 19, w - 8, h - 23, value, shell_text_w(value, 3) <= w - 8 ? 3 : 2, vcol);
}

/* A button's block, as the main menu draws its tiles (launcher.cpp): the panel navy, a 1 px
 * accent frame; the button the hardware buttons picked 2 px in the title colour, a lit one
 * (on) 2 px accent on the accent's tint, an armed one yellow; a read-out (UI_OFF) 1 px dim,
 * so it does not look like a button. */
void ui_button_block(ui_canvas_t *c, int x, int y, int w, int h, int state)
{
    uint16_t bg = state == UI_LIVE ? ui_live_px : state == UI_ALERT ? UI_NAVY_ALERT : rgb(K_NAVY);
    uint16_t fr = state == UI_SEL ? C_TITLE : state == UI_ARMED ? C_YELLOW : state == UI_ALERT ? C_RED
                : state == UI_OFF ? C_DARK : C_ACCENT;
    int t = state == UI_NORMAL || state == UI_OFF ? 1 : 2;
    uc_fill(c, x, y, w, h, bg);
    uc_frame(c, x, y, w, h, t, fr);
    int r[4] = { UI_RADIUS, UI_RADIUS, UI_RADIUS, UI_RADIUS };
    if (c->w == LCD_W && c->h == LCD_H) ui_corner_radii(x, y, w, h, r);
    uc_round(c, x, y, w, h, r, t, bg, fr, C_BLACK);
}

void ui_button(ui_canvas_t *c, int x, int y, int w, int h, int state, const char *label, uint16_t lcol,
               const char *value, uint16_t vcol)
{
    ui_button_block(c, x, y, w, h, state);
    const int iw = w - 8;
    if (!value || !value[0]) {
        ui_text_box(c, x + 4, y + 4, iw, h - 8, label, 2, lcol);
        return;
    }
    /* the label: one or two lines of size 2, the top of every button in a row level */
    char lines[2][WRAP_LEN];
    int ls = 2, n = wrap(label, 2, iw, lines, 2, false);
    if (!n) {
        ls = ui_fit(label, iw, 2);
        strlcpy(lines[0], label, sizeof lines[0]);
        n = 1;
    }
    const int ly = y + 5, pitch = 7 * ls;
    for (int i = 0; i < n; ++i) uc_text_c(c, x, w, ly + i * pitch, lines[i], ls, lcol);
    /* the value in what is left: size 3 on one line, else size 2 in as many lines as it takes
     * (three under a one-line label in a grid button, 61 px: the box ends 3 px over the bottom) */
    int vy = ly + n * pitch + 1;
    ui_text_box(c, x + 4, vy, iw, y + h - 3 - vy, value, shell_text_w(value, 3) <= iw ? 3 : 2, vcol);
}

void ui_chevron(ui_canvas_t *c, int cx, int cy, int dir, int size, uint16_t col)
{
    int a = size, b = size / 2;
    switch (dir) {
        case 0: uc_line(c, cx + b, cy - a, cx - b, cy, 3, col); uc_line(c, cx - b, cy, cx + b, cy + a, 3, col); break;
        case 1: uc_line(c, cx - b, cy - a, cx + b, cy, 3, col); uc_line(c, cx + b, cy, cx - b, cy + a, 3, col); break;
        case 2: uc_line(c, cx - a, cy + b, cx, cy - b, 3, col); uc_line(c, cx, cy - b, cx + a, cy + b, 3, col); break;
        default: uc_line(c, cx - a, cy - b, cx, cy + b, 3, col); uc_line(c, cx, cy + b, cx + a, cy - b, 3, col); break;
    }
}

/* ------------------------------------------- full screen + common chrome */
ui_canvas_t *ui_screen(void)
{
    static ui_canvas_t c = { NULL, LCD_W, LCD_H };
    if (!c.px) {
        c.px = shell_px_alloc(LCD_W * LCD_H);
        if (c.px) memset(c.px, 0, LCD_W * LCD_H * 2);
    }
    return &c;
}

void ui_push(int x, int y, int w, int h)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LCD_W) w = LCD_W - x;
    if (y + h > LCD_H) h = LCD_H - y;
    if (w > 0 && h > 0) shell_lcd_blit(x, y, w, h, c->px + y * LCD_W + x, LCD_W);
}

void ui_push_all(void)
{
    ui_bar_frame();                 /* before the write: the bar it carries is the new screen's */
    ui_push(0, 0, LCD_W, LCD_H);
}

void ui_push_changed(void)
{
    ui_bar_frame();
    ui_canvas_t *c = ui_screen();
    if (c->px) shell_lcd_blit_changed(0, 0, LCD_W, LCD_H, c->px, LCD_W);
}

void ui_header(ui_canvas_t *c, const char *app, const char *page, const char *right, uint16_t rcol)
{
    uc_fill(c, 0, 0, c->w, UI_HDR_H, C_BLACK);
    /* in from the sides: the panel's rounded corners cut the header row */
    uc_text(c, UI_SAFE_X, 4, app, 2, C_CYAN);
    int x = UI_SAFE_X + shell_text_w(app, 2) + 10;
    if (page && page[0]) {
        uc_text(c, x, 4, page, 2, C_TITLE);
        x += shell_text_w(page, 2) + 10;
    }
    if (right && right[0]) {
        /* large when it is short and has room (a name, a MAC), else small:
         * a long status line in large type crowds the title */
        /* always size 2 (size 1 is half a millimetre on this panel): cut to the room left */
        int room = c->w - UI_SAFE_X - x - 6;
        char r[40];
        strlcpy(r, right, sizeof(r));
        while (r[0] && shell_text_w(r, 2) > room) r[strlen(r) - 1] = 0;
        uc_text_r(c, c->w - UI_SAFE_X, 4, r, 2, rcol);
    }
}

void ui_grid_rect(int slot, int *x, int *y)
{
    *x = UI_GX0 + (slot % 3) * (UI_TW + UI_GX);
    *y = UI_GY0 + (slot / 3) * (UI_TH + UI_GY);
}

int ui_grid_hit(int x, int y)
{
    /* Forgiving, like the home screen: below the header, a tap goes to the
     * nearest tile (gaps and the curved edges included). No tap paging at the
     * edges: the touch never reports closer than ~11 px there, so the arrow
     * strips caught taps meant for the outer tiles. Swipe or USR to page. */
    if (y < UI_GY0 - UI_GY) return UI_HIT_NONE;
    int col = (x - UI_GX0 + UI_GX / 2) / (UI_TW + UI_GX);
    if (col < 0) col = 0;
    if (col > 2) col = 2;
    int row = y < UI_GY0 + UI_TH + UI_GY / 2 ? 0 : 1;
    return row * 3 + col;
}

void ui_arrows(ui_canvas_t *c, int y0, int h, bool left, bool right)
{
    uc_fill(c, 0, y0, UI_EDGE, h, C_BLACK);
    uc_fill(c, c->w - UI_EDGE, y0, UI_EDGE, h, C_BLACK);
    /* No chevrons: they sat on the outer tiles, the panel's edge takes no
     * taps, and the page dots already say where you are. */
    (void)left;
    (void)right;
}

/* ------------------------------------------------------------ overlays */
typedef struct {
    bool on;
    int x, y, w, h;
    int px0, py0, pw, ph;          /* where it was, for the repaint on show */
    uint16_t *px;
    int cap;
} overlay_t;
static overlay_t s_ov[UI_OV_COUNT];

uint16_t *ui_overlay_begin(int id, int x, int y, int w, int h)
{
    overlay_t *o = &s_ov[id];
    if (w * h > o->cap) {
        uint16_t *p = shell_px_alloc((size_t)w * h);
        if (!p) return NULL;
        if (o->on) {                               /* the old picture is gone: take it off first */
            o->on = false;
            shell_lcd_repaint(o->x, o->y, o->w, o->h);
        }
        free(o->px);
        o->px = p;
        o->cap = w * h;
    }
    if (o->on) { o->px0 = o->x; o->py0 = o->y; o->pw = o->w; o->ph = o->h; }
    else o->pw = o->ph = 0;
    o->x = x; o->y = y; o->w = w; o->h = h;
    return o->px;
}

void ui_overlay_show(int id)
{
    overlay_t *o = &s_ov[id];
    if (!o->px) return;
    o->on = true;
    if (o->pw && (o->px0 != o->x || o->py0 != o->y || o->pw != o->w || o->ph != o->h)) {
        int x0 = o->x < o->px0 ? o->x : o->px0, y0 = o->y < o->py0 ? o->y : o->py0;
        int x1 = o->x + o->w > o->px0 + o->pw ? o->x + o->w : o->px0 + o->pw;
        int y1 = o->y + o->h > o->py0 + o->ph ? o->y + o->h : o->py0 + o->ph;
        shell_lcd_repaint(x0, y0, x1 - x0, y1 - y0);
    } else {
        shell_lcd_repaint(o->x, o->y, o->w, o->h);
    }
    o->pw = o->ph = 0;
}

void ui_overlay_hide(int id)
{
    overlay_t *o = &s_ov[id];
    if (!o->on) return;
    o->on = false;
    shell_lcd_repaint(o->x, o->y, o->w, o->h);
}

bool ui_overlay_shown(int id) { return s_ov[id].on; }

bool ui_overlay_hits(int x, int y, int w, int h)
{
    for (int i = 0; i < UI_OV_COUNT; ++i) {
        const overlay_t *o = &s_ov[i];
        if (o->on && x < o->x + o->w && o->x < x + w && y < o->y + o->h && o->y < y + h) return true;
    }
    return false;
}

void ui_overlay_compose(int x0, int y, int w, uint16_t *dst)
{
    for (int i = 0; i < UI_OV_COUNT; ++i) {          /* later ids on top */
        const overlay_t *o = &s_ov[i];
        if (!o->on || y < o->y || y >= o->y + o->h) continue;
        int a = x0 > o->x ? x0 : o->x, b = x0 + w < o->x + o->w ? x0 + w : o->x + o->w;
        if (a >= b) continue;
        memcpy(dst + (a - x0), o->px + (y - o->y) * o->w + (a - o->x), (size_t)(b - a) * 2);
    }
}

/* --------------------------------------------------------------- toast */
static uint32_t s_toast_until, s_toast_ms;

void ui_toast(const char *text, uint16_t color, uint32_t ms)
{
    /* one line of size 2, else two (size 1 is half a millimetre on this panel), else size 1 */
    const int maxw = LCD_W - 28;
    char lines[2][WRAP_LEN];
    int s = 2, n = 1;
    if (shell_text_w(text, 2) > maxw && !(n = wrap(text, 2, maxw, lines, 2, false))) {
        s = 1;
        n = 1;
    }
    int tw = n == 2 ? max(shell_text_w(lines[0], 2), shell_text_w(lines[1], 2)) : shell_text_w(text, s);
    if (tw > maxw) tw = maxw;
    int w = tw + 24, h = n == 2 ? 38 : 24;
    if (w < 96) w = 96;
    int x = (LCD_W - w) / 2, y = LCD_H - h - 1;      /* over the bottom bar, its one line level with the bar's */
    uint16_t *px = ui_overlay_begin(UI_OV_TOAST, x, y, w, h);
    if (!px) return;
    ui_canvas_t c = { px, w, h };
    uc_fill(&c, 0, 0, w, h, UI_NAVY);
    uc_frame(&c, 0, 0, w, h, 2, color);
    int r[4] = { UI_RADIUS, UI_RADIUS, UI_RADIUS, UI_RADIUS };
    uc_round(&c, 0, 0, w, h, r, 2, UI_NAVY, color, C_BLACK);
    if (n == 2) {
        uc_text_c(&c, 0, w, 6, lines[0], 2, color);
        uc_text_c(&c, 0, w, 21, lines[1], 2, color);
    } else {
        uc_text_w(&c, (w - tw) / 2, (h - 5 * s) / 2, text, s, color, tw);
    }
    ui_overlay_show(UI_OV_TOAST);
    s_toast_ms = ms;
    s_toast_until = millis() + ms;
}

void ui_toast_again(void) { s_toast_until = millis() + s_toast_ms; }

void ui_toast_tick(uint32_t now)
{
    if (ui_overlay_shown(UI_OV_TOAST) && (int32_t)(now - s_toast_until) >= 0) ui_overlay_hide(UI_OV_TOAST);
}

/* ------------------------------------------------------------- PIN box */
static uint32_t s_pin_shown, s_pin_away;   /* the PIN in the box; the one the bottom button twice took away */
static unsigned s_pin_secs;

void ui_pin_box(uint32_t pin, unsigned secs_left)
{
    /* The whole screen, one layer: nothing of the app shows around it and no banner goes on top
     * (a toast is taken off while it is up), so the PIN is the only thing to read (the user's:
     * "make sure the pairing box doesn't have multiple layers"). Drawn again only when the
     * seconds left change; when it goes, the screen under it comes back. A PIN taken away
     * (ui_pin_box_away) is not shown again, though its pairing still calls for it each tick. */
    if (s_pin_away && pin == s_pin_away) return;
    if (ui_overlay_shown(UI_OV_TOAST)) ui_overlay_hide(UI_OV_TOAST);
    if (ui_overlay_shown(UI_OV_PIN) && pin == s_pin_shown && secs_left == s_pin_secs) return;
    const int bw = LCD_W, bh = LCD_H;
    uint16_t *px = ui_overlay_begin(UI_OV_PIN, 0, 0, bw, bh);
    if (!px) return;
    ui_canvas_t c = { px, bw, bh };
    uc_fill(&c, 0, 0, bw, bh, UI_NAVY);
    uc_text_c(&c, 0, bw, 28, "BLUETOOTH PAIRING", 2, C_CYAN);
    char t[16];
    const bool own = pin == UI_PIN_OWN;
    if (own) snprintf(t, sizeof(t), "YOUR OWN PIN");
    else snprintf(t, sizeof(t), "%06lu", (unsigned long)(pin % 1000000UL));
    int ps = ui_fit(t, bw - 24, 8);
    uc_text_c(&c, 0, bw, (bh - 7 * ps) / 2, t, ps, C_WHITE);
    const char *hint = own ? "TYPE IT ON YOUR PHONE" : "ENTER IT ON YOUR PHONE";
    uc_text_c(&c, 0, bw, bh - 62, hint, ui_fit(hint, bw - 16, 2), C_DIM);
    char left[16];
    snprintf(left, sizeof(left), "%uS", secs_left);
    uc_text_c(&c, 0, bw, bh - 36, left, 2, C_DIM);
    ui_overlay_show(UI_OV_PIN);
    s_pin_shown = pin;
    s_pin_secs = secs_left;
}

/* Its pairing over (paired, a wrong PIN, its minute up): the next PIN is shown, whatever it is. */
void ui_pin_box_hide(void)
{
    ui_overlay_hide(UI_OV_PIN);
    s_pin_away = 0;
}

void ui_pin_box_away(void)
{
    if (!ui_overlay_shown(UI_OV_PIN)) return;
    s_pin_away = s_pin_shown;
    ui_overlay_hide(UI_OV_PIN);
}
