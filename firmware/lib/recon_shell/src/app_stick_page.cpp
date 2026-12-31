/**
 * app_stick_page.cpp - the app stick on the screen (app_stick.h): what is there while the Recon is a USB stick, and
 * SETTINGS > CAR APP, with the app file on the card and START.
 */
#include "app_stick.h"

#if RB_APP_STICK

#include "app_stick_core.h"
#include "sd_fmt.h"
#include "ui_kit.h"
#include "ui_menu.h"

/* ---------------------------------------------------------- while it is a stick */
#define BAR_Y 112
#define BAR_H 12

static void bar(ui_canvas_t *c, unsigned pct)
{
    const int w = LCD_W - 2 * UI_SAFE_X;
    uc_fill(c, UI_SAFE_X, BAR_Y, w, BAR_H, C_PANEL);
    uc_fill(c, UI_SAFE_X, BAR_Y, (int)(w * pct / 100), BAR_H, C_ACCENT);
}

void app_stick_draw(int st, unsigned pct, uint32_t size)
{
    static int s_st = -1;
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    if (st == s_st && st >= AS_OPEN) {     /* the bar alone: the card shares the panel's bus */
        bar(c, pct);
        ui_push(0, BAR_Y, LCD_W, BAR_H);
        return;
    }
    s_st = st;
    char t[16] = "";
    if (size) sf_size_text(t, sizeof t, size);
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    ui_header(c, "CAR APP", "USB STICK", t, C_DIM);
    const bool why = st > AS_LOOK && st < AS_PLUG;
    ui_text_box(c, 10, 28, LCD_W - 20, 76, as_say(st), 4,
                why ? C_RED : st == AS_DONE ? C_ACCENT : st == AS_HALT ? C_YELLOW : C_WHITE);
    if (st >= AS_OPEN) bar(c, pct);
    if (st != AS_LOOK) uc_text_c(c, 0, LCD_W, 142, "ANY BUTTON: BACK", 2, C_DIM);
    ui_push(0, 0, LCD_W, LCD_H);           /* (not ui_push_all: the bottom bar is the shell's) */
}

/* ---------------------------------------------------------- SETTINGS > CAR APP */
static app_stick_card_t I;                 /* as the page's first button was made ... */
static const char *s_wait = "";            /* ... and what START has to wait for */
static int s_at;                           /* the button being made: its value is asked for right after */

enum { R_FILE, R_STICK };

static void v_row(char *o, size_t n)
{
    size_t l;
    switch (s_at) {
    case R_STICK:
        snprintf(o, n, "%s", I.is != AS_PLUG ? "-" : *s_wait ? s_wait : "START");
        break;
    default:
        l = I.is == AS_PLUG ? strlen(I.name) : 0;
        if (I.is == AS_LOOK) snprintf(o, n, "-");
        else if (I.is == AS_NOCARD) snprintf(o, n, "NO CARD");
        else if (I.is == AS_NOFAT) snprintf(o, n, "NOT FAT32");
        else if (I.is == AS_NOAPP) snprintf(o, n, "NONE");
        else if (l < 5) snprintf(o, n, "NO READ");
        else if (as_version(I.name, o, 12)) return;
        else if (l - 4 <= 11) snprintf(o, n, "%.*s", (int)(l - 4), I.name);     /* whole, or its size instead */
        else sf_size_text(o, n, I.size);
    }
}

static bool rows(int i, ui_mrow_t *r)
{
    if (i < R_FILE || i > R_STICK) return false;
    if (i == R_FILE) {
        sdfmt_slot();                      /* a card put in, or another one, while the page is open */
        app_stick_card(&I, false);
        s_wait = app_stick_not_now(false);
    }
    s_at = i;
    r->value = v_row;
    if (i == R_FILE) r->label = "APP FILE";
    else {
        r->label = "USB STICK";
        if (I.is == AS_PLUG && !*s_wait) r->action = app_stick_go;             /* no file, or not now: greyed */
    }
    return true;
}
static void opens(void) { app_stick_card(&I, true); }

extern const ui_menu_t k_mcar = { "CAR APP", NULL, 0, NULL, 0, rows, opens };

#endif
