/* bridge_core_test.cpp - the mesh detect's Meshtastic side (lib/oui_mesh/src/bridge_core.c):
 *
 *   b64       every length 0..144 there and back; padding, a bad character, a cut line refused
 *   lines     E, R and S lines read back exactly as written, never over 200 bytes, as many records
 *             as fit; the dashboard's B lines (mtastic.py) read; a cut or garbled line gives nothing
 *   echo      what came over LoRa never goes back (det, drone, sensor), for BC_HEARD_MS; a desc
 *             "LORA ..." never goes at all
 *   again     a device's update not resent within BC_DET_AGAIN_MS, a new sighting always; one waiting
 *             merged (stays new); a sensor's readings once a minute unless they changed
 *   pace      one message a gap at most; drones first, then new detections, then sensors, then updates;
 *             a full queue drops updates before new ones
 *   in        several bridges on one ESP-NOW mesh hear one LoRa line: one puts it in, the others
 *             drop theirs when they hear it there; stale ones go
 *   two meshes  a simulation: mesh A (a bridge, a Sky Spy node, a radar), LoRa, mesh B (two bridges
 *             and a Recon). Everything A's mesh makes reaches B's Recon once, under the node that
 *             made it; nothing comes back over LoRa; LoRa never carries more than one message a gap
 *             per bridge; with a lossy LoRa the rest still gets there.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <set>
#include <string>
#include <vector>

extern "C" {
#include "../../lib/oui_mesh/src/bridge_core.h"
}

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

static uint32_t rng = 2463534242u;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }   /* xorshift32 */

static bc_det_t mkdet(int i, int node, bool isNew, const char *desc = "AXON BODY CAM")
{
    bc_det_t d;
    memset(&d, 0, sizeof d);
    uint8_t mac[6] = { 0x00, 0x25, 0xDF, (uint8_t)(i >> 8), (uint8_t)i, 0x42 };
    memcpy(d.mac, mac, 6);
    d.node[0] = 0xA0; d.node[1] = (uint8_t)node; d.node[2] = 0x01;
    d.rssi = (int8_t)(-40 - (i % 50));
    d.flags = (isNew ? BC_F_NEW : 0) | ((i & 1) ? BC_F_WIFI : 0);
    d.type = (uint8_t)(i % 13);
    snprintf(d.desc, sizeof d.desc, "%s", desc);
    return d;
}

static bc_drone_t mkdrone(int i, int node, int step = 0)
{
    bc_drone_t d;
    memset(&d, 0, sizeof d);
    uint8_t mac[6] = { 0x60, 0x60, 0x1F, 0x00, (uint8_t)(i >> 8), (uint8_t)i };
    memcpy(d.mac, mac, 6);
    d.node[0] = 0xB0; d.node[1] = (uint8_t)node; d.node[2] = 0x02;
    d.rssi = -70;
    d.lat = 407128000 + step * 100;
    d.lon = -740060000 - step * 50;
    d.plat = 407120000;
    d.plon = -740050000;
    d.alt = 120;
    d.height = 85;
    d.speed = 1234;
    d.dir = 2715;
    snprintf(d.id, sizeof d.id, "1581F5FKD2294%05d", i);
    return d;
}

static bool detEq(const bc_det_t &a, const bc_det_t &b)
{
    return !memcmp(a.mac, b.mac, 6) && !memcmp(a.node, b.node, 3) && a.rssi == b.rssi && a.flags == b.flags &&
           a.type == b.type && !strcmp(a.desc, b.desc);
}
static bool droneEq(const bc_drone_t &a, const bc_drone_t &b)
{
    return !memcmp(a.mac, b.mac, 6) && !memcmp(a.node, b.node, 3) && a.rssi == b.rssi && a.lat == b.lat && a.lon == b.lon &&
           a.plat == b.plat && a.plon == b.plon && a.alt == b.alt && a.height == b.height && a.speed == b.speed &&
           a.dir == b.dir && !strcmp(a.id, b.id);
}

