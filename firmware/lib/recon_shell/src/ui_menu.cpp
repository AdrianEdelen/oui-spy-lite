/**
 * ui_menu.cpp - menus as pages of big buttons (ui_menu.h).
 */
#include "ui_menu.h"

#include <stdio.h>
#include <string.h>

#include "ui_kit.h"
#include "ui_bar.h"

#define DEPTH  8
#define VAL_N  40
#define G_Y0   (UI_HDR_H + 3)             /* the grid: two rows under the header */
#define G_H    UI_TH                      /* 61: the grid ends where the bottom bar starts */
#define G_GAP  4                          /* between buttons, across and down */

struct MenuState {
    const ui_menu_t *s_stack[DEPTH];
    int s_page[DEPTH];
    int s_depth;                       /* s_stack[s_depth] is shown */
    int s_sel = -1;                    /* the button the hardware buttons picked, -1 none */
    int s_armed = -1;                  /* the button waiting for its second tap, -1 none */
    int s_index;
    uint32_t s_hash[UI_MENU_SLOTS];    /* what each button shows, to send only a change */
    int s_shownPages;
    uint32_t s_tickMs;

};
static MenuState menus[2];
static unsigned currentMenu;
void menu_glass_exchange(bool reset) {
    currentMenu ^= 1;
    if (reset) menus[currentMenu] = MenuState{};
}
#define s_stack menus[currentMenu].s_stack
#define s_page menus[currentMenu].s_page
#define s_depth menus[currentMenu].s_depth
#define s_sel menus[currentMenu].s_sel
#define s_armed menus[currentMenu].s_armed
#define s_index menus[currentMenu].s_index
#define s_hash menus[currentMenu].s_hash
#define s_shownPages menus[currentMenu].s_shownPages
#define s_tickMs menus[currentMenu].s_tickMs
static const ui_menu_t *cur(void) { return s_stack[s_depth]; }

int ui_menu_per(void) { return cur() && cur()->per == 8 ? 8 : 6; }
static int cols(void) { return ui_menu_per() / 2; }
static int tile_w(void) { return cols() == 4 ? 75 : 100; }
/* the grid centred: 4 x 75 + 3 gaps leave 4 px a side, 3 x 100 + 2 gaps 6 */
static int grid_x0(void) { return (LCD_W - cols() * tile_w() - (cols() - 1) * G_GAP) / 2; }

void ui_menu_slot_rect(int k, int *x, int *y, int *w, int *h)
{
    *x = grid_x0() + (k % cols()) * (tile_w() + G_GAP);
    *y = G_Y0 + (k / cols()) * (G_H + G_GAP);
    *w = tile_w();
    *h = G_H;
}

static bool row_at(const ui_menu_t *m, int i, ui_mrow_t *o)
{
    if (i < 0) return false;
    if (m->dyn) {
        *o = {};                                  /* what a maker leaves out: none, AUTO */
        return m->dyn(i, o);
    }
    if (m->flat) {
        if (i >= m->nflat) return false;
        *o = { m->flat[i].label, m->flat[i].value, m->flat[i].action, NULL, UI_MARK_AUTO };
        return true;
    }
    if (i >= m->count) return false;
    *o = m->rows[i];
    return true;
}

static int row_count(const ui_menu_t *m)
{
    ui_mrow_t r;
    int n = 0;
    while (n < 64 && row_at(m, n, &r)) n++;
    return n;
}

int ui_menu_pages(void)
{
    int n = row_count(cur()), per = ui_menu_per();
    return n ? (n + per - 1) / per : 1;
}

/* ------------------------------------------------------------- a button */
typedef struct {
    char label[48];
    char value[VAL_N];
    int state;
    uint16_t lcol, vcol;
} button_t;

