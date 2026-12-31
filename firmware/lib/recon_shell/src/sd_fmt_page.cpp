/**
 * sd_fmt_page.cpp - FORMAT CARD (SETTINGS > MAPS, SETTINGS > LOGS > CARD, and the MAP's own button when the card in
 * the slot is not FAT32): the card, what is on it, and FORMAT, which asks once more with the card's size
 * (ui_confirm). All of it comes from sd_fmt.h and FORMAT runs the console's `sdfmt yes`, so USB and the phone see
 * the same. The page can be left while it formats: the card's own task goes on, and a toast says how it ended.
 */
#include "sd_fmt.h"
#include "ui_menu.h"
#include "rb_mesh.h"

static sdfmt_info_t I;                     /* as the page's first button was made: one look for all of them */
static int s_at;                           /* the button being made: its value is asked for right after */

enum { R_CARD, R_ON, R_FORMAT, R_LAST };

static void v_row(char *o, size_t n)
{
    char t[16];
    o[0] = 0;
    switch (s_at) {
        case R_CARD:
            if (I.in) sf_size_text(o, n, I.bytes);
            else snprintf(o, n, "%s", I.known ? "NONE" : "-");
            break;
        case R_ON:
            if (!I.in || I.running) snprintf(o, n, "-");
            else if (!I.mounted || !I.usedKnown) snprintf(o, n, "%s", sf_on_word(I.on));
            else if (!I.used) snprintf(o, n, "NOTHING");
            else {
                sf_size_text(t, sizeof t, I.used < 1000000 ? 1000000 : I.used);
                snprintf(o, n, "%s USED", t);
            }
            break;
        case R_FORMAT:
            if (I.running) snprintf(o, n, "%u%%", I.pct);
            else snprintf(o, n, "%s", I.busy);
            break;
        default:
            if (I.running) sf_left_text(o, n, I.left_s);
            else if (I.last == SF_E_OK) {
                snprintf(o, n, "DONE");
                ui_menu_value_color(C_ACCENT);
            } else snprintf(o, n, "FAILED: %s", sf_why(I.last));
    }
}

static void t_format(void)
{
    static char s_ask[28];                 /* (ui_confirm knows its question by where it is) */
    static uint32_t s_for;
    char sz[16];
    sdfmt_info(&I);                        /* as it is now, not as the page last drew it */
    if (!I.in || I.running || I.busy[0]) return;
    if (s_for != I.id) ui_confirm_cancel();   /* another card than the one it asked about */
    s_for = I.id;
    sf_size_text(sz, sizeof sz, I.bytes);
    snprintf(s_ask, sizeof s_ask, "ERASES ALL %s", sz);
    if (ui_confirm(s_ask)) rbmesh_console_line("sdfmt yes");
}

static bool rows(int i, ui_mrow_t *r)
{
    if (i < 0 || i > R_LAST) return false;
    if (i == R_CARD) {
        sdfmt_watch();
        sdfmt_info(&I);
    }
    s_at = i;
    r->value = v_row;
    switch (i) {
        case R_CARD: r->label = "CARD"; return true;
        case R_ON: r->label = "ON IT"; return true;
        case R_FORMAT:
            r->label = I.running ? "FORMATTING" : "FORMAT";
            if (I.running) r->mark = UI_MARK_WAIT;
            else if (I.in && !I.busy[0]) r->action = t_format;   /* no card, or one in use: greyed */
            return true;
        default:
            r->label = I.running ? "TIME LEFT" : "LAST FORMAT";
            return I.running || I.last >= 0;
    }
}

extern const ui_menu_t k_msdfmt = { "FORMAT CARD", NULL, 0, NULL, 0, rows };