struct Got {
    std::vector<bc_det_t> dets;
    std::vector<bc_drone_t> drones;
    std::vector<bc_sense_t> senses;
};
static void gDet(void *c, const bc_det_t *d) { ((Got *)c)->dets.push_back(*d); }
static void gDrone(void *c, const bc_drone_t *d) { ((Got *)c)->drones.push_back(*d); }
static void gSense(void *c, const bc_sense_t *s) { ((Got *)c)->senses.push_back(*s); }
static int parse(const char *line, Got &g)
{
    bc_sink_t s = { gDet, gDrone, gSense, &g };
    return bc_parse(line, strlen(line), &s);
}

/* ------------------------------------------------------------------ b64 */
static void t_b64()
{
    uint8_t in[200], back[200];
    char enc[300];
    for (int n = 0; n <= 144; n++) {
        for (int i = 0; i < n; i++) in[i] = (uint8_t)rnd();
        size_t el = bc_b64(enc, in, (size_t)n);
        CHECK(el == (size_t)(4 * ((n + 2) / 3)), "b64 length %d -> %zu", n, el);
        int dl = bc_unb64(back, sizeof back, enc, el);
        CHECK(dl == n && !memcmp(in, back, (size_t)n), "b64 round trip %d", n);
        if (el >= 4) {
            CHECK(bc_unb64(back, sizeof back, enc, el - 1) < 0, "a cut b64 (%d) refused", n);
            char bad[300];
            memcpy(bad, enc, el);
            bad[el / 2] = '*';
            CHECK(bc_unb64(back, sizeof back, bad, el) < 0, "a bad character refused (%d)", n);
        }
    }
    CHECK(bc_unb64(back, sizeof back, "QQ==QUFB", 8) < 0, "padding in the middle refused");
    CHECK(bc_unb64(back, 2, "QUFB", 4) < 0, "more than cap refused");
}

