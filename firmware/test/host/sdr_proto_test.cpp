// Host test of the Recon's ESP-SDR client (lib/recon_shell/src/sdr_proto.c, sdr_client.c,
// sdr_bands.c) against a simulated ESP-SDR on the C5, built from ESP-SDR's own protocol
// documents (docs/protocol.md, docs/spectrum.md): the replies, SPEC streams of SPC1 frames
// (CRC32), SPS1 records and SPECEND, DATA payloads, the receiver lease, REBOOT; and the Recon's
// own build (firmware/esp-sdr-c5 patch 0002): FX lines taken in quietly, a stream going on
// through them, BAT lines between replies and records, START? (its own start's steps); and the
// session's open: SYNC every 50 ms while the C5 comes up, each step's time, the one line the S3
// prints. Bytes reach the client in random pieces,
// with the C5's boot noise, the old link's packets, flipped bytes, lost bytes and dropped lines
// thrown in. No hardware needed.
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <set>
#include <string>
#include <vector>

#include "fake_espsdr.h"
#include "fx_core.h"
#include "sdr_bands.h"
#include "sdr_client.h"
#include "sdr_proto.h"

static int g_fail, g_checks;
#define CHECK(c)                                                                    \
    do {                                                                            \
        g_checks++;                                                                 \
        if (!(c)) {                                                                 \
            g_fail++;                                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                     \
        }                                                                           \
    } while (0)

// ------------------------------------------------------------------ the byte parser
struct Got {
    std::vector<std::string> lines, ends;
    std::vector<std::vector<uint8_t>> frames;
    std::vector<sdr_frame_t> fh;
    int stats = 0, bad_f = 0, bad_s = 0, bad_d = 0, lost = 0, data = 0;
    std::vector<uint8_t> payload;
};

static void collect(void *ctx, const sdr_event_t *ev)
{
    Got *g = (Got *)ctx;
    switch (ev->type) {
    case SDR_EV_LINE: g->lines.push_back(ev->line); break;
    case SDR_EV_END: g->ends.push_back(ev->line); break;
    case SDR_EV_FRAME:
        g->frames.emplace_back(ev->frame.power, ev->frame.power + ev->frame.bins);
        g->fh.push_back(ev->frame);
        break;
    case SDR_EV_STATS: g->stats++; break;
    case SDR_EV_DATA:
        g->data++;
        g->payload.assign(ev->data, ev->data + ev->len);
        break;
    case SDR_EV_BAD:
        if (ev->what == 'F') g->bad_f++;
        else if (ev->what == 'S') g->bad_s++;
        else if (ev->what == 'D') g->bad_d++;
        else g->lost++;
        break;
    }
}

// Feed s to the parser in random pieces of 1 .. maxpiece bytes.
static void feed_pieces(sdr_rx_t *rx, const std::string &s, Got *g, size_t maxpiece)
{
    size_t at = 0;
    while (at < s.size()) {
        size_t k = 1 + rnd() % maxpiece;
        if (k > s.size() - at) k = s.size() - at;
        sdr_rx_feed(rx, (const uint8_t *)s.data() + at, k, collect, g);
        at += k;
    }
}

static void test_crc_and_parsers()
{
    CHECK(sdr_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u);
    CHECK(sdr_crc32(0, nullptr, 0) == 0);
    uint8_t blk[300];
    for (int i = 0; i < 300; ++i) blk[i] = (uint8_t)(i * 7);
    CHECK(sdr_crc32(sdr_crc32(0, blk, 100), blk + 100, 200) == ref_crc32(blk, 300));

    sdr_info_t info;
    CHECK(sdr_parse_info("C5SDR 6 burst 16380", &info));
    CHECK(!strcmp(info.family, "C5SDR") && info.proto == 6 && !strcmp(info.mode, "burst") && info.max_samples == 16380);
    CHECK(!sdr_parse_info("ERR command", &info));
    CHECK(!sdr_parse_info("SYNC 12", &info));
    CHECK(!sdr_parse_info("C5SDR 6 burst 16380 extra", &info));

    const char *caps = "CAPS VERSION GPIO SPEC SPECN SPECCAPS SERIALLEASE REBOOT TUNEEXT";
    CHECK(sdr_caps_has(caps, "REBOOT") && sdr_caps_has(caps, "SPEC") && sdr_caps_has(caps, "TUNEEXT"));
    CHECK(!sdr_caps_has(caps, "SPECSTAT") && !sdr_caps_has(caps, "REBOO") && !sdr_caps_has("CAPSX REBOOT", "REBOOT"));

    sdr_limits_t lim;
    CHECK(sdr_parse_limits("LIMITS {\"gain\":[0,84,1],\"bandwidth\":[11,48,1,0],\"rates\":[80000000,40000000,20000000,10000000,8000000,4000000],\"bits\":[8,10]}", &lim));
    CHECK(lim.gain_min == 0 && lim.gain_max == 84 && lim.bw && lim.bw_min == 11 && lim.bw_max == 48 && lim.nrates == 6 &&
          lim.rates[5] == 4000000 && lim.nbits == 2 && lim.bits[1] == 10);
    CHECK(sdr_parse_limits("LIMITS {\"gain\":[0,15,1],\"bandwidth\":null,\"rates\":[80000000,40000000,16000000],\"bits\":[8,10]}", &lim));
    CHECK(!lim.bw && lim.nrates == 3);
    CHECK(!sdr_parse_limits("LIMITS {\"gain\":[0,84],\"rates\":[1],\"bits\":[8]}", &lim));

    sdr_specinfo_t si;
    CHECK(sdr_parse_specinfo(k_c5_specinfo(), &si));
    CHECK(si.n == 24 && !si.continuous && si.uart && si.usb);
    CHECK(sdr_profile(&si, 2, 512) && sdr_profile(&si, 2, 512)->rate_hz == 20000000);
    CHECK(!sdr_profile(&si, 6, 512));
    CHECK(sdr_parse_specinfo("SPECINFO {\"continuous\":true,\"transports\":[\"USB\"],\"profiles\":[[80000000,0,256,1,1],[40000000,1,256,1,1,0]]}", &si));
    CHECK(si.n == 2 && si.continuous && !si.uart && si.p[0].continuous && !si.p[1].continuous);

    sdr_spec_start_t st;
    CHECK(sdr_parse_spec_start("SPEC 512 20000000 512 2437", &st) && st.bins == 512 && st.rate_hz == 20000000 && st.mhz == 2437);
    CHECK(!sdr_parse_spec_start("SPECINFO {}", &st) && !sdr_parse_spec_start("SPEC 512 1 2", &st));
    sdr_specend_t se;
    CHECK(sdr_parse_specend("SPECEND 0 0 300 153600 12345 0 0 100 0 0 300 1", &se));
    CHECK(se.status == 0 && se.units == 300 && se.pairs == 153600 && se.frames == 100 && se.stopped_by_host == 1);
    CHECK(!sdr_parse_specend("SPECEND 0 0 300", &se));
    uint32_t samples, crc, us;
    CHECK(sdr_parse_data("DATA 4096 1a2b3c4d 205", &samples, &crc, &us) && samples == 4096 && crc == 0x1a2b3c4du && us == 205);
    CHECK(!sdr_parse_data("DATA 4096 xyz 205", &samples, &crc, &us));
    CHECK(sdr_data_bytes(4096, 16) == 16384 && sdr_data_bytes(4097, 20) == 20485 && sdr_data_bytes(257, 20) == 1285);
    sdr_gain_t gn;
    CHECK(sdr_parse_gain("GAIN HARDWARE -1 0 84 1", &gn) && gn.hardware && gn.code == -1 && gn.max == 84);
    CHECK(sdr_parse_gain("GAIN MANUAL 40 0 84 0", &gn) && !gn.hardware && gn.code == 40);
    CHECK(!sdr_parse_gain("GAIN SOMETHING 1 2 3", &gn));
    CHECK(sdr_rate_hz(0) == 80000000 && sdr_rate_hz(5) == 4000000 && sdr_rate_hz(8) == 10666667 && sdr_rate_hz(10) == 0);
}

