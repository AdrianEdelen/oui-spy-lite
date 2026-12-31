/*
 * sdr_ident_test - the SDR's signal identification (lib/recon_shell/src/sdr_ident.c) on real
 * signals, recorded from a Recon's C5 on 2026-11-14 (test/host/fixtures/sdr, written by
 * mkfix.py from raw ESP-SDR frames): each recording runs through the identifier exactly as the
 * live view feeds it, and what it names, and what it must never name, is checked.
 *
 *   an analog FPV transmitter on A1 (5865 MHz), seen with the max and the mean detector, and at
 *   two tunings: FPV A1, never Wi-Fi (the old marks called it Wi-Fi 173)
 *   5865 MHz with that transmitter off: Wi-Fi, never FPV
 *   2.4 GHz Wi-Fi (channel 8) and BLE advertising on 38; Wi-Fi 149; an 80 MHz Wi-Fi network;
 *   BLE advertising on 39; an 802.15.4 network on 2440 MHz (Zigbee / Thread: never BLE); LTE
 *   downlinks in B1/B66; and a stretch of 5.9 GHz with nothing nameable.
 */
#include <zlib.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

extern "C" {
#include "sdr_ident.h"
}

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

struct Rec {
    float f0 = 0, fs = 0;
    unsigned n = 0, k = 0, i0 = 0, m = 0;
    std::vector<uint32_t> t;
    std::vector<uint8_t> codes;
};

static bool load(const std::string &path, Rec &r)
{
    gzFile g = gzopen(path.c_str(), "rb");
    if (!g) return false;
    char magic[4];
    uint32_t hdr[4];
    bool ok = gzread(g, magic, 4) == 4 && !memcmp(magic, "SDRF", 4) && gzread(g, &r.f0, 4) == 4 && gzread(g, &r.fs, 4) == 4 &&
              gzread(g, hdr, 16) == 16;
    if (ok) {
        r.n = hdr[0];
        r.k = hdr[1];
        r.i0 = hdr[2];
        r.m = hdr[3];
        r.t.resize(r.k);
        r.codes.resize((size_t)r.k * r.m);
        ok = gzread(g, r.t.data(), r.k * 4) == (int)(r.k * 4) && gzread(g, r.codes.data(), (unsigned)r.codes.size()) == (int)r.codes.size();
    }
    gzclose(g);
    return ok;
}

struct Seen {
    std::set<std::string> all;     /* "FPV A1", "WIFI 8", "WIFI", "BLE 38", "CELL B66" */
    std::set<char> kinds;
    int windows = 0;
    long first_fpv_ms = -1;        /* from the recording's start to the first FPV named (early or not) */
    long first_fpv_frames = -1;
};

static std::string name_of(const sdr_mark_t &m)
{
    const char *k = m.k == SDR_MARK_FPV ? "FPV" : m.k == SDR_MARK_WIFI ? "WIFI" : m.k == SDR_MARK_BLE ? "BLE" : "CELL";
    return m.l[0] ? std::string(k) + " " + m.l : std::string(k);
}