/* ------------------------------------------------------------------ lines */
static void t_lines()
{
    char line[BC_TEXT_MAX + 1];
    /* detections: as many as fit, read back exactly */
    std::vector<bc_det_t> dets;
    for (int i = 0; i < 20; i++) dets.push_back(mkdet(i, 3, i % 3 != 0, i % 4 ? "AXON BODY CAM" : "FLOCK SAFETY CAMERA X"));
    int sent = 0, lines = 0;
    while (sent < (int)dets.size()) {
        int k = bc_line_dets(line, sizeof line, &dets[sent], (int)dets.size() - sent);
        CHECK(k > 0, "a det line");
        if (k <= 0) break;
        CHECK(strlen(line) <= BC_TEXT_MAX, "det line %zu bytes", strlen(line));
        CHECK(!strncmp(line, "OSM2 E", 6), "E line");
        Got g;
        CHECK(parse(line, g) == k, "E parse count");
        for (int j = 0; j < k && j < (int)g.dets.size(); j++) {
            bc_det_t want = dets[sent + j];
            want.desc[BC_DESC_MAX] = 0;
            CHECK(detEq(g.dets[j], want), "det %d back", sent + j);
        }
        sent += k;
        lines++;
    }
    CHECK(lines >= 2 && lines <= 5, "20 detections in %d lines", lines);
    /* "ShortName: " stays outside: the C6L's line is split before (gu_mesh_split) */
    Got g0;
    CHECK(parse("hello there", g0) == 0, "a plain text is no bridge line");
    CHECK(parse("OSM1 P AD5484 1 2 3", g0) == 0, "OSM1 is no bridge line");
    CHECK(parse("OSM2 Zabcd", g0) == 0, "an unknown kind is no bridge line");

    /* drones */
    std::vector<bc_drone_t> dr;
    for (int i = 0; i < 7; i++) dr.push_back(mkdrone(i, 5, i));
    int k = bc_line_drones(line, sizeof line, dr.data(), (int)dr.size());
    CHECK(k == 2 || k == 3, "drones a line: %d", k);
    CHECK(strlen(line) <= BC_TEXT_MAX, "drone line %zu bytes", strlen(line));
    Got g;
    CHECK(parse(line, g) == k, "R parse");
    for (int j = 0; j < k && j < (int)g.drones.size(); j++) CHECK(droneEq(g.drones[j], dr[j]), "drone %d back", j);
    /* negative coordinates and heights cross */
    bc_drone_t s = mkdrone(9, 1);
    s.lat = -337000000; s.lon = 1512000000; s.alt = -12; s.height = -3;
    Got gs;
    bc_line_drones(line, sizeof line, &s, 1);
    CHECK(parse(line, gs) == 1 && droneEq(gs.drones[0], s), "south and east, below the ground");

    /* sensors */
    bc_sense_t se;
    memset(&se, 0, sizeof se);
    se.node[0] = 0x19; se.node[1] = 0xB0; se.node[2] = 0x38;
    se.seq = 4321; se.ev = 1;
    snprintf(se.text, sizeof se.text, "\"kind\":\"radar\",\"pres\":1,\"hr\":71.5,\"br\":14.2,\"dist\":0.84,\"n\":1");
    int sl = bc_line_sense(line, sizeof line, &se);
    CHECK(sl > 0 && !strncmp(line, "OSM2 S 19B038 4321 1 ", 21), "S line: %s", line);
    Got g2;
    CHECK(parse(line, g2) == 1 && g2.senses.size() == 1, "S parse");
    if (g2.senses.size()) {
        CHECK(!memcmp(g2.senses[0].node, se.node, 3) && g2.senses[0].seq == 4321 && g2.senses[0].ev == 1 &&
                  !strcmp(g2.senses[0].text, se.text), "S back");
    }
    bc_sense_t big = se;
    memset(big.text, 'x', BC_SENSE_MAX);
    big.text[BC_SENSE_MAX] = 0;
    sl = bc_line_sense(line, sizeof line, &big);
    CHECK(sl > 0 && sl <= (int)BC_TEXT_MAX, "the longest S line fits: %d", sl);
    bc_sense_t ctl = se;
    ctl.text[3] = '\n';
    CHECK(bc_line_sense(line, sizeof line, &ctl) == 0, "a control character never goes");

    /* the dashboard's B lines: 12 bytes each */
    uint8_t raw[24] = { 0x00, 0x25, 0xDF, 1, 2, 3, 0xAD, 0x54, 0x84, (uint8_t)-61, 3, 9,
                        0x11, 0x22, 0x33, 4, 5, 6, 0x4B, 0x4C, 0xFC, (uint8_t)-80, 0, 200 };
    char b[80] = "OSM2 B";
    bc_b64(b + 6, raw, 24);
    Got gb;
    CHECK(parse(b, gb) == 2 && gb.dets.size() == 2, "B parse");
    if (gb.dets.size() == 2) {
        CHECK(gb.dets[0].rssi == -61 && gb.dets[0].flags == 3 && gb.dets[0].node[0] == 0xAD && gb.dets[1].flags == 0,
              "B fields");
    }

    /* broken: cut anywhere, a garbled length: nothing given */
    k = bc_line_dets(line, sizeof line, dets.data(), 6);
    size_t L = strlen(line);
    for (size_t cut = 7; cut < L; cut++) {
        char c[BC_TEXT_MAX + 1];
        memcpy(c, line, cut);
        c[cut] = 0;
        Got gc;
        int r = parse(c, gc);
        CHECK(r <= 0 || (int)gc.dets.size() == r, "cut at %zu: %d records, %zu given", cut, r, gc.dets.size());
        if (r > 0) {
            /* a cut on a record's edge that still decodes is a shorter, whole line: every record one sent */
            for (int j = 0; j < r; j++) CHECK(detEq(gc.dets[j], dets[j]), "cut %zu: record %d whole", cut, j);
        }
    }
    uint8_t rr[13 + 5];
    bc_det_t d0 = mkdet(1, 1, true, "ABCDE");
    memcpy(rr, d0.mac, 6); memcpy(rr + 6, d0.node, 3); rr[9] = 0; rr[10] = 2; rr[11] = 1; rr[12] = 50;   /* says 50 bytes of desc */
    memcpy(rr + 13, "ABCDE", 5);
    char gl[80] = "OSM2 E";
    bc_b64(gl + 6, rr, sizeof rr);
    Got gg;
    CHECK(parse(gl, gg) == -1 && gg.dets.empty(), "a desc length past the line: refused whole");
    Got gse;
    CHECK(parse("OSM2 S 19B03 1 0 x", gse) < 0 && gse.senses.empty(), "a short node id refused");
    CHECK(parse("OSM2 S 19B038 99999999 0 x", gse) < 0, "a seq past 16 bits refused");
    CHECK(parse("OSM2 S 19B038 1 2 x", gse) < 0, "ev 2 refused");
}