static void test_stream_parser()
{
    std::vector<uint8_t> buf(SDR_RX_BUF_MIN);
    sdr_rx_t rx;
    Sim sim;
    // a stream: start line, 60 frames (one corrupted), a statistics record, the end, then a reply
    sim.command("FREQ 2437", 1);
    sim.out.clear();
    sim.command("SPEC 0 1 1 1 2 512", 1);
    for (int i = 0; i < 60; ++i) {
        if (i == 20) sim.corrupt_next_frame = 1;
        sim.frame();
        if (i == 30) sim.stats();
        if (i == 40) sim.out += std::string("\x13\x37 garbage between frames", 25);   // lost bytes
    }
    sim.end_stream(true);
    sim.say("OK");
    for (size_t piece : { (size_t)1, (size_t)7, (size_t)300, (size_t)5000 }) {
        Got g;
        sdr_rx_init(&rx, buf.data(), buf.size());
        sdr_rx_expect_stream(&rx);
        feed_pieces(&rx, sim.out, &g, piece);
        CHECK(g.lines.size() == 2);                 // the SPEC line, OK after the end
        CHECK(!g.lines.empty() && g.lines[0] == "SPEC 512 20000000 512 2437");
        CHECK(g.frames.size() == 59);               // one failed its CRC
        CHECK(g.bad_f >= 1);
        CHECK(g.stats == 1);
        CHECK(g.lost >= 1);
        CHECK(g.ends.size() == 1 && !strncmp(g.ends[0].c_str(), "SPECEND 0 0", 11));
        CHECK(!sdr_rx_streaming(&rx));
        CHECK(g.lines.back() == "OK");
        bool seq_ok = true;
        for (size_t i = 1; i < g.fh.size(); ++i) seq_ok &= g.fh[i].seq > g.fh[i - 1].seq;
        CHECK(seq_ok);
        CHECK(!g.fh.empty() && g.fh[0].bins == 512 && g.fh[0].step == 2 && g.fh[0].ffts == 3 && (g.fh[0].flags & 1));
    }

    // a corrupted statistics record, and a frame cut short by the end of the stream
    {
        Sim s2;
        s2.command("SPEC 0 1 1 0 0 256", 1);
        s2.frame();
        std::string good = s2.out;
        s2.stats();
        s2.out[s2.out.size() - 1] ^= 1;             // its CRC
        s2.frame();
        s2.out.resize(s2.out.size() - 100);         // the last frame cut short
        s2.end_stream(true);
        Got g;
        sdr_rx_init(&rx, buf.data(), buf.size());
        sdr_rx_expect_stream(&rx);
        feed_pieces(&rx, s2.out, &g, 64);
        CHECK(g.frames.size() == 1 && g.bad_s == 1 && g.ends.size() == 1);
    }

    // the Recon's ESP-SDR: BAT lines between a stream's records, one between the SPEC command and its
    // reply (it keeps the stream expected), and a line begun "BAT " that never ends (lost bytes)
    {
        Sim s4;
        s4.fx_cap = true;
        s4.display_until = 1e9;
        s4.command("SPEC 0 1 1 1 2 512", 1);    // its idle turn first: a BAT line before the reply
        for (int i = 0; i < 40; ++i) {
            s4.frame();
            if (i % 10 == 3) s4.bat();
            if (i == 25) s4.out += "BAT " + std::string(300, 'x');   // no newline within SDR_BAT_LINE_MAX
        }
        s4.end_stream(true);
        s4.bat();
        s4.say("OK");
        CHECK(!s4.out.compare(0, 4, "BAT "));
        for (size_t piece : { (size_t)1, (size_t)5, (size_t)64, (size_t)3000 }) {
            Got g;
            sdr_rx_init(&rx, buf.data(), buf.size());
            sdr_rx_expect_stream(&rx);
            feed_pieces(&rx, s4.out, &g, piece);
            CHECK(g.frames.size() == 40);
            CHECK(g.ends.size() == 1 && !sdr_rx_streaming(&rx));
            int bats = 0;
            for (auto &l : g.lines) bats += sdr_is_bat(l.c_str()) ? 1 : 0;
            CHECK(bats == 6);                         // before the reply, 4 in the stream, after its end
            CHECK(g.lines.size() == 8 && g.lines[1] == "SPEC 512 20000000 512 2412" && g.lines.back() == "OK");
            CHECK(!g.lines.empty() && !strcmp(g.lines[0].c_str(), "BAT {\"mv\":3913,\"min\":3901,\"max\":3925,\"usb\":0,\"src\":\"sdr\"}"));
            CHECK(g.lost >= 1 && g.bad_f == 0);
        }
    }

    // a SPEC refused: the next lines stay lines
    {
        Got g;
        sdr_rx_init(&rx, buf.data(), buf.size());
        sdr_rx_expect_stream(&rx);
        std::string s = "ERR spec_args\nOK\n";
        feed_pieces(&rx, s, &g, 3);
        CHECK(g.lines.size() == 2 && !sdr_rx_streaming(&rx));
    }

    // DATA: a CAP16 burst, a CAP20 burst with its payload corrupted, one too big for the buffer
    {
        Sim s3;
        std::vector<uint8_t> big(70000);
        sdr_rx_t r3;
        Got g;
        sdr_rx_init(&r3, big.data(), big.size());
        s3.command("CAP16 4096 2", 1);
        sdr_rx_expect_data(&r3, 16);
        feed_pieces(&r3, s3.out, &g, 999);
        CHECK(g.data == 1 && g.payload.size() == 16384 && g.lines.size() == 1);
        s3.out.clear();
        s3.command("CAP20 1001 0", 1);
        s3.out[s3.out.size() - 10] ^= 0x40;
        sdr_rx_expect_data(&r3, 20);
        feed_pieces(&r3, s3.out, &g, 999);
        CHECK(g.data == 1 && g.bad_d == 1);
        // too big for a small buffer: skipped whole, the parser carries on with the next line
        s3.out.clear();
        s3.command("CAP16 16380 0", 1);
        s3.say("OK");
        sdr_rx_t r4;
        Got g4;
        sdr_rx_init(&r4, buf.data(), buf.size());
        sdr_rx_expect_data(&r4, 16);
        feed_pieces(&r4, s3.out, &g4, 512);
        CHECK(g4.data == 0 && g4.bad_d == 1 && g4.lines.size() == 2 && g4.lines.back() == "OK");
        // a DATA line nobody asked for is just a line
        Got g5;
        sdr_rx_init(&r4, buf.data(), buf.size());
        std::string s = "DATA 16 00000000 5\nOK\n";
        feed_pieces(&r4, s, &g5, 4);
        CHECK(g5.lines.size() == 2 && g5.data == 0);
    }

    // noise before anything (the C5's ROM banner at the wrong baud, the old link's packets):
    // long junk without a newline is dropped, the line after it is read
    {
        Got g;
        sdr_rx_init(&rx, buf.data(), buf.size());
        std::string s;
        for (int i = 0; i < 5000; ++i) s += (char)(0x80 | (rnd() & 0x7F));
        s += "\nSYNC 77\n";
        feed_pieces(&rx, s, &g, 200);
        CHECK(!g.lines.empty() && g.lines.back() == "SYNC 77");
        CHECK(rx.dropped_lines >= 1);
    }
}