/* A switch that is on: lit. */
static bool on_word(const char *v)
{
    static const char *const k[] = { "ON", "UP", "AUTO", "SHOWN", "SHARED", "IN", "LINKED", "CONNECTED" };
    for (const char *w : k)
        if (!strcmp(v, w)) return true;
    return !strncmp(v, "ON ", 3);                 /* "ON  12 CH" (SDR's band) */
}

static bool off_word(const char *v)
{
    static const char *const k[] = { "OFF", "NONE", "-", "NO KEY", "MUTED", "OUT", "BLOCKED", "NO FIX", "NOT FITTED", "NOT HEARD" };
    for (const char *w : k)
        if (!strcmp(v, w)) return true;
    return false;
}

/* Button k of the page shown; false for an empty place. The value is read right after its
 * row is made: a menu made on the fly (SDR's bands) tells the value its row by the last one
 * made. */
static uint16_t s_vcolHint;                     /* a value's own colour, set while it is read */
void ui_menu_value_color(uint16_t c) { s_vcolHint = c; }

static bool button_get(int k, button_t *b)
{
    ui_mrow_t r;
    if (k < 0 || k >= ui_menu_per() || !row_at(cur(), s_page[s_depth] * ui_menu_per() + k, &r)) return false;
    b->value[0] = 0;
    s_vcolHint = 0;
    if (r.value) r.value(b->value, sizeof b->value);
    uint16_t hint = s_vcolHint;
    s_vcolHint = 0;
    strlcpy(b->label, r.label ? r.label : "", sizeof b->label);
    bool acts = r.action || r.sub;
    const char *cf = k == s_armed ? ui_confirm_pending() : NULL;
    if (cf) {                                     /* what the second tap does, in yellow */
        strlcpy(b->value, cf, sizeof b->value);
        strlcpy(b->label, "TAP AGAIN", sizeof b->label);
        b->state = UI_ARMED;
        b->lcol = b->vcol = C_YELLOW;
        return true;
    }
    if (r.mark == UI_MARK_ALERT || r.mark == UI_MARK_WAIT) {   /* red / yellow whatever the words */
        b->state = r.mark == UI_MARK_ALERT ? UI_ALERT : UI_ARMED;
        b->lcol = C_WHITE;
        b->vcol = r.mark == UI_MARK_ALERT ? C_RED : C_YELLOW;
        return true;
    }
    bool lit = acts && (r.mark == UI_MARK_LIT || on_word(b->value));
    b->state = k == s_sel ? UI_SEL : lit ? UI_LIVE : acts ? UI_NORMAL : UI_OFF;   /* a read-out: no button frame */
    b->lcol = acts ? C_TITLE : C_DIM;             /* a read-out: its label dim */
    b->vcol = lit ? C_ACCENT : off_word(b->value) ? C_DIM : !strncmp(b->value, "FAILED", 6) ? C_RED : C_WHITE;
    if (hint) b->vcol = hint;                     /* the row's value said its own colour */
    return true;
}

static uint32_t button_hash(int k)
{
    button_t b;
    uint32_t h = 2166136261u;
    auto mix = [&](const void *p, size_t n) {
        for (size_t i = 0; i < n; ++i) h = (h ^ ((const uint8_t *)p)[i]) * 16777619u;
    };
    if (!button_get(k, &b)) return 0;
    mix(b.label, strlen(b.label) + 1);
    mix(b.value, strlen(b.value) + 1);
    mix(&b.state, sizeof b.state);
    mix(&b.lcol, sizeof b.lcol);
    mix(&b.vcol, sizeof b.vcol);
    return h | 1;                                 /* 0 is an empty place */
}

static void button_draw(int k)
{
    ui_canvas_t *c = ui_screen();
    int x, y, w, h;
    ui_menu_slot_rect(k, &x, &y, &w, &h);
    uc_fill(c, x, y, w, h, C_BLACK);
    button_t b;
    if (!button_get(k, &b)) return;
    ui_button(c, x, y, w, h, b.state, b.label, b.lcol, b.value, b.vcol);
}