/* ------------------------------------------------------------------ out side */
static void t_echo_again_pace()
{
    bc_out_t o;
    bc_init(&o, 1000);
    CHECK(o.gap == BC_GAP_MIN_MS, "gap held to %u", BC_GAP_MIN_MS);
    bc_init(&o, BC_GAP_MS);
    uint32_t now = 1000;
    bc_det_t d = mkdet(1, 1, true);
    bc_heard_det(&o, d.node, d.mac, now);
    CHECK(!bc_offer_det(&o, &d, now + 5000), "a detection heard over LoRa is not sent back");
    CHECK(bc_offer_det(&o, &d, now + BC_HEARD_MS + 1), "...after BC_HEARD_MS it may go");
    bc_init(&o, BC_GAP_MS);
    bc_det_t lo = mkdet(2, 1, true);
    bc_lora_desc(lo.desc, sizeof lo.desc, lo.node, "AXON");
    CHECK(bc_desc_from_lora(lo.desc) && !bc_offer_det(&o, &lo, now), "a LORA desc never goes: %s", lo.desc);
    bc_drone_t dr = mkdrone(1, 1);
    bc_heard_drone(&o, dr.mac, now);
    bc_drone_t other = dr;
    other.node[1] = 9;   /* another node of this mesh hears it too: still LoRa's */
    CHECK(!bc_offer_drone(&o, &other, now + 1000), "a drone heard over LoRa is not sent back, whoever reports it");
    bc_sense_t se;
    memset(&se, 0, sizeof se);
    se.node[0] = 1;
    strcpy(se.text, "\"kind\":\"radar\",\"pres\":0");
    bc_heard_sense(&o, se.node, now);
    CHECK(!bc_offer_sense(&o, &se, now + 1000), "a sensor heard over LoRa is not sent back");

    /* again */
    bc_init(&o, BC_GAP_MS);
    char line[BC_TEXT_MAX + 1];
    now = 100000;
    bc_det_t a = mkdet(7, 2, true);
    CHECK(bc_offer_det(&o, &a, now), "a new one");
    bc_det_t au = a;
    au.flags &= (uint8_t)~BC_F_NEW;
    au.rssi = -33;
    CHECK(bc_offer_det(&o, &au, now + 10) && bc_waiting(&o) == 1, "its update merges into the one waiting");
    CHECK(o.det[0].flags & BC_F_NEW, "...which stays new");
    CHECK(o.det[0].rssi == -33, "...with the newest signal");
    CHECK(bc_next(&o, line, sizeof line, now + 20) > 0, "sent");
    CHECK(!bc_offer_det(&o, &au, now + 5000), "an update 5 s later: not again");
    CHECK(bc_offer_det(&o, &a, now + 5000), "new again: goes");
    bc_next(&o, line, sizeof line, now + 20 + BC_GAP_MS);
    CHECK(bc_offer_det(&o, &au, now + 20 + BC_GAP_MS + BC_DET_AGAIN_MS + 1), "an update after a minute: goes");

    bc_init(&o, BC_GAP_MS);
    se.ev = 0;
    CHECK(bc_offer_sense(&o, &se, now), "a sensor's readings");
    CHECK(bc_next(&o, line, sizeof line, now) > 0 && !strncmp(line, "OSM2 S ", 7), "go as an S line");
    CHECK(!bc_offer_sense(&o, &se, now + 20000), "the same sensor 20 s later, nothing changed: not again");
    se.ev = 1;
    CHECK(bc_offer_sense(&o, &se, now + 20000), "...something changed: goes");

    /* pace and order */
    bc_init(&o, BC_GAP_MS);
    now = 500000;
    for (int i = 0; i < 6; i++) { bc_det_t u = mkdet(100 + i, 4, false); bc_offer_det(&o, &u, now); }
    se.ev = 0;
    se.node[0] = 0x77;
    bc_offer_sense(&o, &se, now);
    for (int i = 0; i < 3; i++) { bc_det_t n = mkdet(200 + i, 4, true); bc_offer_det(&o, &n, now); }
    bc_drone_t d1 = mkdrone(1, 4, 0), d1b = mkdrone(1, 4, 5);
    bc_offer_drone(&o, &d1, now);
    bc_offer_drone(&o, &d1b, now + 1);
    CHECK(o.ndrone == 1, "a drone's newer fix replaces the one waiting");
    std::vector<char> order;
    uint32_t t = now, last = 0;
    int msgs = 0;
    bool spaced = true;
    while (bc_waiting(&o) && t < now + 600000) {
        int n = bc_next(&o, line, sizeof line, t);
        if (n > 0) {
            if (msgs && t - last < BC_GAP_MS) spaced = false;
            last = t;
            msgs++;
            order.push_back(line[5]);
            if (line[5] == 'R') {
                Got g;
                parse(line, g);
                CHECK(g.drones.size() == 1 && g.drones[0].lat == d1b.lat, "the newest fix went");
            }
            if (msgs == 2) {
                Got g;
                parse(line, g);
                bool allNew = true;
                for (auto &x : g.dets) allNew = allNew && (x.flags & BC_F_NEW);
                CHECK(allNew && g.dets.size() == 3, "the second message: the three new ones alone");
            }
        }
        t += 250;
    }
    CHECK(spaced, "one message a gap at most");
    bool rest = order.size() >= 4;
    for (size_t i = 3; i < order.size(); i++) rest = rest && order[i] == 'E';
    CHECK(rest && order[0] == 'R' && order[1] == 'E' && order[2] == 'S',
          "drones, new, sensor, updates: %.*s", (int)order.size(), order.data());

    /* full: updates go first */
    bc_init(&o, BC_GAP_MS);
    for (int i = 0; i < BC_DETS; i++) { bc_det_t u = mkdet(300 + i, 5, i >= 4); bc_offer_det(&o, &u, now); }
    for (int i = 0; i < 4; i++) { bc_det_t n = mkdet(400 + i, 5, true); CHECK(bc_offer_det(&o, &n, now), "new into a full queue"); }
    int news = 0;
    for (int i = 0; i < o.ndet; i++) news += (o.det[i].flags & BC_F_NEW) != 0;
    CHECK(o.ndet == BC_DETS && news == BC_DETS, "the four updates made room: %d new of %d", news, o.ndet);
    bc_det_t u = mkdet(999, 5, false);
    CHECK(!bc_offer_det(&o, &u, now), "an update into a queue full of new ones: dropped");
}