static void test_spectrum_math()
{
    // ESP-SDR puts RF above the LO at negative frequency: a tone 5 MHz above the LO, at 20 MS/s
    // and 512 bins, lands in natural bin 512 - 128 = 384; in RF order at column 256 + 128.
    std::vector<uint8_t> nat(512, 50), rf(512);
    nat[384] = 200;
    sdr_rf_order(nat.data(), 512, true, rf.data());
    int col = -1;
    for (int i = 0; i < 512; ++i)
        if (rf[i] == 200) col = i;
    CHECK(col == 384);
    CHECK(fabs(sdr_col_hz(2437e6, 20e6, 512, col) - 2442e6) < 1);
    CHECK(sdr_hz_col(2437e6, 20e6, 512, 2442e6) == 384);
    CHECK(sdr_hz_col(2437e6, 20e6, 512, 2427e6 - 1) == -1);
    // DC (natural bin 0) sits in the middle column either way
    std::fill(nat.begin(), nat.end(), 1);
    nat[0] = 9;
    sdr_rf_order(nat.data(), 512, true, rf.data());
    CHECK(rf[256] == 9);
    sdr_rf_order(nat.data(), 512, false, rf.data());
    CHECK(rf[256] == 9);
    // not mirrored: bin 128 (+5 MHz as the FFT counts it) at column 384
    std::fill(nat.begin(), nat.end(), 1);
    nat[128] = 7;
    sdr_rf_order(nat.data(), 512, false, rf.data());
    CHECK(rf[384] == 7);

    uint8_t bins[8] = { 1, 9, 3, 3, 5, 5, 0, 200 }, cols[4];
    sdr_fold(bins, 8, cols, 4, true);
    CHECK(cols[0] == 9 && cols[1] == 3 && cols[2] == 5 && cols[3] == 200);
    sdr_fold(bins, 8, cols, 4, false);
    CHECK(cols[0] == 5 && cols[1] == 3 && cols[2] == 5 && cols[3] == 100);
    uint8_t wide[16];
    sdr_fold(bins, 8, wide, 16, true);
    CHECK(wide[0] == 1 && wide[1] == 1 && wide[2] == 9 && wide[15] == 200);
    std::vector<uint8_t> noise(1000);
    for (int i = 0; i < 1000; ++i) noise[i] = (uint8_t)(i % 100);
    CHECK(sdr_percentile(noise.data(), 1000, 30) == 30);
    char b64[16];
    CHECK(sdr_base64((const uint8_t *)"Recon", 5, b64) == 8 && !strcmp(b64, "UmVjb24="));
}

static void test_bands()
{
    int n = sdr_band_count();
    CHECK(n >= 15);
    CHECK(sdr_band_find("wifi24") == 0 && sdr_band_find("FPVR") >= 0 && sdr_band_find("nope") == -1);
    CHECK(sdr_band_find("3") == 3);
    unsigned mhz, rate, bins;
    int w = sdr_band_find("wifi24");
    CHECK(sdr_band_tune(w, sdr_band_ch_find(w, "6"), &mhz, &rate, &bins) && mhz == 2437 && rate == 2);
    CHECK(sdr_band_tune(w, 0, &mhz, &rate, &bins) && mhz == 2442 && rate == 0);
    CHECK(sdr_band_tune(w, 14, &mhz, &rate, &bins) && mhz == 2484);
    int r = sdr_band_find("fpvr");
    CHECK(sdr_band_tune(r, sdr_band_ch_find(r, "r1"), &mhz, &rate, &bins) && mhz == 5658);
    CHECK(!strcmp(sdr_band_ch_name(r, 8), "R8") && !strcmp(sdr_band_ch_name(r, 0), "ALL"));
    CHECK(sdr_band_ch_find(r, "R9") == -1);
    int u3 = sdr_band_find("unii3");
    CHECK(sdr_band_tune(u3, sdr_band_ch_find(u3, "149"), &mhz, &rate, &bins) && mhz == 5745);
    CHECK(sdr_band_find("elrs24") >= 0 && sdr_band_find("dji24") >= 0 && sdr_band_find("dji58") >= 0);
    // the bands' places are kept in NVS: the old ones stay where they were, MANUAL the 26th
    static const char *const k_old[] = { "wifi24", "ble", "unii1", "unii2a", "unii2c", "unii3", "wifi5", "mon58", "fpvr", "fpva",
                                         "fpvb", "fpve", "fpvf", "fpvl", "elrs24", "dji24", "dji58", "unii4", "wifi6e", "cell21",
                                         "cell23", "cell25", "ps49", "all24", "all5", "manual" };
    for (int b = 0; b < 26; ++b) CHECK(!strcmp(sdr_band_at(b)->id, k_old[b]) && sdr_band_find(k_old[b]) == b);
    CHECK(sdr_band_manual() == 25);
    // every preset of the C5's tunes where it really receives (sdr_bands.h, measured), at a rate it offers,
    // with a sane FFT size; a sweep's every step's LO inside the same range as its band
    for (int b = 0; b < n; ++b) {
        const sdr_band_t *band = sdr_band_at(b);
        CHECK(sdr_recv_band(&k_sdr_c5, b) == (band->only != SDR_ONLY_PLUTO) && (b < 26 || band->only == SDR_ONLY_PLUTO));
        if (band->only == SDR_ONLY_PLUTO) continue;
        for (int c = 0; c <= band->nch; ++c) {
            CHECK(sdr_band_tune(b, c, &mhz, &rate, &bins));
            CHECK(sdr_mhz_lockable(mhz) && rate <= 5 && (bins == 512 || bins == 1024));
        }
        if (sdr_band_is_sweep(b)) {
            unsigned lo, hi;
            sdr_rx_range(band->lo, &lo, &hi);
            unsigned nwin = (band->hi - band->lo + 39) / 40;
            for (unsigned w = 0; w < nwin; ++w) {
                unsigned c = band->lo + 20 + 40 * w;
                CHECK(c >= lo && c <= hi);
            }
        }
    }
    // the measured ranges: 2095-2715 and 4730-6000; between and around them the nearest edge
    CHECK(sdr_mhz_lockable(2095) && sdr_mhz_lockable(2437) && sdr_mhz_lockable(2715) && sdr_mhz_lockable(4730) &&
          sdr_mhz_lockable(5917) && sdr_mhz_lockable(5945) && sdr_mhz_lockable(6000));
    CHECK(!sdr_mhz_lockable(2090) && !sdr_mhz_lockable(2716) && !sdr_mhz_lockable(3700) && !sdr_mhz_lockable(4729) &&
          !sdr_mhz_lockable(1500));
    CHECK(sdr_rx_clamp(1500) == 2095 && sdr_rx_clamp(3000) == 2715 && sdr_rx_clamp(4500) == 4730 && sdr_rx_clamp(5000) == 5000);
    // the scroll's axis: the gap taken out, the two ranges meeting at 2715 / 4730
    CHECK(sdr_rx_axis(2400) == 2400 && sdr_rx_axis(4730) == 2715 && sdr_rx_axis(4740) == 2725 && sdr_rx_axis(6000) == 3985);
    CHECK(sdr_rx_from_axis(2700) == 2700 && sdr_rx_from_axis(2725) == 4740 && sdr_rx_from_axis(5000) == 6000 &&
          sdr_rx_from_axis(1000) == 2095);
    CHECK(fabs(sdr_rx_from_axis(sdr_rx_axis(2710) + 10) - 4735) < 1e-9);   // up past 2715: on at 4730
    CHECK(fabs(sdr_rx_from_axis(sdr_rx_axis(4735) - 10) - 2710) < 1e-9);   // and back down
    // the cellular bands: named by the narrower where two overlap
    CHECK(sdr_cell_at(2140) && !strcmp(sdr_cell_at(2140)->name, "B1/66"));
    CHECK(sdr_cell_at(2355) && !strcmp(sdr_cell_at(2355)->name, "B30"));
    CHECK(sdr_cell_at(2320) && !strcmp(sdr_cell_at(2320)->name, "B40"));
    CHECK(sdr_cell_at(2600) && !strcmp(sdr_cell_at(2600)->name, "n41"));
    CHECK(sdr_cell_at(4800) && !strcmp(sdr_cell_at(4800)->name, "n79"));
    CHECK(!sdr_cell_at(2437) && !sdr_cell_at(5800));
    CHECK(sdr_band_find("cell25") >= 0 && sdr_band_find("all5") >= 0 && sdr_band_find("ps49") >= 0 && sdr_band_find("wifi6e") >= 0);
    // and below the C5's reach, for a Pluto: the C5's own marks never see them
    CHECK(!strcmp(sdr_cell_at(740)->name, "B12") && !strcmp(sdr_cell_at(3600)->name, "B48") && !strcmp(sdr_cell_at(3900)->name, "n77"));
    const sdr_cell_t *cells;
    const int nc = sdr_cell_bands(&cells);
    for (int i = 0; i < nc; ++i) CHECK(cells[i].lo < cells[i].hi && (i == 0 || cells[i].lo != cells[i - 1].lo));
}