static Seen run(const char *file, bool sweep = false)
{
    Seen s;
    Rec r;
    std::string path = std::string("test/host/fixtures/sdr/") + file;
    if (!load(path, r)) {
        CHECK(false, "%s: could not read", file);
        return s;
    }
    sdr_ident_t *t = sdr_ident_new(1024, 1024, nullptr, nullptr);
    CHECK(t != nullptr, "%s: no identifier", file);
    if (!t) return s;
    /* a sweep's step: its middle 40 MHz, frames 4 at a time as each pass comes by */
    sdr_ident_view(t, r.f0, r.fs, r.n, sweep ? 20.0 : 22.0, sweep);
    std::vector<uint8_t> frame(r.n, 0);
    printf("%s (%.0f MHz, %u frames%s)\n", file, r.f0, r.k, sweep ? ", as a sweep's step" : "");
    uint32_t peek = r.k ? r.t[0] : 0;
    auto seen = [&](const sdr_mark_t &m, unsigned j, const char *how) {
        const bool fresh = s.all.insert(name_of(m)).second;
        s.kinds.insert(m.k);
        if (m.k == SDR_MARK_FPV && s.first_fpv_ms < 0) {
            s.first_fpv_ms = (long)(r.t[j] - r.t[0]);
            s.first_fpv_frames = (long)j + 1;
        }
        if (fresh) printf("    %-10s %u MHz  +%u dB  %u MHz wide  (%s, %ld ms in)\n", name_of(m).c_str(), m.mhz, m.db, m.w, how,
                          (long)(r.t[j] - r.t[0]));
    };
    for (unsigned j = 0; j < r.k; ++j) {
        memcpy(frame.data() + r.i0, &r.codes[(size_t)j * r.m], r.m);
        sdr_ident_frame(t, frame.data(), r.t[j]);
        /* FPV at once, as the Recon asks: every 250 ms in the live view, after each pass's 8 frames in a sweep */
        if (sweep ? (j + 1) % 8 == 0 : r.t[j] - peek >= 250) {
            peek = r.t[j];
            sdr_mark_t e[SDR_MARKS_MAX];
            const int ne = sdr_ident_fpv_now(t, e, SDR_MARKS_MAX);
            for (int i = 0; i < ne; ++i) seen(e[i], j, "at once");
        }
        if (sdr_ident_due(t, r.t[j]) || j == r.k - 1) {
            sdr_mark_t out[SDR_MARKS_MAX];
            const bool counted = t->ready;
            int n = sdr_ident_eval(t, out, SDR_MARKS_MAX);
            if (counted) s.windows++;
            for (int i = 0; i < n; ++i) seen(out[i], j, "window");
        }
    }
    sdr_ident_free(t, nullptr);
    return s;
}

static bool has(const Seen &s, const char *what) { return s.all.count(what) != 0; }
static bool any(const Seen &s, char k) { return s.kinds.count(k) != 0; }
static bool fpv_named(const Seen &s, const char *ch)
{
    for (const auto &x : s.all)
        if (x.rfind("FPV ", 0) == 0 && x.find(ch) != std::string::npos) return true;
    return false;
}