/* ------------------------------------------------------------------ in side */
static void t_in()
{
    bc_in_t a, b;
    bc_in_init(&a);
    bc_in_init(&b);
    bc_det_t d = mkdet(5, 1, true);
    bc_in_det(&a, &d, 1000, 200);
    bc_in_det(&b, &d, 1000, 900);
    bc_in_item_t it;
    CHECK(bc_in_next(&a, &it, 1100) == 0, "not before its time");
    CHECK(bc_in_next(&a, &it, 1200) == 1 && detEq(it.r.det, d), "a's goes at 200 ms");
    bc_in_seen_det(&b, d.node, d.mac);   /* b hears a's on the ESP-NOW mesh */
    CHECK(bc_in_next(&b, &it, 2000) == 0 && b.nCancelled == 1, "b drops its own");
    bc_drone_t dr = mkdrone(3, 1);
    bc_in_drone(&a, &dr, 3000, 0);
    bc_drone_t dr2 = mkdrone(3, 1, 9);
    bc_in_drone(&a, &dr2, 3000, 0);
    CHECK(bc_in_waiting(&a) == 1, "one drone waits, its newest fix");
    CHECK(bc_in_next(&a, &it, 3000) == 2 && it.r.drone.lat == dr2.lat, "the newest fix goes in");
    bc_sense_t s1 = { { 1, 2, 3 }, 1, 0, "\"a\":1" };
    bc_in_sense(&a, &s1, 4000, 5000);
    CHECK(bc_in_next(&a, &it, 4000 + BC_IN_JITTER_MS) == 3, "jitter held to BC_IN_JITTER_MS");
    bc_in_det(&a, &d, 5000, 100);
    CHECK(bc_in_next(&a, &it, 5000 + BC_IN_STALE_MS + 1) == 0 && a.nStale == 1, "a stale one goes");
    for (int i = 0; i < BC_IN_MAX + 5; i++) { bc_det_t x = mkdet(600 + i, 1, true); bc_in_det(&a, &x, 6000 + (uint32_t)i, 100); }
    CHECK(bc_in_waiting(&a) == BC_IN_MAX && a.nFull == 5, "full: the oldest make room");
}