// The SDR's two receivers (sdr_bands.h): the C5 as it always was, a PlutoSDR over the range the unit says
static void test_receivers()
{
    {   /* a band's centre: its own, or of the part of a sweep that a narrower unit hears */
        sdr_recv_t stock = k_sdr_pluto;
        stock.lo = 325;
        stock.hi = 3800;
        CHECK(sdr_recv_mhz(&k_sdr_pluto, sdr_band_find("high")) == 4500 && sdr_recv_mhz(&stock, sdr_band_find("high")) == 3400);
        CHECK(sdr_recv_mhz(&k_sdr_pluto, sdr_band_find("low")) == 535 && sdr_recv_mhz(&stock, sdr_band_find("low")) == 662);
        CHECK(sdr_recv_mhz(&stock, sdr_band_find("m433")) == 434 && sdr_recv_mhz(&stock, 1000) == 0);
        for (int i = 0; i < sdr_band_count(); ++i)
            if (sdr_recv_band(&k_sdr_c5, i)) CHECK(sdr_recv_mhz(&k_sdr_c5, i) == sdr_band_at(i)->mhz);
    }
    const sdr_recv_t &c5 = k_sdr_c5, &pl = k_sdr_pluto;
    const sdr_recv_t stock = { SDR_SRC_PLUTO, 20, 325, 3800 }, half = { SDR_SRC_PLUTO, 30, 70, 6000 };   // as an AD9363 is sold; a slower one
    CHECK(!strcmp(sdr_src_id(0), "c5") && !strcmp(sdr_src_id(1), "pluto") && !*sdr_src_id(2) && !*sdr_src_id(-1));
    CHECK(sdr_src_find("PLUTO") == SDR_SRC_PLUTO && sdr_src_find("c5") == SDR_SRC_C5 && sdr_src_find("s3") == -1 && sdr_src_find(nullptr) == -1 &&
          sdr_src_find("") == -1);
    // the C5's calls are the ones it always had, at every MHz
    for (unsigned m = 1; m < 7000; ++m) {
        CHECK(sdr_recv_hears(&c5, m) == sdr_mhz_lockable(m) && sdr_recv_clamp(&c5, m) == sdr_rx_clamp(m));
        CHECK(sdr_recv_axis(&c5, m) == sdr_rx_axis(m) && sdr_recv_from_axis(&c5, m) == sdr_rx_from_axis(m));
        CHECK(sdr_recv_hears(&pl, m) == (m >= 70 && m <= 6000) && sdr_recv_hears(&stock, m) == (m >= 325 && m <= 3800));
        CHECK(sdr_recv_hears(&pl, sdr_recv_clamp(&pl, m)) && sdr_recv_hears(&stock, sdr_recv_clamp(&stock, m)));
        if (sdr_recv_hears(&pl, m)) CHECK(sdr_recv_clamp(&pl, m) == m && sdr_recv_axis(&pl, m) == m && sdr_recv_from_axis(&pl, m) == m);
    }
    CHECK(sdr_recv_axis_lo(&c5) == 2095 && sdr_recv_axis_hi(&c5) == 3985 && sdr_recv_axis_lo(&pl) == 70 && sdr_recv_axis_hi(&pl) == 6000);
    CHECK(sdr_recv_axis_lo(&stock) == 325 && sdr_recv_axis_hi(&stock) == 3800 && sdr_recv_from_axis(&stock, 9000) == 3800);
    // the spans by rate code: the C5's are ESP-SDR's own rates, a Pluto's no wider than the unit
    for (unsigned c = 0; c < SDR_CODES; ++c) {
        CHECK(sdr_recv_span(&c5, c) * 1000000u == sdr_rate_hz(c) && sdr_recv_code(&c5, c) == c);
        CHECK(sdr_recv_code(&pl, c) == c && sdr_recv_span(&stock, c) <= 20 && sdr_recv_span(&half, c) <= 30);
        CHECK(sdr_recv_code(&stock, sdr_recv_code(&stock, c)) == sdr_recv_code(&stock, c));
        CHECK(sdr_recv_code_near(&pl, sdr_recv_span(&pl, c)) == c && sdr_recv_code_near(&c5, sdr_recv_span(&c5, c)) == c);
    }
    CHECK(!sdr_recv_span(&c5, 6) && !sdr_recv_span(&pl, 99) && sdr_recv_code(&pl, 99) == 5);
    CHECK(sdr_recv_span(&pl, 0) == 56 && sdr_recv_span(&pl, 1) == 40 && sdr_recv_span(&pl, 4) == 5 && sdr_recv_span(&pl, 5) == 3);
    CHECK(sdr_recv_code(&stock, 0) == 2 && sdr_recv_code(&stock, 3) == 3 && sdr_recv_code(&half, 1) == 2);
    CHECK(sdr_recv_code_near(&pl, 80) == 0 && sdr_recv_code_near(&pl, 8) == 3 && sdr_recv_code_near(&pl, 4) == 4 && sdr_recv_code_near(&stock, 80) == 2);
    // the bands: the C5's list as it was; a Pluto's its own first, no FPV scan (that lives on the marks), MANUAL last;
    // each once, and every one of them somewhere the unit hears
    for (const sdr_recv_t *r : { &c5, &pl, &stock, &half }) {
        std::vector<int> l;
        for (int k = 0; sdr_recv_band_at(r, k) >= 0; ++k) l.push_back(sdr_recv_band_at(r, k));
        CHECK(sdr_recv_band_at(r, -1) == -1 && sdr_recv_band_at(r, (int)l.size()) == -1 && sdr_recv_band_at(r, 1000) == -1);
        CHECK(l.back() == sdr_band_manual());
        std::set<int> once(l.begin(), l.end());
        CHECK(once.size() == l.size());
        for (int b = 0; b < sdr_band_count(); ++b) CHECK(sdr_recv_band(r, b) == (once.count(b) == 1));
        for (int b : l) {
            unsigned lo, hi, span, take, mhz, rate, bins;
            const sdr_band_t *k = sdr_band_at(b);
            CHECK(sdr_recv_sweep(r, b, &lo, &hi, &span, &take) == sdr_band_is_sweep(b));
            if (sdr_band_is_sweep(b)) {
                CHECK(lo >= r->lo && hi <= r->hi && lo >= k->lo && hi <= k->hi && take < span && take * 2 >= span && !(take & 1));
                continue;
            }
            for (int c = 0; c <= k->nch; ++c)
                CHECK(sdr_band_tune(b, c, &mhz, &rate, &bins) && sdr_recv_hears(r, mhz) && rate < SDR_CODES && bins >= 512 && bins <= 2048);
        }
        if (r->src == SDR_SRC_C5) {
            CHECK(l.size() == 26);
            for (int k = 0; k < 26; ++k) CHECK(l[(size_t)k] == k);
        } else {
            CHECK(!once.count(sdr_band_find("mon58")) && !once.count(sdr_band_find("all24")) && once.count(sdr_band_find("wifi24")));
            CHECK(sdr_band_at(l[0])->only == SDR_ONLY_PLUTO);
            CHECK(once.count(sdr_band_find("fm")) == (r->lo < 98) && once.count(sdr_band_find("fpvr")) == (r->hi > 5800) && once.count(sdr_band_find("m915")));
        }
    }
    unsigned lo, hi, span, take;
    CHECK(sdr_recv_sweep(&c5, sdr_band_find("all5"), &lo, &hi, &span, &take) && lo == 4730 && hi == 6000 && span == 80 && take == 40);
    CHECK(sdr_recv_sweep(&pl, sdr_band_find("low"), &lo, &hi, &span, &take) && lo == 70 && hi == 1000 && span == 56 && take == 40);
    CHECK(sdr_recv_sweep(&stock, sdr_band_find("low"), &lo, &hi, &span, &take) && lo == 325 && hi == 1000 && span == 20 && take == 14);
    CHECK(sdr_recv_sweep(&stock, sdr_band_find("high"), &lo, &hi, &span, &take) && lo == 3000 && hi == 3800);
    CHECK(!sdr_recv_sweep(&stock, sdr_band_find("wifi5"), &lo, &hi, &span, &take) && !sdr_recv_sweep(&c5, sdr_band_find("low"), &lo, &hi, &span, &take));
    CHECK(!sdr_recv_sweep(&pl, sdr_band_find("wifi24"), &lo, &hi, &span, &take) && !sdr_recv_sweep(&pl, -1, &lo, &hi, &span, &take));
}

