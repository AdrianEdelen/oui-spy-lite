// test/host/back_walk: the card as SETTINGS > MAPS > FORMAT CARD and the MAP ask of it (the real sd_fmt.cpp and the
// mount are run by test/host/sd_fmt_card_test.cpp). g_card is what they are told: at rest a 64 GB card of maps and
// logs. `sdfmt yes` starts a format that stands at 37 %, as the walk needs a screen to hold still.
#include <string.h>
#include "sd_fmt.h"
#include "map_tiles.h"

sdfmt_info_t g_card;
int g_card_asked;                        /* how often `sdfmt yes` was said */

static bool s_set;
void card_set(bool in, int on, uint64_t bytes, bool mounted)
{
    s_set = true;
    memset(&g_card, 0, sizeof g_card);
    g_card.known = true;
    g_card.in = in;
    g_card.id = in ? (uint32_t)(bytes >> 9) + (uint32_t)on + 1 : 0;
    g_card.bytes = in ? bytes : 0;
    g_card.mounted = g_card.usedKnown = in && mounted;
    g_card.used = g_card.mounted ? 1234000000ull : 0;
    g_card.on = in ? on : SF_ON_NOTHING;
    g_card.busy = "";
    g_card.last = -1;
}

void sdfmt_info(sdfmt_info_t *o)
{
    if (!s_set) card_set(true, SF_ON_FAT32, 63864569856ull, true);
    *o = g_card;
}
void sdfmt_watch(void) {}
bool sdfmt_open(void) { return false; }
int map_sd_in(void)
{
    sdfmt_info_t f;
    sdfmt_info(&f);
    return f.running || !f.in ? 0 : f.mounted ? 2 : 1;
}

/* the console's lines about it (fake_led.cpp's rbmesh_console_line) */
bool card_line(const char *line)
{
    if (strcmp(line, "sdfmt yes") != 0) return false;
    g_card_asked++;
    if (!g_card.in || g_card.running || g_card.busy[0]) return true;
    g_card.running = true;
    g_card.mounted = g_card.usedKnown = false;
    g_card.pct = 37;
    g_card.left_s = 13;
    return true;
}