/* ------------------------------------------------------------------ two meshes */
/* Mesh A: bridge A, a Sky Spy node, a radar. LoRa. Mesh B: bridges B1, B2 (both with LoRa) and a
 * Recon. A tick is 50 ms. The ESP-NOW meshes deliver a frame to every board on them in one tick (the
 * flood's own duplicate cache is mesh.cpp's: each board here takes each frame once). */
struct Frame { int kind; bc_det_t det; bc_drone_t drone; bc_sense_t sense; int from; uint8_t origin[3]; };

struct Bridge {
    int id, mesh;
    bc_out_t out;
    bc_in_t in;
    uint32_t sentLines = 0;
};

struct World {
    std::vector<Bridge> br;
    std::vector<Frame> espnow[2];        /* this tick's frames on each mesh */
    std::vector<std::pair<int, std::string>> lora;   /* this tick's LoRa lines, by who sent them */
    std::map<std::string, int> reconGot; /* what mesh B's Recon heard: a key -> how many times */
    int loss = 0;                        /* LoRa loss, percent */
    uint32_t loraLines = 0, loraEcho = 0;
};

static std::string kdet(const bc_det_t &d)
{
    char k[64];
    snprintf(k, sizeof k, "D%02X%02X%02X-%02X%02X%02X%02X%02X%02X", d.node[0], d.node[1], d.node[2], d.mac[0], d.mac[1],
             d.mac[2], d.mac[3], d.mac[4], d.mac[5]);
    return k;
}