// ------------------------------------------------------------------ the client against the simulation
struct Rig {
    Sim sim;
    std::vector<uint8_t> buf = std::vector<uint8_t>(SDR_RX_BUF_MIN);
    sdr_client_t c;
    uint32_t ms = 1000;
    unsigned frames = 0, tone_col_ok = 0, tone_col_bad = 0;
    unsigned last_mhz = 0;
    size_t written = 0;
    std::string noise;              // what reaches the S3 before ESP-SDR is up

    static void write(void *ctx, const uint8_t *p, size_t n)
    {
        Rig *r = (Rig *)ctx;
        r->written += n;
        r->sim.rx(p, n);
    }
    static void frame(void *ctx, const sdr_frame_t *f, const sdr_spec_start_t *s)
    {
        Rig *r = (Rig *)ctx;
        r->frames++;
        r->last_mhz = s->mhz;
        std::vector<uint8_t> rf(f->bins);
        sdr_rf_order(f->power, f->bins, true, rf.data());
        int want = sdr_hz_col(s->mhz * 1e6, s->rate_hz, f->bins, s->mhz * 1e6 + r->sim.tone_offset_hz);
        int best = 0;
        for (unsigned i = 0; i < f->bins; ++i)
            if (rf[i] > rf[best]) best = (int)i;
        if (abs(best - want) <= 1) r->tone_col_ok++;
        else r->tone_col_bad++;
    }
    Rig() { sdrc_init(&c, buf.data(), buf.size(), write, frame, this); }

    // dt ms pass: the sim streams, its bytes reach the client in pieces, the client ticks
    void step(uint32_t dt = 20, int nframes = 3)
    {
        ms += dt;
        sim.run(dt / 1000.0, nframes);
        std::string out = noise + sim.out;
        noise.clear();
        sim.out.clear();
        size_t at = 0;
        while (at < out.size()) {
            size_t k = 1 + rnd() % 700;
            if (k > out.size() - at) k = out.size() - at;
            sdrc_feed(&c, (const uint8_t *)out.data() + at, k, ms);
            at += k;
        }
        sdrc_tick(&c, ms);
    }
    bool until(sdrc_state_t st, int max_steps = 2000, uint32_t dt = 20)
    {
        for (int i = 0; i < max_steps; ++i) {
            if (c.st == st) return true;
            step(dt);
        }
        return c.st == st;
    }
    int count(const char *prefix)
    {
        int n = 0;
        for (auto &l : sim.commands)
            if (!strncmp(l.c_str(), prefix, strlen(prefix))) n++;
        return n;
    }
};

static void test_client_session()
{
    Rig r;
    // the C5 restarting: its ROM banner and the scanner's last packets come first
    for (int i = 0; i < 3000; ++i) r.noise += (char)(rnd() & 0xFF);
    r.noise += std::string("\xA5\x5A\x12\x06\x00\x10", 6) + std::string(16, '\x11');
    sdrc_cfg_t cfg = { 2437, -1, 0, 2, 512, 1 };
    sdrc_config(&r.c, &cfg);
    sdrc_run(&r.c, true);
    sdrc_begin(&r.c, r.ms);
    CHECK(r.until(SDRC_STREAM));
    CHECK(sdrc_found(&r.c) && !strcmp(r.c.info.family, "C5SDR") && r.c.caps_reboot && r.c.spec.n == 24);
    CHECK(r.c.limits.gain_max == 84);
    CHECK(r.sim.mhz == 2437 && r.sim.agc && r.sim.bins == 512 && r.sim.rate == 2 && r.sim.det == 1);
    CHECK(r.count("INFO") == 1 && r.count("CAPS") == 1 && r.count("LIMITS?") == 1 && r.count("SPECINFO?") == 1);
    CHECK(r.count("START?") == 0 && !r.c.caps_start && !r.c.start[0]);   // the upstream build: no START
    for (int i = 0; i < 50; ++i) r.step();
    CHECK(r.frames >= 100);
    CHECK(r.tone_col_bad == 0 && r.tone_col_ok == r.frames);
    CHECK(r.last_mhz == 2437);

    // corrupted frames on the way: dropped, the stream goes on
    unsigned before = r.frames;
    for (int i = 0; i < 20; ++i) {
        r.sim.corrupt_next_frame = 1;
        r.step();
    }
    CHECK(r.c.bad >= 10);
    CHECK(r.frames > before + 20);
    CHECK(r.c.st == SDRC_STREAM);

    // new settings: the stream stops (SPECEND), FREQ / GAIN / BANDWIDTH, a new stream
    cfg = { 5785, 40, 20, 1, 1024, 0 };
    sdrc_config(&r.c, &cfg);
    CHECK(r.until(SDRC_STOPPING, 5));
    CHECK(r.until(SDRC_STREAM));
    CHECK(r.sim.mhz == 5785 && !r.sim.agc && r.sim.gain == 40 && r.sim.bw == 20 && r.sim.bins == 1024 && r.sim.rate == 1 && r.sim.det == 0);
    before = r.frames;
    r.tone_col_bad = 0;
    for (int i = 0; i < 20; ++i) r.step();
    CHECK(r.frames > before && r.last_mhz == 5785 && r.tone_col_bad == 0);

    // out of the receiver's limits: clamped, not a restart loop
    cfg = { 5785, 200, 60, 1, 1000, 0 };
    sdrc_config(&r.c, &cfg);
    CHECK(r.until(SDRC_STOPPING, 5));
    CHECK(r.until(SDRC_STREAM, 200));
    int specs = r.count("SPEC ");
    for (int i = 0; i < 50; ++i) r.step();
    CHECK(r.count("SPEC ") == specs);
    CHECK(r.sim.gain == 84 && r.sim.bw == 48 && r.sim.bins == 1024);

    // the SPECEND lost: the client finds ESP-SDR again with SYNC and carries on
    r.sim.drop_specend = true;
    cfg.mhz = 2462;
    sdrc_config(&r.c, &cfg);
    CHECK(r.until(SDRC_SYNC, 400));
    r.sim.drop_specend = false;
    CHECK(r.until(SDRC_STREAM));
    CHECK(r.sim.mhz == 2462);
    CHECK(r.c.resyncs >= 1 || r.c.st == SDRC_STREAM);

    // a stalled stream: found again
    r.sim.stall = true;
    for (int i = 0; i < 200 && r.c.st == SDRC_STREAM; ++i) r.step();
    CHECK(r.c.st != SDRC_STREAM);
    r.sim.stall = false;
    CHECK(r.until(SDRC_STREAM));

    // hand the receiver to a computer on the C5's USB: RELEASE, then the S3 stays quiet
    sdrc_release(&r.c);
    CHECK(r.until(SDRC_RELEASED));
    CHECK(r.sim.owner == 0 && !r.sim.streaming);
    size_t w = r.written;
    for (int i = 0; i < 100; ++i) r.step();
    CHECK(r.written == w);
    // the computer takes it; the S3 wants it back: ERR busy until the computer lets go
    int infos = r.count("INFO");
    r.sim.command("INFO", 2);
    r.sim.out.clear();
    sdrc_run(&r.c, true);
    sdrc_take(&r.c, r.ms);
    for (int i = 0; i < 100; ++i) r.step();
    CHECK(r.c.usb_busy && r.c.st == SDRC_SYNC);
    r.sim.now += 6;                                // five seconds of silence from the computer
    CHECK(r.until(SDRC_STREAM));
    CHECK(!r.c.usb_busy);
    CHECK(r.count("INFO") == infos + 1);            // the computer's; found before: no second hello

    // leave: the stream stops, REBOOT, OK
    sdrc_reboot(&r.c);
    CHECK(r.until(SDRC_GONE));
    CHECK(r.sim.rebooted);
    CHECK(r.count("REBOOT") == 1);
}