static void button_send(int k)
{
    int x, y, w, h;
    ui_menu_slot_rect(k, &x, &y, &w, &h);
    ui_push(x, y, w, h);
}

/* --------------------------------------------------------------- drawing */
/* The header: "<" and the root's name in the accent, this level's in the title colour; then the
 * root's chrome over it. */
static void header_draw(ui_canvas_t *c)
{
    const ui_menu_t *m = cur();
    uc_fill(c, 0, 0, LCD_W, G_Y0, C_BLACK);
    int x = UI_SAFE_X;
    if (s_depth) {
        uc_text(c, x, 4, "<", 2, C_CYAN);
        x += 16;
    }
    uc_text(c, x, 4, s_stack[0]->title, 2, C_CYAN);
    x += shell_text_w(s_stack[0]->title, 2) + 10;
    if (s_depth) uc_text_w(c, x, 4, m->title, 2, C_TITLE, LCD_W - UI_SAFE_X - x);
    if (s_stack[0]->chrome) s_stack[0]->chrome(c, s_depth);
}

void ui_menu_header(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px || !cur()) return;
    header_draw(c);
    ui_push(0, 0, LCD_W, G_Y0);
}

void ui_menu_draw(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    const ui_menu_t *m = cur();
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    header_draw(c);

    int np = ui_menu_pages();
    if (s_page[s_depth] >= np) s_page[s_depth] = np - 1;
    bool any = false;
    for (int k = 0; k < ui_menu_per(); ++k) {
        button_draw(k);
        s_hash[k] = button_hash(k);
        any |= s_hash[k] != 0;
    }
    for (int k = ui_menu_per(); k < UI_MENU_SLOTS; ++k) s_hash[k] = 0;
    if (!any) ui_text_box(c, 20, G_Y0 + 20, LCD_W - 40, 60, m->empty ? m->empty : "NOTHING HERE", 2, C_WHITE);
    ui_bar_dots(np, s_page[s_depth]);            /* the bottom bar's, before the write */
    s_shownPages = np;
    ui_push_all();                                /* one write: no clear, no flash */
}

/* Only the buttons whose text or state changed, each sent on its own. */
static void refresh(void)
{
    if (ui_menu_pages() != s_shownPages) {
        ui_menu_draw();
        return;
    }
    for (int k = 0; k < ui_menu_per(); ++k) {
        uint32_t h = button_hash(k);
        if (h == s_hash[k]) continue;
        if (!h || !s_hash[k]) {                   /* a button came or went: the empty message too */
            ui_menu_draw();
            return;
        }
        s_hash[k] = h;
        button_draw(k);
        button_send(k);
    }
}

/* ------------------------------------------------------------ navigation */
static void enter_menu(void)
{
    s_sel = s_armed = -1;
    ui_confirm_cancel();
    if (cur()->on_open) cur()->on_open();
    ui_menu_draw();
}

void ui_menu_open(const ui_menu_t *root)
{
    s_depth = 0;
    s_stack[0] = root;
    s_page[0] = 0;
    enter_menu();
}

void ui_menu_push(const ui_menu_t *m)
{
    if (s_depth + 1 >= DEPTH) return;
    s_stack[++s_depth] = m;
    s_page[s_depth] = 0;
    enter_menu();
}

void ui_menu_back(void)
{
    if (!s_depth) return;
    s_depth--;
    s_sel = s_armed = -1;
    ui_confirm_cancel();
    if (s_page[s_depth] >= ui_menu_pages()) s_page[s_depth] = 0;
    ui_menu_draw();
}

int ui_menu_index(void) { return s_index; }
void ui_menu_show_row(int i) { s_page[s_depth] = i > 0 ? i / ui_menu_per() : 0; }   /* the draw keeps it in range */
int ui_menu_depth(void) { return s_depth; }
int ui_menu_page(void) { return s_page[s_depth]; }

static void disarm(void)
{
    if (s_armed < 0) return;
    s_armed = -1;
    ui_confirm_cancel();
    refresh();
}

