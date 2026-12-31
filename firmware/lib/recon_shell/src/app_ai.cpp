/**
 * app_ai.cpp - MCP: what an AI client read and did on the Recon over MCP (rb_mcp.cpp). The tile is in
 * MODULES only while MCP is on (SETTINGS > MCP, or the phone app). Here: whether MCP is
 * on, whether irreversible commands are allowed, how many calls there were and over which
 * link, and the latest ones with how long ago and how they went. A held button zooms that
 * list (ui_zoom.h, top in, bottom out): bigger, fewer.
 */
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "rb_mcp.h"
#include "rb_mesh.h"
#include "shell.h"
#include "ui_kit.h"
#include "ui_bar.h"
#include "ui_zoom.h"

static uint32_t s_drawn = 0xFFFFFFFFu;
static ui_zoom_t s_zoom;                   /* the calls' zoom, for the session */
/* A call's row at each zoom level: where what it did starts (its width is what the link and OK/NO leave). */
static const int16_t k_cz[UZ_LEVELS] = { 60, 70, 86 };
static_assert(UZ_LEVELS == 3, "a row layout per zoom level");

static void ago(char *o, size_t n, uint32_t ms)
{
    uint32_t s = (millis() - ms) / 1000;
    if (s < 60) snprintf(o, n, "%lus", (unsigned long)s);
    else if (s < 3600) snprintf(o, n, "%lum", (unsigned long)(s / 60));
    else snprintf(o, n, "%luh", (unsigned long)(s / 3600));
}

/* A call's gist in lines of at most w px at size s, broken between words (a word wider than a line
 * across lines): nothing is cut. The number of lines, at most max. */
static int gist_lines(const char *t, int s, int w, char out[][44], int max)
{
    int n = 0, cpl = (w + s) / (4 * s);              /* characters a line holds */
    if (cpl < 1) cpl = 1;
    while (*t && n < max) {
        while (*t == ' ') ++t;
        int len = (int)strlen(t);
        if (len <= cpl) {
            strlcpy(out[n++], t, 44);
            break;
        }
        int cut = cpl;
        for (int k = cpl; k > 0; --k)
            if (t[k] == ' ') { cut = k; break; }
        snprintf(out[n++], 44, "%.*s", cut, t);
        t += cut;
    }
    return n;
}

static void ai_draw(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    s_drawn = rb_mcp_gen();
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    bool on = rb_mcp_on(), danger = rb_mcp_danger(), loc = rb_mcp_loc();
    ui_header(c, "MCP", NULL, on ? "ON" : "OFF", on ? C_ACCENT : C_DIM);

    /* the state, in three tiles */
    const rb_mcp_call_t *log;
    int n = rb_mcp_calls(&log);
    char total[16];
    snprintf(total, sizeof total, "%lu", (unsigned long)rb_mcp_total());
    /* widths for their words at size 2: IRREVERSIBLE is the widest, CALLS a count */
    const int w0 = 110, w1 = 100, x2 = 4 + w0 + 4 + w1 + 4, y0 = UI_GY0, th = 40;
    ui_tile(c, 4, y0, w0, th, UI_NORMAL, "IRREVERSIBLE", C_DIM, danger ? "ALLOWED" : "BLOCKED", danger ? C_RED : C_ACCENT);
    ui_tile(c, 4 + w0 + 4, y0, w1, th, UI_NORMAL, "LOCATION", C_DIM, loc ? "SHARED" : "OFF", loc ? C_TITLE : C_ACCENT);
    ui_tile(c, x2, y0, LCD_W - 4 - x2, th, UI_NORMAL, "CALLS", C_DIM, total, C_WHITE);

    /* the latest calls, at the list's zoom, down to where the bottom bar starts */
    const int ly = y0 + th + 5, bot = UI_BODY_H - 4;
    const uz_rows_t m = uz_rows(&s_zoom, 2, 14, 1, bot - (ly + 4), false);
    const int lh = m.row_h, s = m.s;
    const int gx = k_cz[m.level];
    if (!n) {
        uc_text_c(c, 4, LCD_W - 8, ly + 10, on ? "NO MCP CALLS YET" : "MCP IS OFF", 2, C_DIM);
        ui_text_box(c, 12, ly + 26, LCD_W - 24, 24, on ? "OVER USB (MCP.md) OR THE PHONE APP" : "SETTINGS > MCP OR THE PHONE APP",
                    2, C_DIM);
        ui_text_box(c, 12, ly + 52, LCD_W - 24, 24, "A CLOUD AI KEEPS WHAT MCP SENDS IT", 2, C_TITLE);
    }
    int y = ly + 4;
    for (int i = 0; i < n; i++) {
        char what[44];
        strlcpy(what, log[i].what, sizeof what);
        for (char *p = what; *p; ++p)
            if (*p >= 'a' && *p <= 'z') *p -= 32;   /* the font is capitals */
        /* the link it came over left of OK/NO, the gist in what is left: in more lines when it is
         * long (zoomed in, several), never cut; a row that no longer fits is left for a smaller zoom */
        const char *link = log[i].src == RBM_SRC_BLE ? "PHONE" : "USB";
        const int okW = shell_text_w("OK", s), linkW = shell_text_w(link, 2);
        const int gw = LCD_W - 12 - okW - 6 - linkW - 6 - gx;
        char lines[6][44];
        int gs = s, nl = gist_lines(what, gs, gw, lines, 6);
        while (nl > 2 && gs > 2) nl = gist_lines(what, --gs, gw, lines, 6);   /* zoomed in, a long one smaller */
        const int pitch = 5 * gs + 3;                 /* the gist's next line, inside its row */
        if (y + lh + (nl - 1) * pitch > bot) break;
        char t[8];
        ago(t, sizeof t, log[i].ms);
        uc_text(c, 12, y, t, s, C_DIM);
        for (int k = 0; k < nl; ++k) uc_text(c, gx, y + 5 * (s - gs) + k * pitch, lines[k], gs, log[i].ok ? C_WHITE : C_RED);
        uc_text_r(c, LCD_W - 12 - okW - 6, y + 5 * s - 10, link, 2, C_DIM);
        uc_text_r(c, LCD_W - 12, y, log[i].ok ? "OK" : "NO", s, log[i].ok ? C_ACCENT : C_RED);
        y += lh + (nl - 1) * pitch;
    }
    ui_push_all();
}

static void ai_enter(void) { ai_draw(); }

static void ai_tick(void)
{
    static uint32_t lastMs;
    if (ui_zoom_poll(&s_zoom, NULL) == UZ_STEP) { ai_draw(); return; }   /* a held button: the calls zoom */
    uint32_t now = millis();
    if (rb_mcp_gen() != s_drawn || now - lastMs > 10000) {   /* a call or a setting, or the ages */
        lastMs = now;
        ai_draw();
    }
}

static bool ai_touch(touch_event_t ev, int x, int y)
{
    (void)x;
    (void)y;
    return ev == TOUCH_HOLD;
}

const App k_app_ai = { "MCP", ai_enter, NULL, ai_tick, ai_touch, NULL };