static void test_client_edges()
{
    {   // an ESP-SDR without REBOOT: the client says so instead of hanging
        Rig r;
        r.sim.reboot_cap = false;
        sdrc_run(&r.c, true);
        sdrc_begin(&r.c, r.ms);
        CHECK(r.until(SDRC_STREAM));
        sdrc_reboot(&r.c);
        CHECK(r.until(SDRC_FAILED));
        CHECK(strstr(r.c.err, "REBOOT") != nullptr);
        CHECK(r.count("REBOOT") == 0);
    }
    {   // nothing answers: given up after the find time
        Rig r;
        r.sim.answers = false;
        sdrc_run(&r.c, true);
        sdrc_begin(&r.c, r.ms);
        CHECK(!r.until(SDRC_STREAM, 500, 20));      // 10 s
        CHECK(r.c.st == SDRC_SYNC);
        CHECK(r.until(SDRC_FAILED, 400, 20));
        CHECK(strstr(r.c.err, "does not answer") != nullptr);
    }
    {   // not ESP-SDR: something answers SYNC but INFO is not a receiver
        Rig r;
        sdrc_run(&r.c, true);
        sdrc_begin(&r.c, r.ms);
        r.step();
        // answer the first SYNC by hand, then INFO wrongly
        r.sim.answers = false;
        char l[48];
        snprintf(l, sizeof l, "SYNC %lu\nERR command\n", (unsigned long)r.c.nonce);
        sdrc_feed(&r.c, (const uint8_t *)l, strlen(l), r.ms);
        CHECK(r.c.st == SDRC_FAILED);
    }
    {   // run off, then on: idle in between, no stream
        Rig r;
        sdrc_begin(&r.c, r.ms);
        CHECK(r.until(SDRC_IDLE));
        CHECK(!r.sim.streaming && r.count("SPEC ") == 0);
        sdrc_run(&r.c, true);
        CHECK(r.until(SDRC_STREAM));
        sdrc_run(&r.c, false);
        CHECK(r.until(SDRC_IDLE));
        CHECK(!r.sim.streaming);
    }
}

// The Recon's own ESP-SDR (patch 0002, FX BAT in CAPS): the lights' FX lines go between the session's
// own whatever it is doing, never answered, never stopping a stream; its BAT lines are never a reply.
static std::string fx_scene_line(uint8_t seed)
{
    fx_scene_t sc;
    memset(&sc, 0, sizeof sc);
    sc.s[FX_FRONT].pat = FX_P_STATUS;
    sc.s[FX_FRONT].a = { 0, (uint8_t)(200 + seed % 50), 255 };
    sc.s[FX_FRONT].period = 2000;
    sc.s[FX_BACK].pat = FX_P_SPARKLE;
    sc.s[FX_BACK].a = { 255, 0, seed };
    sc.s[FX_BACK].b = { 0, 255, 128 };
    sc.s[FX_BACK].period = 900;
    uint8_t p[FX_SCENE_LEN];
    int n = fx_scene_pack(&sc, p);
    char l[80];
    size_t len = sdr_fx_line('S', p, (size_t)n, l, sizeof l);
    return std::string(l, len);
}

static void test_client_fx()
{
    {   // the upstream ESP-SDR: no FX in CAPS, so no FX line ever goes, and none comes back
        Rig r;
        sdrc_run(&r.c, true);
        sdrc_begin(&r.c, r.ms);
        CHECK(r.until(SDRC_STREAM));
        CHECK(!r.c.caps_fx && !sdrc_fx_ok(&r.c));
        size_t w = r.written;
        std::string l = fx_scene_line(1);
        CHECK(!sdrc_fx(&r.c, l.data(), l.size()));
        CHECK(r.written == w && r.sim.fx.empty() && r.sim.streaming);
        for (int i = 0; i < 300; ++i) r.step();
        CHECK(r.c.bat_seq == 0 && r.sim.bats == 0);
    }
    {   // the Recon's build
        Rig r;
        r.sim.fx_cap = true;
        sdrc_begin(&r.c, r.ms);
        CHECK(!sdrc_fx_ok(&r.c));                  // CAPS not heard yet
        CHECK(r.until(SDRC_IDLE));
        CHECK(r.c.caps_fx && sdrc_fx_ok(&r.c));
        CHECK(r.sim.bats == 0);                    // nothing sent before the display's first FX line
        // idle: taken in, never answered, the lease and the port as they were
        size_t cmds = r.sim.commands.size();
        std::string l = "FX L 3\n";
        CHECK(sdrc_fx(&r.c, l.data(), l.size()));
        CHECK(r.sim.level == 3 && r.sim.fx.size() == 1 && r.sim.commands.size() == cmds && r.sim.out.empty());
        // then BAT lines every 2 s: captured, the session untouched
        for (int i = 0; i < 300; ++i) r.step();      // 6 s
        CHECK(r.c.bat_seq >= 3 && r.c.st == SDRC_IDLE && !r.c.err[0]);
        CHECK(strstr(r.c.bat, "\"src\":\"sdr\"") && r.c.bat[0] == '{' && r.c.bat_ms);
        // a stream: FX lines go through it, it goes on (no stop, no SPECEND, no resync)
        sdrc_run(&r.c, true);
        CHECK(r.until(SDRC_STREAM));
        unsigned specs = (unsigned)r.count("SPEC "), syncs = (unsigned)r.count("SYNC ");
        unsigned before = r.frames;
        uint32_t bats = r.c.bat_seq;
        for (int i = 0; i < 400; ++i) {
            if (i % 7 == 0) {
                l = fx_scene_line((uint8_t)i);
                CHECK(sdrc_fx(&r.c, l.data(), l.size()));
            }
            r.step();
        }
        CHECK(r.c.st == SDRC_STREAM && r.sim.streaming);
        CHECK(r.count("SPEC ") == (int)specs && r.count("SYNC ") == (int)syncs && r.c.resyncs == 0);
        CHECK(r.frames > before + 1000 && r.c.lost == 0 && r.c.bad == 0);
        CHECK(r.sim.fx.size() == 1 + 58 && r.sim.fx.back() + "\n" == l);
        CHECK(r.c.bat_seq >= bats + 3);           // 8 s of a stream: BAT lines between its records
        // every setting moving, FX lines in between at every turn, and a BAT line before every reply:
        // each stop, FREQ / GAIN / BANDWIDTH and SPEC answered as ever (a BAT line keeps the stream expected)
        size_t fx_sent = r.sim.fx.size();
        uint32_t bat_seq0 = r.c.bat_seq;
        int cmds0 = (int)r.sim.commands.size();
        r.sim.bat_before_reply = true;
        for (int k = 0; k < 12; ++k) {
            sdrc_cfg_t cfg = { (unsigned)(k % 2 ? 5745 + 20 * k : 2412 + 5 * k), k % 3 ? 20 + k : -1, 0, (uint8_t)(k % 3),
                               (uint16_t)(k % 2 ? 1024 : 512), (uint8_t)(k % 2) };
            sdrc_config(&r.c, &cfg);
            for (int i = 0; i < 60; ++i) {
                l = fx_scene_line((uint8_t)(k * 60 + i));
                if (sdrc_fx_ok(&r.c)) {
                    CHECK(sdrc_fx(&r.c, l.data(), l.size()));
                    fx_sent++;
                }
                r.step();
                if (r.c.st == SDRC_STREAM && r.sim.mhz == cfg.mhz && i > 30) break;
            }
            CHECK(r.c.st == SDRC_STREAM && r.sim.mhz == cfg.mhz);
        }
        r.sim.bat_before_reply = false;
        CHECK(r.c.resyncs == 0 && r.count("SYNC ") == (int)syncs);
        CHECK(r.sim.fx.size() == fx_sent);
        CHECK(r.c.bat_seq - bat_seq0 >= (uint32_t)((int)r.sim.commands.size() - cmds0) && r.count("SPEC ") >= (int)specs + 12);
        // the receiver given to the C5's USB: FX lines still go (quiet); REBOOT: none
        sdrc_release(&r.c);
        CHECK(r.until(SDRC_RELEASED));
        CHECK(sdrc_fx_ok(&r.c));
        l = "FX L 1\n";
        CHECK(sdrc_fx(&r.c, l.data(), l.size()) && r.sim.level == 1 && r.sim.owner == 0);
        sdrc_take(&r.c, r.ms);
        sdrc_reboot(&r.c);
        CHECK(r.until(SDRC_GONE));
        CHECK(!sdrc_fx_ok(&r.c) && !sdrc_fx(&r.c, l.data(), l.size()));
        // found again from scratch: FX waits for CAPS, the old BAT line forgotten
        uint32_t seq = r.c.bat_seq;
        r.sim.rebooted = false;
        sdrc_begin(&r.c, r.ms);
        CHECK(!r.c.caps_fx && !r.c.bat[0] && r.c.bat_seq == seq);
    }
    {   // a BAT line while the client looks for ESP-SDR (before the SYNC echo) is no answer either
        Rig r;
        r.sim.fx_cap = true;
        r.noise = "BAT {\"mv\":3900,\"min\":3890,\"max\":3910,\"usb\":1,\"src\":\"sdr\"}\n";
        sdrc_begin(&r.c, r.ms);
        CHECK(r.until(SDRC_IDLE));
        CHECK(r.c.bat_seq == 1 && strstr(r.c.bat, "\"usb\":1") && r.c.resyncs == 0);
    }
}

