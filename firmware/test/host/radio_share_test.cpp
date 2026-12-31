/* radio_share_test.cpp - who has the S3's radio (lib/oui_mesh/src/radio_share.h, rb_mesh.cpp's
 * arbiter), a board's loop on the host: 20 ms passes, a capture hopping as hl_sniff.cpp does.
 *
 *   tap       a board with no capture, the mesh's own signal tap holding promiscuous mode: on the
 *             mesh's channel all the time. Taken for a capture (the arbiter until 2026-11-29), with
 *             the channel the radio had before the mesh started (1), it was there 15 % of the time.
 *   capture   FOXHUNTER looking on every channel (13 channels, 200 ms each): the mesh visits 180 ms
 *             every second, hears its own hop's turn, and the capture gets the rest
 *   stops     a capture stops on its last hop: the radio is back on the mesh's channel the next
 *             pass, its channel forgotten (a later tap is no capture of it)
 *   urgent    urgent work holds a visit, 10 s at most; TALK as long as it talks; a capture's hop
 *             during a visit waits for its end
 */
#include <stdio.h>
#include <string.h>

#include "../../lib/oui_mesh/src/radio_share.h"

static int g_pass, g_fail;
#define CHECK(c, ...)                                                                                                                      \
    do {                                                                                                                                   \
        if (c) {                                                                                                                           \
            g_pass++;                                                                                                                      \
        } else {                                                                                                                           \
            g_fail++;                                                                                                                      \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                                    \
            printf(__VA_ARGS__);                                                                                                           \
            printf("\n");                                                                                                                  \
        }                                                                                                                                  \
    } while (0)

#define MESH_CH 4
#define PASS_MS 20u

/* A board: the radio's channel, whether the mesh knows it parked, the arbiter's state. */
struct Board {
    rs_state_t rs = { 1, false, 0, 0 };   /* (1: the channel before the mesh started, as at boot) */
    uint8_t ch = MESH_CH;
    bool parked = true;
    uint32_t now = 1000;
    uint32_t onMesh = 0, total = 0;       /* ms on the mesh's channel, ms in all */

    /* rb_wifi_set_channel: a capture's hop */
    void hop(uint8_t c)
    {
        if (!rs_mode_channel(&rs, c)) return;   /* kept for the visit's end */
        ch = c;
        parked = c == MESH_CH;
    }
    /* one pass of arbiterTick */
    void tick(bool capture, bool urgent = false, bool talking = false)
    {
        switch (rs_tick(&rs, capture, parked, MESH_CH, urgent, talking, now)) {
            case RS_TO_MESH:
                ch = MESH_CH;
                parked = true;
                break;
            case RS_TO_MODE:
                ch = rs.modeCh;
                parked = ch == MESH_CH;
                break;
            default:
                break;
        }
    }
    void step()
    {
        if (ch == MESH_CH) onMesh += PASS_MS;
        total += PASS_MS;
        now += PASS_MS;
    }
    int pct() const { return total ? (int)(onMesh * 100 / total) : 0; }
};

/* hl_sniff.cpp's hop over channels 1..13, 200 ms each, through rb_wifi_set_channel */
struct Hopper {
    uint8_t ch = 0;
    uint32_t at = 0;
    void tick(Board &b)
    {
        if (ch && b.now - at < 200) return;
        at = b.now;
        ch = (uint8_t)(ch % 13 + 1);
        b.hop(ch);
    }
};

static void s_tap(void)
{
    Board b;
    for (int i = 0; i < 3000; ++i) {   /* 60 s */
        b.tick(false);                 /* promiscuous mode is the mesh's tap's: no capture */
        b.step();
    }
    CHECK(b.pct() == 100, "no capture, the tap on: on the mesh's channel all the time (%d %%)", b.pct());
    CHECK(b.rs.modeCh == MESH_CH && !b.rs.visiting, "and no capture's channel kept (%u)", b.rs.modeCh);

    /* the arbiter before: promiscuous mode on (the tap) taken for a capture on channel 1 */
    Board old;
    for (int i = 0; i < 3000; ++i) {
        old.tick(true);
        old.step();
    }
    CHECK(old.pct() >= 13 && old.pct() <= 17, "the tap taken for a capture: on the mesh's channel %d %% of the time", old.pct());
    printf("tap: no capture %d %% on the mesh's channel; the tap taken for a capture on channel 1, %d %%\n", b.pct(), old.pct());
}

