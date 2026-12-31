/*
 * scan_pend.c - the scan responses an active BLE scan still waits for. See scan_pend.h.
 */
#include "scan_pend.h"

#include <string.h>

void sp_reset(sp_tab_t *t, uint32_t gen)
{
    memset(t->w, 0, sizeof t->w);
    t->gen = gen;
}

static int find(const sp_tab_t *t, const uint8_t addr[6])
{
    for (int i = 0; i < SP_N; i++)
        if (t->w[i].at && !memcmp(t->w[i].addr, addr, 6)) return i;
    return -1;
}

/* The wait that began longest ago (-1: none); ages wrap with the clock. */
static int oldest(const sp_tab_t *t, uint32_t now, uint32_t minAge)
{
    int o = -1;
    uint32_t oa = 0;
    for (int i = 0; i < SP_N; i++) {
        if (!t->w[i].at) continue;
        uint32_t a = now - t->w[i].at;
        if (a > 0x7FFFFFFFu) a = 0;              /* begun after now was read: just begun */
        if (a < minAge) continue;
        if (o < 0 || a > oa) {
            o = i;
            oa = a;
        }
    }
    return o;
}

int sp_report(sp_tab_t *t, const uint8_t addr[6], uint8_t type, uint8_t evt, int8_t rssi, int passive,
              uint32_t now, sp_wait_t *ended)
{
    int i = find(t, addr);
    if (evt == SP_SCAN_RSP) {
        if (i >= 0) t->w[i].at = 0;              /* answered: NimBLE reported it */
        return 0;
    }
    if (i >= 0) {
        t->w[i].rssi = rssi;
        t->w[i].type = type;
        return 0;
    }
    if (passive || (evt != SP_ADV_IND && evt != SP_ADV_SCAN_IND)) return 0;

    int slot = -1;
    for (int k = 0; k < SP_N && slot < 0; k++)
        if (!t->w[k].at) slot = k;
    int full = slot < 0;
    if (full) {
        slot = oldest(t, now, 0);
        *ended = t->w[slot];
        t->nEnded++;
        t->nFull++;
    }
    sp_wait_t *w = &t->w[slot];
    memcpy(w->addr, addr, 6);
    w->type = type;
    w->rssi = rssi;
    w->at = now ? now : 1;
    return full;
}

int sp_due(sp_tab_t *t, uint32_t now, uint32_t wait, sp_wait_t *ended)
{
    int o = oldest(t, now, wait);
    if (o < 0) return 0;
    *ended = t->w[o];
    t->w[o].at = 0;
    t->nEnded++;
    return 1;
}

int sp_count(const sp_tab_t *t)
{
    int n = 0;
    for (int i = 0; i < SP_N; i++) n += t->w[i].at != 0;
    return n;
}
