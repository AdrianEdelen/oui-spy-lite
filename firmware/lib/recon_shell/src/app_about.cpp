/**
 * app_about.cpp - about app: versions and wiring, then the credits, a page each for ESP-SDR and
 * C5VRX, in blocks above the bottom bar (its dots say which page). Swipe (or a button) for the
 * next page.
 */
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "shell.h"
#include "ui_kit.h"
#include "ui_bar.h"

static char s_shown[24];          /* the C5 line on screen, to redraw when it changes */
static int s_page;                /* 0 versions, 1 ESP-SDR's credits, 2 C5VRX's */
#define PAGES 3

static void c5_text(char *t, size_t n)
{
    if (shell_have_info)
        snprintf(t, n, "V%u %s", (unsigned)shell_info[LINK_INFO_VERSION], (shell_info[LINK_INFO_FLAGS] & LINK_F_PAL) ? "PAL" : "NTSC");
    else
        snprintf(t, n, "WAITING");
}

static void draw_versions(ui_canvas_t *c)
{
    ui_block(c, 4, 21, LCD_W - 8, 38, UI_SEL);
    uc_text_c(c, 4, LCD_W - 8, 30, "OUI SPY RECON", 4, C_CYAN);

    const int tw = (LCD_W - 8 - 8) / 3, ty = 63, th = 44;
    char t[24];
    snprintf(t, sizeof(t), "V%u", (unsigned)LINK_VERSION);
    ui_tile(c, 4, ty, tw, th, UI_NORMAL, "LINK", C_DIM, t, C_WHITE);
    c5_text(t, sizeof(t));
    strcpy(s_shown, t);
    ui_tile(c, 4 + tw + 4, ty, tw, th, shell_have_info ? UI_NORMAL : UI_OFF, "C5 FIRMWARE", C_DIM, t,
            shell_have_info ? C_WHITE : C_DIM);
    ui_tile(c, 4 + 2 * (tw + 4), ty, LCD_W - 8 - 2 * (tw + 4), th, UI_NORMAL, "VIDEO", C_DIM, "5.8 GHZ", C_ACCENT);

    ui_block(c, 4, 111, LCD_W - 8, UI_BODY_H - 111, UI_NORMAL);
    uc_text_c(c, 4, LCD_W - 8, 117, "RX D6 (TX) -> D11 PAD", 2, C_DIM);
    uc_text_c(c, 4, LCD_W - 8, 131, "TX D7 (RX) <- D12 PAD", 2, C_DIM);
}

/* The work the Recon's C5 runs that others wrote. C5VRX: Twotoz made it; Konrad Iturbe's fork
 * added link mode and the T-Embed display, where the Recon's link started. */
static void draw_credits_sdr(ui_canvas_t *c)
{
    ui_block(c, 4, 21, LCD_W - 8, UI_BODY_H - 21, UI_SEL);
    uc_text(c, 14, 28, "ESP-SDR", 3, C_CYAN);
    uc_text_r(c, LCD_W - 14, 32, "THE SDR TILE", 2, C_DIM);
    uc_text(c, 14, 56, "ESPARGOS: FLORIAN EUCHNER,", 2, C_WHITE);
    uc_text(c, 14, 70, "ZOLTAN DOCZI AND CONTRIBUTORS", 2, C_WHITE);
    uc_text(c, 14, 98, "GPL-3.0, ITS OWN IMAGE ON THE C5", 2, C_DIM);
    uc_text(c, 14, 112, "GITHUB.COM/ESPARGOS/ESP-SDR", 2, C_DIM);
}

static void draw_credits_vrx(ui_canvas_t *c)
{
    ui_block(c, 4, 21, LCD_W - 8, UI_BODY_H - 21, UI_NORMAL);
    uc_text(c, 14, 28, "C5VRX", 3, C_CYAN);
    uc_text_r(c, LCD_W - 14, 32, "THE C5'S FPV VIDEO", 2, C_DIM);
    uc_text(c, 14, 52, "TWOTOZ", 2, C_WHITE);
    uc_text_r(c, LCD_W - 14, 52, "MADE IT", 2, C_DIM);
    uc_text(c, 14, 66, "GITHUB.COM/TWOTOZ/C5VRX", 2, C_DIM);
    uc_text(c, 14, 86, "KONRAD ITURBE", 2, C_WHITE);
    uc_text(c, 14, 100, "LINK MODE AND THE T-EMBED", 2, C_DIM);
    uc_text(c, 14, 114, "GITHUB.COM/KONRADIT/C5VRX", 2, C_DIM);
    uc_text_r(c, LCD_W - 14, 130, "GPL-3.0, BOTH", 2, C_DIM);
}

static void about_draw(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    ui_header(c, "ABOUT", s_page ? "CREDITS" : NULL, NULL, 0);
    if (s_page == 1) draw_credits_sdr(c);
    else if (s_page == 2) draw_credits_vrx(c);
    else draw_versions(c);
    ui_bar_dots(PAGES, s_page);
    ui_push_all();
}

static void about_enter(void) { about_draw(); }

static void about_tick(void)
{
    if (s_page) return;
    char t[24];
    c5_text(t, sizeof(t));
    if (strcmp(t, s_shown)) about_draw();
}

static void flip(int dir)
{
    s_page = (s_page + dir + PAGES) % PAGES;
    shell_beep(1400, 15);
    about_draw();
}

static bool about_touch(touch_event_t ev, int x, int y)
{
    (void)x; (void)y;
    if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {
        flip(ev == TOUCH_SWIPE_LEFT ? 1 : -1);
        return true;
    }
    return ev == TOUCH_HOLD;
}

static bool about_button(int btn, bool long_press)
{
    (void)btn;
    (void)long_press;
    flip(1);
    return true;
}

const App k_app_about = { "ABOUT", about_enter, NULL, about_tick, about_touch, about_button };