static void s_capture(void)
{
    Board b;
    Hopper h;
    uint32_t longestAway = 0, away = 0, visits = 0;
    bool was = true;
    for (int i = 0; i < 3000; ++i) {
        h.tick(b);
        b.tick(true);
        if (b.ch == MESH_CH && !was) visits++;
        away = b.ch == MESH_CH ? 0 : away + PASS_MS;
        if (away > longestAway) longestAway = away;
        was = b.ch == MESH_CH;
        b.step();
    }
    CHECK(b.pct() >= 15 && b.pct() <= 30, "a capture hopping 13 channels: the mesh's channel %d %% of the time", b.pct());
    CHECK(longestAway <= RS_EVERY_MS + PASS_MS, "never away longer than a visit's gap (%u ms)", longestAway);
    CHECK(visits >= 50, "a visit about every second (%u in 60 s)", visits);
    printf("capture: the mesh's channel %d %% of the time, away %u ms at most, %u visits a minute\n", b.pct(), longestAway, visits);
}

static void s_stops(void)
{
    Board b;
    Hopper h;
    for (int i = 0; i < 500; ++i) {
        h.tick(b);
        b.tick(true);
        b.step();
    }
    /* stopped on a hop off the mesh's channel (wait for one) */
    while (b.ch == MESH_CH || b.rs.visiting) {
        h.tick(b);
        b.tick(true);
        b.step();
    }
    uint8_t last = b.ch;
    CHECK(last != MESH_CH && !b.parked, "the capture's last hop: channel %u", last);
    b.tick(false);   /* promiscuous mode off: the capture let go */
    CHECK(b.ch == MESH_CH && b.parked, "the next pass: back on the mesh's channel (%u)", b.ch);
    CHECK(b.rs.modeCh == MESH_CH, "the capture's channel forgotten (%u)", b.rs.modeCh);
    for (int i = 0; i < 1000; ++i) {
        b.tick(false);   /* the tap takes promiscuous mode again: no capture */
        b.step();
    }
    CHECK(b.ch == MESH_CH && b.pct() >= 0, "and it stays there");
    /* a new capture asks for its channel: the visits again */
    Board c;
    c.hop(9);
    CHECK(c.ch == 9 && !c.parked, "a capture asks for 9: there");
    int on = 0;
    for (int i = 0; i < 500; ++i) {
        c.tick(true);
        if (c.ch == MESH_CH) on++;
        c.step();
    }
    CHECK(on > 0 && on < 150, "and the mesh visits (%d of 500 passes)", on);
}

static void s_urgent(void)
{
    Board b;
    b.hop(9);
    b.tick(true);   /* the first visit at once */
    CHECK(b.ch == MESH_CH && b.rs.visiting, "a visit");
    uint32_t t0 = b.now;
    while (b.ch == MESH_CH && b.now - t0 < 30000) {
        b.tick(true, true);
        b.step();
    }
    CHECK(b.now - t0 >= RS_URGENT_CAP_MS && b.now - t0 <= RS_URGENT_CAP_MS + 2 * PASS_MS, "urgent: held %u ms (10 s at most)", b.now - t0);
    /* TALK talking: held past the cap */
    Board t;
    t.hop(9);
    t.tick(true);
    t0 = t.now;
    while (t.ch == MESH_CH && t.now - t0 < 30000) {
        t.tick(true, true, true);
        t.step();
    }
    CHECK(t.now - t0 >= 30000, "TALK talking: held while it talks (%u ms)", t.now - t0);
    /* a hop during a visit waits for its end */
    Board v;
    v.hop(9);
    v.tick(true);
    v.hop(11);
    CHECK(v.ch == MESH_CH && v.rs.modeCh == 11, "a hop during a visit: kept (%u)", v.rs.modeCh);
    for (int i = 0; i < 12; ++i) {
        v.tick(true);
        v.step();
    }
    CHECK(v.ch == 11 && !v.parked, "applied when the visit ends (%u)", v.ch);
    /* the capture on our channel: no visits needed, parked */
    Board m;
    m.hop(MESH_CH);
    for (int i = 0; i < 200; ++i) {
        m.tick(true);
        m.step();
    }
    CHECK(m.pct() == 100 && m.parked, "a capture on the mesh's channel: there all the time");
}

int main(void)
{
    s_tap();
    s_capture();
    s_stops();
    s_urgent();
    printf("%d checks, %d failed\n", g_pass + g_fail, g_fail);
    return g_fail ? 1 : 0;
}