static void test_fx_line()
{
    uint8_t p[FX_SCENE_LEN];
    for (int i = 0; i < FX_SCENE_LEN; ++i) p[i] = (uint8_t)(i * 37 + 5);
    char l[64];
    size_t n = sdr_fx_line('S', p, FX_SCENE_LEN, l, sizeof l);
    CHECK(n == 5 + 2 * FX_SCENE_LEN + 1 && l[n - 1] == '\n' && l[n] == '\0' && !strncmp(l, "FX S 05", 7));
    CHECK(strspn(l + 5, "0123456789ABCDEF") == 2 * FX_SCENE_LEN);
    CHECK(sdr_fx_line('S', p, FX_SCENE_LEN, l, n) == 0);       // no room for the NUL
    CHECK(sdr_fx_line('S', p, FX_SCENE_LEN, l, n + 1) == n);
    CHECK(sdr_fx_line('E', p, 0, l, sizeof l) == 0 && sdr_fx_line('E', nullptr, 3, l, sizeof l) == 0);
    CHECK(sdr_is_bat("BAT {}") && !sdr_is_bat("BATTERY") && !sdr_is_bat("OK") && !sdr_is_bat(nullptr));
    // CAPS: FX a word of its own
    CHECK(sdr_caps_has("CAPS SPEC FX BAT", "FX") && !sdr_caps_has("CAPS SPEC FXX", "FX") && !sdr_caps_has("CAPS SPEC", "FX"));
}

// Random bytes into every mode of the parser (lines, a stream, a payload expected): it never
// writes past its buffer (the sanitizers watch), and a good line after the noise is read.
static void test_fuzz()
{
    std::vector<uint8_t> buf(SDR_RX_BUF_MIN);
    for (int round = 0; round < 300; ++round) {
        sdr_rx_t rx;
        Got g;
        sdr_rx_init(&rx, buf.data(), buf.size());
        std::string s;
        int kind = round % 3;
        if (kind == 1) {
            sdr_rx_expect_stream(&rx);
            s = "SPEC 256 80000000 256 2412\n";
        } else if (kind == 2) {
            sdr_rx_expect_data(&rx, 16);
            s = "DATA 300 0badf00d 9\n";
        }
        size_t len = rnd() % 9000;
        for (size_t i = 0; i < len; ++i) {
            uint32_t v = rnd();
            // now and then a magic, a newline or an end line, to reach every path
            if (v % 97 == 0) s += "SPC1";
            else if (v % 89 == 0) s += "SPS1";
            else if (v % 79 == 0) s += "BAT ";
            else if (v % 73 == 0) s += "BAT {\"mv\":3900}\n";
            else if (v % 83 == 0) s += "SPECEND 0 0 1 1 1 0 0 1 0 0 1 1\n";
            else if (v % 31 == 0) s += '\n';
            else s += (char)(v >> 8);
        }
        feed_pieces(&rx, s, &g, 1 + rnd() % 3000);
        // whatever state it is left in, the end of a stream and a line get it back
        s = "\nSPECEND 0 0 1 1 1 0 0 1 0 0 1 1\nSYNC 4242\n";
        if (rx.mode == SDR_RX_DATA || rx.mode == SDR_RX_SKIP) s = std::string(rx.need, 'x') + s;
        feed_pieces(&rx, s, &g, 50);
        CHECK(!g.lines.empty() && g.lines.back() == "SYNC 4242");
    }
}

// START? and the session's open: SYNC every 50 ms while the C5 comes up into ESP-SDR, each step
// stamped once, START? answered in the hello, and the one line the S3 prints from them.
static void test_parse_start()
{
    char o[112];
    CHECK(sdr_parse_start("START main 295 nvs 9", o, sizeof o) && !strcmp(o, "main 295 nvs 9"));
    CHECK(sdr_parse_start("START  main 295  nvs 9 \r", o, sizeof o) && !strcmp(o, "main 295 nvs 9"));
    CHECK(!sdr_parse_start("START", o, sizeof o) && !o[0]);
    CHECK(!sdr_parse_start("START ", o, sizeof o) && !o[0]);
    CHECK(!sdr_parse_start("STARTX main 1", o, sizeof o) && !o[0]);
    CHECK(!sdr_parse_start("ERR command", o, sizeof o) && !o[0]);
    CHECK(!sdr_parse_start("START main 2;rm", o, sizeof o) && !o[0]);    // only names, numbers, spaces
    CHECK(!sdr_parse_start("START Main 1", o, sizeof o) && !o[0]);
    CHECK(!sdr_parse_start(nullptr, o, sizeof o) && !o[0]);
    char small[12];
    CHECK(sdr_parse_start("START main 295 nvs 9", small, sizeof small) && !strcmp(small, "main 295"));   // whole words
}