static void run(int k)
{
    ui_mrow_t r;
    int i = s_page[s_depth] * ui_menu_per() + k;
    if (!row_at(cur(), i, &r)) {                  /* an empty place */
        disarm();
        return;
    }
    if (s_armed >= 0 && s_armed != k) {           /* another button: the first one's ask is off */
        s_armed = -1;
        ui_confirm_cancel();
    }
    s_index = i;
    const ui_menu_t *before = cur();
    int depth = s_depth;
    const uint32_t seq = shell_screen_seq();
    if (r.action) r.action();
    if (shell_screen_seq() != seq) return;        /* it opened another app (ABOUT): the screen is that app's */
    if (ui_kb_active()) return;                   /* the keyboard took the screen */
    if (cur() != before || s_depth != depth) return;   /* it moved the menu itself (and drew it) */
    s_armed = ui_confirm_pending() ? k : -1;      /* it wants a second tap */
    if (r.sub) {
        ui_menu_push(r.sub);
        shell_beep(1600, 20);
        return;
    }
    refresh();
}

static void set_page(int p)
{
    int n = ui_menu_pages();
    s_page[s_depth] = (p % n + n) % n;
    s_sel = s_armed = -1;
    ui_confirm_cancel();
    ui_menu_draw();
}

/* The nearest button: the gaps and the panel's curved edges take taps too. */
static int hit(int x, int y)
{
    int w = tile_w(), x0 = grid_x0();
    int col = (x - x0 + G_GAP / 2) / (w + G_GAP);
    if (x < x0) col = 0;
    if (col > cols() - 1) col = cols() - 1;
    int row = y < G_Y0 + G_H + G_GAP / 2 ? 0 : 1;
    return row * cols() + col;
}

bool ui_menu_touch(touch_event_t ev, int x, int y)
{
    if (ev == TOUCH_SWIPE_RIGHT) {
        if (s_page[s_depth] > 0) set_page(s_page[s_depth] - 1);
        else if (s_depth) { ui_menu_back(); shell_beep(900, 20); }
        return true;
    }
    if (ev == TOUCH_SWIPE_LEFT) {
        if (ui_menu_pages() > 1 && s_page[s_depth] < ui_menu_pages() - 1) set_page(s_page[s_depth] + 1);
        return true;
    }
    if (ev != TOUCH_TAP) return ev == TOUCH_HOLD;
    if (y < G_Y0 - 2) {                           /* the header: back */
        if (s_depth) { ui_menu_back(); shell_beep(900, 20); }
        return true;
    }
    run(hit(x, y));
    return true;
}

bool ui_menu_button(int btn)
{
    if (btn == 1) {                               /* USR2: the next button, onto the next page */
        ui_mrow_t r;
        int next = s_sel + 1, per = ui_menu_per();
        if (next >= per || !row_at(cur(), s_page[s_depth] * per + next, &r)) {
            int p = s_page[s_depth] + 1;
            s_page[s_depth] = p >= ui_menu_pages() ? 0 : p;
            s_sel = 0;
            s_armed = -1;
            ui_confirm_cancel();
            ui_menu_draw();
            return true;
        }
        s_sel = next;
        refresh();
        return true;
    }
    if (s_sel < 0) {                              /* the first press shows where the buttons are */
        s_sel = 0;
        refresh();
        return true;
    }
    run(s_sel);
    return true;
}

void ui_menu_tick(void)
{
    uint32_t now = millis();
    if (s_armed >= 0 && !ui_confirm_pending()) s_armed = -1;   /* its 3 s are up: plain again */
    if (now - s_tickMs < 500) return;
    s_tickMs = now;
    refresh();
}

#undef s_stack
#undef s_depth
const ui_menu_t *glass_menu(bool pinned) {
    const MenuState &menu=menus[currentMenu ^ (pinned ? 1u : 0u)];
    return menu.s_stack[menu.s_depth];
}
