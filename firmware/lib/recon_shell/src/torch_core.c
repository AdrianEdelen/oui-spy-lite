/**
 * torch_core.c - FLASHLIGHT's brightness and when the display tells the C5 (torch_core.h).
 */
#include "torch_core.h"

/* Even lightness from 1 of 255 to 255: CIE L* from 3.5 to 100 in 9 equal steps, as values. */
static const uint8_t k_value[TORCH_LEVELS] = { 1, 5, 11, 23, 40, 64, 96, 138, 191, 255 };

int torch_level_ok(int level) { return level < 1 ? 1 : level > TORCH_LEVELS ? TORCH_LEVELS : level; }

uint8_t torch_value(int level) { return k_value[torch_level_ok(level) - 1]; }

fx_rgb_t torch_colour(int level, bool red)
{
    uint8_t v = torch_value(level);
    fx_rgb_t c = { v, red ? (uint8_t)0 : v, red ? (uint8_t)0 : v };
    return c;
}

static bool lit(fx_rgb_t c) { return c.r || c.g || c.b; }

bool torch_tx_due(torch_tx_t *t, fx_rgb_t want, int img, uint32_t now)
{
    if (img < 0) {                       /* nobody to tell: whoever has the C5 next hears it afresh */
        t->sent = false;
        return false;
    }
    bool has = t->sent && t->img == img;  /* this image heard the display last */
    if (!lit(want)) {
        /* out: black once, to the image that has it lit; any other lets it lapse (or never had it) */
        bool tell = has && lit(t->rgb);
        t->sent = true;
        t->img = img;
        t->rgb = want;
        if (tell) t->ms = now;
        return tell;
    }
    if (has && fx_rgb_eq(t->rgb, want) && now - t->ms < TORCH_RESEND_MS) return false;
    t->sent = true;
    t->img = img;
    t->rgb = want;
    t->ms = now;
    return true;
}