static void two_meshes(int loss, int nDets, int nDrones, int &delivered, int &dupes, uint32_t &lines, bool &spaced)
{
    World w;
    w.loss = loss;
    for (int i = 0; i < 3; i++) {
        Bridge b;
        b.id = i;
        b.mesh = i == 0 ? 0 : 1;
        bc_init(&b.out, BC_GAP_MS);
        bc_in_init(&b.in);
        w.br.push_back(b);
    }
    std::set<std::string> wanted;
    std::map<int, uint32_t> lastTx;
    spaced = true;
    uint32_t now = 1000;
    for (int tick = 0; tick < 40000; tick++, now += 50) {
        /* mesh A makes things for the first 60 s: detections (new, then updates), drones moving, a radar */
        if (tick < 1200) {
            if (tick % 40 == 0 && tick / 40 < nDets) {
                Frame f = {};
                f.kind = 1;
                f.det = mkdet(tick / 40, 0x11, true);
                f.from = -1;
                memcpy(f.origin, f.det.node, 3);
                w.espnow[0].push_back(f);
                wanted.insert(kdet(f.det));
            }
            if (tick % 20 == 5) {
                for (int i = 0; i < nDrones; i++) {
                    Frame f = {};
                    f.kind = 2;
                    f.drone = mkdrone(i, 0x22, tick);
                    f.from = -1;
                    memcpy(f.origin, f.drone.node, 3);
                    w.espnow[0].push_back(f);
                }
            }
        }
        /* the radar keeps reading (every 5 s) for the whole run, as a sensor node does */
        {
            if (tick % 100 == 7) {
                Frame f = {};
                f.kind = 3;
                f.sense.node[0] = 0x33;
                f.sense.seq = (uint16_t)tick;
                f.sense.ev = tick == 7;
                strcpy(f.sense.text, "\"kind\":\"radar\",\"pres\":1");
                f.from = -1;
                memcpy(f.origin, f.sense.node, 3);
                w.espnow[0].push_back(f);
            }
        }
        /* every board hears its mesh's frames */
        for (int m = 0; m < 2; m++) {
            for (auto &f : w.espnow[m]) {
                if (m == 1) {
                    if (f.kind == 1) w.reconGot[kdet(f.det)]++;
                    if (f.kind == 2) w.reconGot[std::string("R") + std::to_string(f.drone.mac[5])]++;
                    if (f.kind == 3) w.reconGot["S"]++;
                }
                for (auto &b : w.br) {
                    if (b.mesh != m || f.from == b.id) continue;
                    if (f.kind == 1) {
                        bc_in_seen_det(&b.in, f.det.node, f.det.mac);
                        bc_offer_det(&b.out, &f.det, now);
                    } else if (f.kind == 2) {
                        bc_in_seen_drone(&b.in, f.drone.mac);
                        if (!bc_from_other_bridge(f.origin, f.drone.node)) bc_offer_drone(&b.out, &f.drone, now);
                    } else {
                        bc_in_seen_sense(&b.in, f.sense.node);
                        if (!bc_from_other_bridge(f.origin, f.sense.node)) bc_offer_sense(&b.out, &f.sense, now);
                    }
                }
            }
            w.espnow[m].clear();
        }
        /* LoRa: every bridge hears every line (a lossy channel loses some for some) */
        for (auto &sl : w.lora) {
            const std::string &line = sl.second;
            for (auto &b : w.br) {
                if (b.id == sl.first) continue;   /* a Meshtastic radio does not hand its own text back */
                if ((int)(rnd() % 100) < w.loss) continue;
                struct Ctx { Bridge *b; uint32_t now; } c = { &b, now };
                bc_sink_t s = {
                    [](void *x, const bc_det_t *d) {
                        Ctx *c = (Ctx *)x;
                        bc_heard_det(&c->b->out, d->node, d->mac, c->now);
                        bc_in_det(&c->b->in, d, c->now, rnd() % BC_IN_JITTER_MS);
                    },
                    [](void *x, const bc_drone_t *d) {
                        Ctx *c = (Ctx *)x;
                        bc_heard_drone(&c->b->out, d->mac, c->now);
                        bc_in_drone(&c->b->in, d, c->now, rnd() % BC_IN_JITTER_MS);
                    },
                    [](void *x, const bc_sense_t *se) {
                        Ctx *c = (Ctx *)x;
                        bc_heard_sense(&c->b->out, se->node, c->now);
                        bc_in_sense(&c->b->in, se, c->now, rnd() % BC_IN_JITTER_MS);
                    },
                    &c };
                bc_parse(line.c_str(), line.size(), &s);
            }
        }
        w.lora.clear();
        /* each bridge: what came over LoRa into its mesh (a desc saying LORA), then its next LoRa line */
        for (auto &b : w.br) {
            bc_in_item_t it;
            while (int k = bc_in_next(&b.in, &it, now)) {
                Frame f = {};
                f.kind = k;
                f.from = b.id;
                f.origin[0] = 0xEE; f.origin[1] = 0xEE; f.origin[2] = (uint8_t)b.id;   /* the bridge sends it */
                if (k == 1) {
                    f.det = it.r.det;
                    char d[BC_DESC_MAX + 1];
                    bc_lora_desc(d, sizeof d, it.r.det.node, it.r.det.desc);
                    strcpy(f.det.desc, d);
                } else if (k == 2) {
                    f.drone = it.r.drone;
                } else {
                    f.sense = it.r.sense;
                }
                w.espnow[b.mesh].push_back(f);
            }
            char line[BC_TEXT_MAX + 1];
            if (bc_next(&b.out, line, sizeof line, now) > 0) {
                if (lastTx.count(b.id) && now - lastTx[b.id] < BC_GAP_MS) spaced = false;
                lastTx[b.id] = now;
                w.lora.push_back({b.id, line});
                w.loraLines++;
                if (b.mesh == 1) w.loraEcho++;   /* mesh B makes nothing of its own: any line from it is an echo */
            }
        }
    }
    delivered = 0;
    dupes = 0;
    for (auto &k : wanted) {
        auto it = w.reconGot.find(k);
        if (it != w.reconGot.end()) delivered++;
    }
    /* a detection put in by both of mesh B's bridges (both waited the same, before hearing the other) */
    for (auto &kv : w.reconGot)
        if (kv.first[0] == 'D' && kv.second > 2) dupes++;   /* a new one and its later update: 2 */
    lines = w.loraLines;
    CHECK(w.loraEcho == 0, "loss %d: nothing went back over LoRa (%u lines from mesh B)", loss, w.loraEcho);
    CHECK(w.reconGot.count("S"), "loss %d: the radar's readings reached mesh B", loss);
    for (int i = 0; i < nDrones; i++)
        CHECK(w.reconGot.count(std::string("R") + std::to_string(i)), "loss %d: drone %d reached mesh B", loss, i);
}