int main()
{
    /* the analog FPV transmitter, A1 (5865 MHz), a few metres away */
    {
        Seen s = run("fpv_a1_5865_max.sdrf.gz");
        CHECK(s.windows >= 1, "fpv 5865 max: a window decided");
        CHECK(fpv_named(s, "A1"), "fpv 5865 max: FPV A1 named");
        CHECK(!any(s, SDR_MARK_WIFI), "fpv 5865 max: never Wi-Fi (the old marks said Wi-Fi 173)");
        CHECK(!any(s, SDR_MARK_BLE) && !any(s, SDR_MARK_CELL), "fpv 5865 max: nothing else");
        CHECK(s.first_fpv_ms >= 0 && s.first_fpv_ms <= 1200, "fpv 5865 max: named within 1.2 s (%ld ms)", s.first_fpv_ms);
    }
    {
        Seen s = run("fpv_a1_5855_mean.sdrf.gz");
        CHECK(fpv_named(s, "A1"), "fpv 5855 mean: FPV A1 named off the LO");
        CHECK(!any(s, SDR_MARK_WIFI), "fpv 5855 mean: never Wi-Fi");
        size_t fpvs = 0;
        for (const auto &x : s.all) fpvs += x.rfind("FPV ", 0) == 0;
        CHECK(fpvs == 1, "fpv 5855 mean: one carrier, one name (its mirror image is not a second FPV), got %zu", fpvs);
        CHECK(s.first_fpv_ms >= 0 && s.first_fpv_ms <= 1200, "fpv 5855 mean: named within 1.2 s (%ld ms)", s.first_fpv_ms);
    }
    /* the FPV scan: a step's LO 10 MHz from A1, frames 4 a pass */
    {
        Seen s = run("fpv_a1_5855_mean.sdrf.gz", true);
        CHECK(s.windows >= 3, "fpv sweep: windows decided (%d)", s.windows);
        CHECK(fpv_named(s, "A1"), "fpv sweep: FPV A1 named from a step 10 MHz away");
        CHECK(s.first_fpv_frames >= 0 && s.first_fpv_frames <= 16, "fpv sweep: named from the second pass's 8 frames (%ld)", s.first_fpv_frames);
        CHECK(!any(s, SDR_MARK_WIFI), "fpv sweep: never Wi-Fi");
    }
    {
        Seen s = run("wifi_5865_max_drone_off.sdrf.gz", true);
        CHECK(!any(s, SDR_MARK_FPV), "5865 drone off, as a sweep's step: no FPV");
    }
    {
        Seen s = run("wifi80_5805_mean.sdrf.gz", true);
        CHECK(!any(s, SDR_MARK_FPV), "5805 Wi-Fi, as a sweep's step: no FPV");
    }
    /* the same frequency, the transmitter off: the neighbourhood's Wi-Fi there */
    {
        Seen s = run("wifi_5865_max_drone_off.sdrf.gz");
        CHECK(!any(s, SDR_MARK_FPV), "5865 drone off: no FPV");
        CHECK(any(s, SDR_MARK_WIFI), "5865 drone off: the Wi-Fi there named");
    }
    /* Wi-Fi and BLE */
    {
        Seen s = run("wifi24_ble38_2437_max.sdrf.gz");
        CHECK(!any(s, SDR_MARK_FPV), "2437: no FPV");
        CHECK(has(s, "WIFI 8"), "2437: Wi-Fi 8 (the Mac's own scan: channel 8)");
        CHECK(has(s, "BLE 38"), "2437: BLE advertising on 38");
    }
    {
        Seen s = run("wifi149_5745_max.sdrf.gz");
        CHECK(!any(s, SDR_MARK_FPV), "5745: no FPV (Wi-Fi on the FPV channels F1/B2/A7)");
        CHECK(has(s, "WIFI 149"), "5745: Wi-Fi 149 (the Mac's own scan: channel 149)");
    }
    {
        Seen s = run("wifi80_5805_mean.sdrf.gz");
        CHECK(!any(s, SDR_MARK_FPV), "5805: no FPV (an 80 MHz network over R5/A4/F4)");
        CHECK(any(s, SDR_MARK_WIFI), "5805: Wi-Fi");
    }
    {
        Seen s = run("ble39_2470_max.sdrf.gz");
        CHECK(!any(s, SDR_MARK_FPV), "2470: no FPV");
        CHECK(has(s, "BLE 39"), "2470: BLE advertising on 39");
    }
    {
        Seen s = run("zigbee2440_2420_max.sdrf.gz");
        CHECK(!any(s, SDR_MARK_FPV), "2420: no FPV");
        for (const auto &x : s.all)
            CHECK(x.rfind("BLE", 0) != 0 || x == "BLE 37" || x == "BLE 38", "2420: BLE only on advertising channels, got %s", x.c_str());
    }
    {
        Seen s = run("cell_b66_2170_max.sdrf.gz");
        CHECK(any(s, SDR_MARK_CELL), "2170: the LTE downlinks named CELL");
        CHECK(!any(s, SDR_MARK_FPV) && !any(s, SDR_MARK_WIFI) && !any(s, SDR_MARK_BLE), "2170: nothing but cell");
    }
    {
        Seen s = run("other_5905_max.sdrf.gz");
        CHECK(!any(s, SDR_MARK_FPV) && !any(s, SDR_MARK_BLE), "5905: no FPV, no BLE");
    }
    /* a busy 20 MHz signal at 5917-5930 (the drone off), named FPV R8 when the LO sat on it */
    for (const char *f : {"wifi_5917_max_r8.sdrf.gz", "wifi_5917_mean_r8.sdrf.gz", "wifi_5905_max_r8.sdrf.gz"}) {
        Seen s = run(f);
        CHECK(!any(s, SDR_MARK_FPV), "%s: no FPV (the drone was off)", f);
        Seen w = run(f, true);
        CHECK(!any(w, SDR_MARK_FPV), "%s as a sweep's step: no FPV", f);
    }
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