static uint32_t sum_steps(const char *text)
{
    // "open N ms: a 1, b c 2 (3 SYNC), ...; ESP-SDR ...": the steps' ms, each the number after a name
    std::string t(text);
    size_t colon = t.find(':'), semi = t.find(';');
    std::string body = t.substr(colon + 1, semi == std::string::npos ? std::string::npos : semi - colon - 1);
    uint32_t sum = 0;
    size_t at = 0;
    while (at < body.size()) {
        size_t end = body.find(", ", at);
        std::string item = body.substr(at, end == std::string::npos ? std::string::npos : end - at);
        size_t paren = item.find(" (");
        if (paren != std::string::npos) item = item.substr(0, paren);
        size_t sp = item.rfind(' ');
        if (sp != std::string::npos && item.find("s old") == std::string::npos && item.find("asked") == std::string::npos)
            sum += (uint32_t)strtoul(item.c_str() + sp + 1, nullptr, 10);
        if (end == std::string::npos) break;
        at = end + 2;
    }
    return sum;
}

static void test_client_open()
{
    {   // the Recon's ESP-SDR coming up 1.2 s after the client began: SYNC every 50 ms meanwhile
        Rig r;
        r.sim.fx_cap = r.sim.start_cap = true;
        r.sim.answers = false;
        sdrc_cfg_t cfg = { 2437, -1, 0, 2, 512, 1 };
        sdrc_config(&r.c, &cfg);
        sdrc_run(&r.c, true);
        const uint32_t t0 = r.ms;
        sdrc_begin(&r.c, r.ms);
        r.c.fast_ms = 3000;
        CHECK(r.c.t_begin == t0 && r.c.syncs == 1 && !r.c.t_found);
        while (r.ms - t0 < 1200) r.step(5);
        CHECK(r.c.syncs >= 24 && r.c.syncs <= 26);
        r.sim.answers = true;
        const uint32_t up = r.ms;
        CHECK(r.until(SDRC_STREAM, 2000, 5));
        CHECK(r.c.t_found > up && r.c.t_found - up <= 60);          // within one fast SYNC of being up
        CHECK(r.c.caps_start && r.count("START?") == 1);
        CHECK(!strcmp(r.c.start, "main 295 nvs 9 wifi 42 phy 309 radio 5 rx 52 usb 3 board 6 serve 3 line 36"));
        CHECK(r.c.t_hello >= r.c.t_found && r.c.t_spec >= r.c.t_hello && r.c.t_stream >= r.c.t_spec);
        for (int i = 0; i < 10 && !r.c.t_frame; ++i) r.step(5);
        CHECK(r.c.t_frame >= r.c.t_stream && r.frames > 0);
        // stamped once: a retune and a resync later move none of them
        const uint32_t found = r.c.t_found, spec = r.c.t_spec, frame = r.c.t_frame;
        cfg.mhz = 5785;
        sdrc_config(&r.c, &cfg);
        CHECK(r.until(SDRC_STOPPING, 5, 5));
        CHECK(r.until(SDRC_STREAM, 2000, 5));
        CHECK(r.c.t_found == found && r.c.t_spec == spec && r.c.t_frame == frame);

        // the open's line: the S3's steps, then the client's, then ESP-SDR's own
        sdrc_open_t o = {};
        o.start = o.look = t0 - 800;
        o.boot = t0 - 600;
        o.boot_ok = t0 - 500;
        o.line = r.c.t_frame + 10;
        o.shown = o.line + 20;
        char text[320], want[320];
        size_t n = sdrc_open_text(&o, &r.c, text, sizeof text);
        snprintf(want, sizeof want,
                 "open %u ms: look 200, boot 100, C5 up %u (%u SYNC), hello %u, setup %u, spec %u, frame %u, line 10, shown 20; "
                 "ESP-SDR main 295 nvs 9 wifi 42 phy 309 radio 5 rx 52 usb 3 board 6 serve 3 line 36",
                 (unsigned)(o.shown - o.start), (unsigned)(r.c.t_found - o.boot_ok), (unsigned)r.c.syncs,
                 (unsigned)(r.c.t_hello - r.c.t_found), (unsigned)(r.c.t_spec - r.c.t_hello),
                 (unsigned)(r.c.t_stream - r.c.t_spec), (unsigned)(r.c.t_frame - r.c.t_stream));
        CHECK(n == strlen(text) && !strcmp(text, want));
        if (strcmp(text, want)) printf("  got  %s\n  want %s\n", text, want);
        CHECK(sum_steps(text) == o.shown - o.start);                // the steps add up to the open
        // booted from the C5's last status: its age, no asking
        o.look = 0;
        o.start = o.boot;
        o.map_age = 12345;
        sdrc_open_text(&o, &r.c, text, sizeof text);
        CHECK(!strncmp(text, "open ", 5) && strstr(text, " ms: slots 12 s old, boot 100, C5 up ") != nullptr);
        CHECK(sum_steps(text) == o.shown - o.start);
        o.again = true;
        sdrc_open_text(&o, &r.c, text, sizeof text);
        CHECK(strstr(text, " ms: slots 12 s old, asked again, boot 100, C5 up ") != nullptr);
        // no screen: it ends at the first line
        o.shown = 0;
        sdrc_open_text(&o, &r.c, text, sizeof text);
        CHECK(strstr(text, ", line 10; ESP-SDR main 295") != nullptr && !strstr(text, "shown"));
        CHECK(sum_steps(text) == o.line - o.start);
        // a LOOK the C5 never answered (ESP-SDR looked for blind), a BOOT it never answered
        sdrc_open_t b = {};
        b.start = b.look = r.c.t_begin - 3000;
        b.line = o.line;
        sdrc_open_text(&b, &r.c, text, sizeof text);
        CHECK(strstr(text, " ms: look 3000 (no answer), C5 up ") != nullptr && sum_steps(text) == b.line - b.start);
        b.look = 0;
        b.boot = r.c.t_begin - 6000;
        b.start = b.boot;
        sdrc_open_text(&b, &r.c, text, sizeof text);
        CHECK(strstr(text, " ms: boot 6000 (no answer), C5 up ") != nullptr && sum_steps(text) == b.line - b.start);
        // nothing to say without a start; a small buffer never overrun
        sdrc_open_t z = {};
        CHECK(sdrc_open_text(&z, &r.c, text, sizeof text) == 0 && !text[0]);
        char small[24];
        n = sdrc_open_text(&o, &r.c, small, sizeof small);
        CHECK(n == strlen(small) && n < sizeof small && !strncmp(small, "open ", 5));
    }
    {   // without fast_ms, and after it: every 300 ms
        Rig r;
        r.sim.answers = false;
        sdrc_run(&r.c, true);
        const uint32_t t0 = r.ms;
        sdrc_begin(&r.c, r.ms);
        while (r.ms - t0 < 1200) r.step(5);
        CHECK(r.c.syncs >= 4 && r.c.syncs <= 6);
        Rig f;
        f.sim.answers = false;
        sdrc_run(&f.c, true);
        const uint32_t t1 = f.ms;
        sdrc_begin(&f.c, f.ms);
        f.c.fast_ms = 3000;
        while (f.ms - t1 < 3000) f.step(5);
        const unsigned fast = f.c.syncs;
        CHECK(fast >= 58 && fast <= 62);
        while (f.ms - t1 < 6000) f.step(5);
        CHECK(f.c.syncs - fast >= 9 && f.c.syncs - fast <= 11);
        CHECK(f.c.st == SDRC_SYNC);
    }
    {   // an ESP-SDR that says START in CAPS but refuses START?: nothing kept, the session goes on
        Rig r;
        r.sim.start_cap = r.sim.start_refused = true;
        sdrc_run(&r.c, true);
        sdrc_begin(&r.c, r.ms);
        CHECK(r.until(SDRC_STREAM, 2000, 5));
        CHECK(r.c.caps_start && r.count("START?") == 1 && !r.c.start[0] && r.c.resyncs == 0);
        CHECK(r.count("INFO") == 1 && r.count("SPEC ") == 1);
    }
}

int main()
{
    test_fuzz();
    test_crc_and_parsers();
    test_stream_parser();
    test_spectrum_math();
    test_bands();
    test_receivers();
    test_client_session();
    test_client_edges();
    test_fx_line();
    test_client_fx();
    test_parse_start();
    test_client_open();
    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