static void t_two_meshes()
{
    int got, dupes;
    uint32_t lines;
    bool spaced;
    two_meshes(0, 20, 2, got, dupes, lines, spaced);
    CHECK(got == 20, "no loss: every detection reached mesh B's Recon (%d of 20)", got);
    CHECK(dupes == 0, "no loss: none put in twice (%d)", dupes);
    CHECK(spaced, "no loss: each bridge one message a gap");
    CHECK(lines <= 2000000 / BC_GAP_MS + 5, "no loss: %u LoRa lines in 2000 s", lines);
    printf("two meshes, no loss: %d/20 detections, %d put in twice, %u LoRa lines\n", got, dupes, lines);
    /* 20 runs at 30 % (each a new draw of what is lost): about 70 % of what went once gets there */
    int sum = 0;
    for (int run = 0; run < 20; run++) {
        two_meshes(30, 20, 2, got, dupes, lines, spaced);
        sum += got;
        CHECK(got >= 8, "30%% LoRa loss, run %d: %d of 20", run, got);
    }
    CHECK(sum >= 20 * 12, "30%% LoRa loss: %d of 400 over 20 runs", sum);
    printf("two meshes, 30%% LoRa loss, 20 runs: %d of 400 detections\n", sum);
    two_meshes(30, 20, 2, got, dupes, lines, spaced);
    CHECK(got >= 13, "30%% LoRa loss: most detections still reach mesh B (%d of 20)", got);
    CHECK(spaced, "30%% loss: each bridge one message a gap");
    printf("two meshes, 30%% LoRa loss: %d/20 detections, %d put in twice, %u LoRa lines\n", got, dupes, lines);
}

/* a drone's wire body (rid.cpp's layout) there and back, marked as from LoRa */
static void t_body()
{
    uint8_t b[BC_RID_BODY];
    bc_drone_t d = mkdrone(4, 7, 3), back;
    bc_drone_to_body(b, &d);
    uint8_t src = 0;
    CHECK(bc_drone_from_body(&back, &src, b, BC_RID_BODY) == 1, "body read");
    CHECK(droneEq(back, d), "body back");
    CHECK(src == BC_RID_SRC_LORA, "marked as from LoRa");
    CHECK(b[5] == 7 && !memcmp(b + 46, d.id, strlen(d.id)), "has: basic, location, system; the ID at 46");
    CHECK(bc_drone_from_body(&back, &src, b, BC_RID_BODY - 1) == 0, "a short body refused");
    bc_drone_t bare = mkdrone(5, 7);
    bare.lat = bare.lon = bare.plat = bare.plon = 0;
    bare.id[0] = 0;
    bc_drone_to_body(b, &bare);
    CHECK(b[5] == 0, "nothing known: no has bits");
}

int main()
{
    t_body();
    t_b64();
    t_lines();
    t_echo_again_pace();
    t_in();
    t_two_meshes();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
