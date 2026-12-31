/* usb_host_test.cpp - the Recon's USB-C as a host (lib/recon_shell/src/usb_host_link.cpp) and the SDR's Pluto behind
 * it (pluto_link.cpp), the real files, on a made-up port (usb_sim/): a Pluto, a mesh detect and other things
 * plugged in and pulled, in any order and at any moment. Each case is a Recon from power-up in a process of its
 * own, its tasks' turns drawn from a seed.
 *
 *   port       never taken from a computer; taken once there is none; given back to the console when the SDR is
 *              done and nothing is plugged in, and taken again; a plug in the moment of giving back
 *   receive    spectra of what was tuned, what the unit says of itself, its transmitter off
 *   pulled     the Pluto unplugged at each transfer: said at once, the next one works
 *   trouble    it hangs at each command, starts late, answers a request after its time
 *   node       a mesh detect's frames as before; it and the Pluto one after the other, either first
 *   others     a Pluto in its update mode, a keyboard, no memory, a library that does not start
 *   walks      all of it at random
 */
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>

#define PLT_RX 256
#include "Arduino.h"
#include "HWCDC.h"
#include "Preferences.h"
#include "mesh.h"
#include "pluto_link.h"
#include "usb_host_link.h"
#include "usb_sim/plugs.h"

static int *g;                                      /* checks, failures: shared with the cases' processes */
static const char *g_case = "";
static uint32_t g_seed;
static uint32_t g_only, g_walks = 120;              /* the test's arguments: one case's seed alone, with what it said; how many walks */
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        g[0]++;                                                                                                        \
        if (!(c)) {                                                                                                    \
            g[1]++;                                                                                                    \
            printf("FAIL %s:%d: %s, seed %u: ", __FILE__, __LINE__, g_case, g_seed);                                   \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static std::vector<std::vector<uint8_t>> g_mesh;
bool meshInjectUsbFrame(const uint8_t *f, uint8_t len, int8_t rssi, uint8_t ch)
{
    CHECK(rssi == -50 && ch == 4, "a frame's signal %d, channel %u", rssi, ch);
    g_mesh.push_back(std::vector<uint8_t>(f, f + len));
    return true;
}

/* ------------------------------------------------------------------ the SDR's side */
static plt_cfg_t g_cfg = { 433920000, 3000000, 40, 256 };
static plt_cfg_t g_before;
static uint32_t g_frames, g_wrong, g_empty;
static double g_lastFrame;
static double g_tone;                               /* a carrier on the air, Hz: every spectrum shows it where it is */
static uint32_t g_sent;                             /* spectra from a Pluto whose transmitter is on */
static bool g_freeze;                               /* after the next one its task does not get to run for a while */

static void useCfg(plt_cfg_t *c) { *c = g_cfg; }
static void useFrame(const uint8_t *code, unsigned n, int64_t lo, uint32_t fs, int top)
{
    g_frames++;
    g_lastFrame = sim::now;
    const bool is = lo == g_cfg.lo && fs == g_cfg.fs && n == g_cfg.n, was = lo == g_before.lo && fs == g_before.fs && n == g_before.n;
    if (!is && !was) g_wrong++;
    PlutoPlug *p = dynamic_cast<PlutoPlug *>(sim::plugged());
    if (p && p->f.tx) g_sent++;
    if (g_freeze) sim::freeze("pluto", 900000);
    g_freeze = false;
    if (top < 1) g_empty++;
    if (g_tone > 0 && fabs(g_tone - (double)lo) < fs * 0.45) {
        unsigned b = 0;
        for (unsigned k = 1; k < n; ++k)
            if (code[k] > code[b]) b = k;
        const double hz = (double)lo + ((double)b / n - 0.5) * fs;
        if (fabs(hz - g_tone) > 1.5 * fs / n) g_wrong++;
    }
}
static const pluto_use_t k_use = { useCfg, useFrame };

static void tune(double mhz, uint32_t fs, int gain = 40, int n = 256)
{
    g_before = g_cfg;
    g_cfg.lo = (int64_t)(mhz * 1e6);
    g_cfg.fs = fs;
    g_cfg.gain = (int16_t)gain;
    g_cfg.n = (uint16_t)n;
}

static const char *const k_ps[] = { "off", "port", "start", "run", "fail" };
static const char *const k_up[] = { "off", "pc", "wait", "none", "pluto", "dfu", "node", "other", "fail" };

/* the shell's loop */
static void loop1()
{
    usblink_tick();
    pluto_tick();
    delay(5 + sim::rnd(30));
}
static void runFor(double ms)
{
    const double end = sim::now + ms * 1000;
    while (sim::now < end) loop1();
}
static bool until(const std::function<bool()> &f, double ms)
{
    const double end = sim::now + ms * 1000;
    while (!f()) {
        if (sim::now >= end) return false;
        loop1();
    }
    return true;
}
static bool running() { return pluto_state() == PLS_RUN; }
#define UNTIL(f, ms, what)                                                                                             \
    CHECK(until([&] { return f; }, ms), "%s: after %d ms the Pluto is '%s' (%s), the port '%s'", what, (int)(ms),       \
          k_ps[pluto_state()], pluto_error(), k_up[usblink_port()])

static void console(const char *verb, const char *rest) { usblink_console(String(verb), String(rest)); }
static bool says(const char *t) { return sim::said.find(t) != std::string::npos; }

static void clean(FakePluto *f = nullptr)
{
    for (const std::string &w : sim::faults) CHECK(false, "%s", w.c_str());
    sim::faults.clear();
    if (f) {
        for (const std::string &w : f->misuse) CHECK(false, "the Pluto: %s", w.c_str());
        f->misuse.clear();
        CHECK(!f->txCal, "its transmitter calibrated %d times", f->txCal);
    }
    CHECK(!g_wrong, "%u of %u spectra are not what was tuned", g_wrong, g_frames);
    CHECK(!g_empty, "%u spectra of nothing", g_empty);
    CHECK(!g_sent, "%u spectra from a Pluto whose transmitter is on", g_sent);
}

/* it is so, and stays so */
static bool stays(const std::function<bool()> &f, double ms)
{
    return !until([&] { return !f(); }, ms);
}
static int mends()
{
    sim::said.clear();
    usblink_console(String("usblink"), String(""));
    const size_t k = sim::said.find("\"mends\":");
    return k == std::string::npos ? -1 : atoi(sim::said.c_str() + k + 8);
}

/* A case in a process of its own. */
static void run(const char *name, uint32_t seed, const std::function<void()> &f)
{
    if (g_only && seed != g_only) return;
    fflush(stdout);
    const pid_t p = fork();
    if (!p) {
        g_case = name;
        g_seed = seed;
        sim::start(seed);
        g_before = g_cfg;
        f();
        sim::stop();
        clean();
        if (g_only) printf("%s", sim::said.c_str());
        fflush(stdout);
        _exit(0);
    }
    int st = 0;
    waitpid(p, &st, 0);
    if (!WIFEXITED(st) || WEXITSTATUS(st)) {
        g[1]++;
        printf("FAIL the case '%s', seed %u, did not end well (status %d)\n", name, seed, st);
    }
}

/* ------------------------------------------------------------------ the cases */
static void t_port()
{
    run("nothing plugged in", 1, [] {
        runFor(2000);
        CHECK(sim::console() && usblink_port() == UHP_OFF, "the port taken with nobody asking");
        pluto_want(&k_use);
        CHECK(pluto_state() == PLS_PORT, "wanted: '%s'", k_ps[pluto_state()]);
        runFor(500);
        CHECK(usblink_port() == UHP_WAIT && sim::console(), "2.5 s after power-up: '%s'", k_up[usblink_port()]);
        UNTIL(usblink_port() == UHP_NONE, 1000, "nothing plugged in");
        CHECK(sim::host() && pluto_state() == PLS_PORT, "the port '%s'", k_ps[pluto_state()]);
        pluto_want(nullptr);
        CHECK(pluto_state() == PLS_OFF, "not wanted: '%s'", k_ps[pluto_state()]);
        UNTIL(sim::console(), 3000, "given back");
        CHECK(usblink_port() == UHP_OFF, "given back: '%s'", k_up[usblink_port()]);
        sim::pc = true;
        CHECK(HWCDC::isPlugged(), "a computer is not seen on the port that was given back");
        CHECK(sim::tasks() == 0, "%d tasks left", sim::tasks());
        CHECK(sim::restarts == 0, "it restarted");
    });
    run("a computer on it", 2, [] {
        sim::pc = true;
        runFor(5000);
        pluto_want(&k_use);
        runFor(20000);
        CHECK(sim::console() && usblink_port() == UHP_PC, "with a computer on it: '%s'", k_up[usblink_port()]);
        sim::pc = false;
        runFor(2500);
        CHECK(sim::console() && usblink_port() == UHP_WAIT, "2.5 s after the computer: '%s'", k_up[usblink_port()]);
        UNTIL(usblink_port() == UHP_NONE, 1000, "the computer gone");
        pluto_want(nullptr);
        UNTIL(sim::console(), 3000, "given back");
    });
    run("the computer long gone", 3, [] {
        sim::pc = true;
        runFor(3000);
        sim::pc = false;
        runFor(4000);
        pluto_want(&k_use);
        UNTIL(usblink_port() == UHP_NONE, 100, "no computer for 4 s");
    });
    run("again and again", 4, [] {
        PlutoPlug p;
        for (int k = 0; k < 6; ++k) {
            pluto_want(&k_use);
            UNTIL(sim::host(), 4000, "asked for");
            if (k & 1) {
                sim::plug(&p);
                UNTIL(running(), 3000, "plugged in");
            } else {
                runFor(sim::rnd(1500));
            }
            pluto_want(nullptr);
            runFor(sim::rnd(1000));
            if (k & 1) {
                UNTIL(sim::tasks() == 1, 1000, "closed");
                CHECK(sim::host() && usblink_port() == UHP_PLUTO, "a Pluto still there: '%s'", k_up[usblink_port()]);
                CHECK(!p.f.buf, "its samples still flow");
                sim::unplug();
            }
            UNTIL(sim::console(), 4000, "given back");
        }
        CHECK(sim::tasks() == 0, "%d tasks left", sim::tasks());
        clean(&p.f);
    });
    /* something plugged in around the moment the port goes back: found, or the console's, never a restart */
    for (int k = 0; k < 160; ++k)
        run("a plug as it goes back", 100 + (uint32_t)k, [k] {
            static PlutoPlug p;
            pluto_want(&k_use);
            UNTIL(sim::host(), 4000, "asked for");
            runFor(300);
            pluto_want(nullptr);
            sim::at(sim::now + 1560000 + k * 4000.0, [] { sim::plug(&p); });
            runFor(4000);
            CHECK(sim::console() || usblink_port() == UHP_PLUTO, "neither the console's nor the Pluto's: '%s'", k_up[usblink_port()]);
            clean();
            pluto_want(&k_use);
            UNTIL(running(), 6000, "asked for again");
            pluto_want(nullptr);
            runFor(500);
            sim::unplug();
            UNTIL(sim::console(), 4000, "given back");
            clean(&p.f);
        });
}

static void t_receive()
{
    run("receiving", 10, [] {
        PlutoPlug p;
        g_tone = 434.4e6;
        p.f.air.push_back({ g_tone, 1.5 });
        p.f.air.push_back({ 1090e6, 1.5 });
        pluto_want(&k_use);
        runFor(1000);
        sim::plug(&p);
        UNTIL(pluto_state() != PLS_PORT, 3000, "plugged in");
        UNTIL(running(), 2000, "plugged in");
        CHECK(usblink_port() == UHP_PLUTO, "the port '%s'", k_up[usblink_port()]);
        CHECK(says("\"event\":\"plugged\",\"what\":\"pluto\""), "not told: %s", sim::said.c_str());
        CHECK(!p.f.tx, "its transmitter is on");
        pluto_info_t i;
        pluto_info(&i);
        CHECK(i.known && i.txoff && i.lo == 70 && i.hi == 6000 && !strcmp(i.iiod, "0.25.v0.25"), "it says %d %d %u..%u '%s'", i.known, i.txoff,
              i.lo, i.hi, i.iiod);
        CHECK(i.bw_max == 56000000 && i.fs_max == 61440000 && i.g_min == 0 && i.g_max == 73, "it says %u %u %d..%d", i.bw_max, i.fs_max,
              i.g_min, i.g_max);
        const uint32_t f0 = g_frames;
        runFor(2000);
        const uint32_t per = (g_frames - f0) / 2;
        CHECK(per > 60, "%u spectra a second", per);
        /* another frequency, span, size and gain: the spectra follow */
        tune(1090, 20000000, 60, 1024);
        g_tone = 1090e6 + 0;
        p.f.air[1].hz = g_tone = 1091.5e6;
        runFor(1000);
        g_before = g_cfg;
        g_wrong = 0;
        runFor(1000);
        CHECK(running() && p.f.lo == 1090e6 && p.f.fs == 20e6 && p.f.gain == 60 && p.f.manual, "at %.0f, %.0f, %.0f dB", p.f.lo, p.f.fs, p.f.gain);
        tune(2437, 56000000, -1, 1024);
        g_tone = 0;
        runFor(500);
        pluto_info(&i);
        CHECK(i.g_max == 71 && !p.f.manual, "the gain at 2437 MHz: up to %d", i.g_max);
        pluto_stats_t s;
        pluto_stats(&s);
        CHECK(s.plugs == 1 && !s.errors && s.spectra == g_frames, "%u plugs, %u errors, %u spectra", s.plugs, s.errors, s.spectra);
        clean(&p.f);
    });
    run("an AD9363, plugged in first", 11, [] {
        PlutoPlug p;
        p.f.loMin = 325e6;
        p.f.loMax = 3.8e9;
        p.f.bwCap = 20e6;
        p.boot = 1.5e6;
        sim::plug(&p);
        runFor(3500);
        pluto_want(&k_use);
        UNTIL(running(), 3000, "there before it was asked for");
        pluto_info_t i;
        pluto_info(&i);
        CHECK(i.lo == 325 && i.hi == 3800 && i.bw_max == 20000000, "it says %u..%u, %u", i.lo, i.hi, i.bw_max);
        clean(&p.f);
    });
}

static const double k_tunes[] = { 433.92, 868, 2437 };

static void t_pulled()
{
    for (int k = 0; k < 70; ++k)
        run("pulled at a transfer", 1000 + (uint32_t)k, [k] {
            PlutoPlug p;
            tune(k_tunes[k % 3], k % 2 ? 20000000 : 3000000);
            pluto_want(&k_use);
            UNTIL(sim::host(), 4000, "asked for");
            sim::plug(&p);
            p.f.unplugAt = p.f.ops + k;
            UNTIL(!sim::plugged(), 4000, "never pulled");
            UNTIL(pluto_state() == PLS_PORT && usblink_port() == UHP_NONE, 400, "pulled");
            UNTIL(sim::tasks() == 1, 300, "pulled: its task ends");
            runFor(sim::rnd(600));
            g_before = g_cfg;
            sim::plug(&p);
            UNTIL(running(), 3000, "plugged in again");
            runFor(300);
            clean(&p.f);
            CHECK(!p.f.tx, "its transmitter is on");
            pluto_stats_t s;
            pluto_stats(&s);
            CHECK(s.plugs == 2, "%u plugs counted", s.plugs);
        });
    /* pulled while nothing was asked of it, and at any time at all */
    for (int k = 0; k < 60; ++k)
        run("pulled at a time", 2000 + (uint32_t)k, [] {
            PlutoPlug p;
            pluto_want(&k_use);
            UNTIL(sim::host(), 4000, "asked for");
            for (int j = 0; j < 4; ++j) {
                p.boot = sim::rnd(3) ? 0 : sim::rnd(900000);
                sim::plug(&p);
                sim::at(sim::now + sim::rnd(900000), [] { sim::unplug(); });
                runFor(1100);
                CHECK(pluto_state() == PLS_PORT, "gone: '%s'", k_ps[pluto_state()]);
            }
            p.boot = 0;
            sim::plug(&p);
            UNTIL(running(), 3000, "plugged in for good");
            clean(&p.f);
        });
}

static void t_trouble()
{
    for (int k = 0; k < 34; ++k)
        run("it hangs at a command", 3000 + (uint32_t)k, [k] {
            PlutoPlug p;
            pluto_want(&k_use);
            UNTIL(sim::host(), 4000, "asked for");
            p.f.quietAt = k;
            sim::plug(&p);
            UNTIL(p.f.hung || p.f.cmds > k, 9000, "never got that far");
            UNTIL(running() && !p.f.hung, 7500, "it hung");
            runFor(400);
            CHECK(running(), "it does not stay running");
            CHECK(mends() == 1, "its pipe mended %d times", mends());
            CHECK(!p.f.tx, "its transmitter is on");
            clean(&p.f);
        });
    run("it hangs while it runs", 3050, [] {
        PlutoPlug p;
        pluto_want(&k_use);
        sim::plug(&p);
        UNTIL(running(), 6000, "plugged in");
        for (int k = 0; k < 4; ++k) {
            p.f.quietAt = p.f.cmds;
            UNTIL(p.f.hung, 100, "it goes quiet");
            UNTIL(!running(), 2200, "quiet");
            CHECK(pluto_state() == PLS_START && usblink_port() == UHP_PLUTO, "quiet: '%s'", k_ps[pluto_state()]);
            UNTIL(running(), 3000, "it answers again");
        }
        clean(&p.f);
    });
    /* its task does not get to run while one Pluto is pulled and another plugged in: the new one is set up like
     * any, its transmitter off before a sample is taken */
    for (uint32_t s = 0; s < 40; ++s)
        run("another one unseen", 3060 + s, [] {
            PlutoPlug p, q;
            pluto_want(&k_use);
            sim::plug(&p);
            UNTIL(running(), 6000, "plugged in");
            if (sim::rnd(3)) {                      /* between two bursts, or at any moment */
                g_freeze = true;
                while (g_freeze) delay(1);
            } else {
                runFor(sim::rnd(50));
                sim::freeze("pluto", 900000);
            }
            sim::plug(&q);
            UNTIL(q.f.reads > 3 && running(), 2200, "the other one");
            runFor(500);
            CHECK(!q.f.tx, "the other one's transmitter is on");
            clean(&p.f);
            clean(&q.f);
        });
    run("it starts late", 3100, [] {
        PlutoPlug p;
        p.boot = 14e6;                              /* longer than a request is waited for */
        pluto_want(&k_use);
        UNTIL(sim::host(), 4000, "asked for");
        sim::plug(&p);
        UNTIL(pluto_state() == PLS_START, 1000, "plugged in");
        runFor(4000);
        CHECK(pluto_state() == PLS_START, "4 s after: '%s'", k_ps[pluto_state()]);
        UNTIL(pluto_state() == PLS_FAIL, 8000, "no answer");
        CHECK(pluto_error()[0], "it failed without a word");
        UNTIL(running(), 12000, "it came up");
        CHECK(!pluto_error()[0], "running, and an error: %s", pluto_error());
        clean(&p.f);
    });
    run("a pipe that takes long to open", 3105, [] {
        PlutoPlug p;
        p.f.openUs = 6e6;                           /* longer than a request is waited for */
        pluto_want(&k_use);
        UNTIL(sim::host(), 4000, "asked for");
        sim::plug(&p);
        runFor(9000);
        p.f.openUs = 2e6;
        UNTIL(running(), 12000, "it opens in two seconds");
        clean(&p.f);
    });
    run("pulled with a request out", 3101, [] {
        PlutoPlug p;
        p.boot = 60e6;
        pluto_want(&k_use);
        UNTIL(sim::host(), 4000, "asked for");
        for (int k = 0; k < 4; ++k) {
            sim::plug(&p);
            runFor(700 + k * 2300);
            sim::unplug();
            UNTIL(usblink_port() == UHP_NONE, 400, "pulled");
        }
        p.boot = 0;
        sim::plug(&p);
        UNTIL(running(), 3000, "a good one");
        clean(&p.f);
    });
    run("closed while it does not answer", 3102, [] {
        PlutoPlug p;
        p.boot = 60e6;
        pluto_want(&k_use);
        UNTIL(sim::host(), 4000, "asked for");
        sim::plug(&p);
        runFor(1500);
        pluto_want(nullptr);
        UNTIL(sim::tasks() == 1, 6000, "closed");
        pluto_want(&k_use);
        runFor(1000);
        pluto_want(nullptr);
        runFor(200);
        sim::unplug();
        UNTIL(sim::console(), 9000, "given back");
        clean(&p.f);
    });
    run("no radio in it", 3103, [] {
        PlutoPlug p;
        p.f.has_phy = false;
        pluto_want(&k_use);
        sim::plug(&p);
        UNTIL(pluto_state() == PLS_FAIL, 6000, "no radio");
        CHECK(strstr(pluto_error(), "radio"), "it says '%s'", pluto_error());
    });
    run("a refusal now and then", 3104, [] {
        PlutoPlug p;
        pluto_want(&k_use);
        sim::plug(&p);
        UNTIL(running(), 6000, "plugged in");
        for (int k = 0; k < 8; ++k) {
            p.f.refuseRead = 1 + (int)sim::rnd(3);
            runFor(5000);
            CHECK(running(), "after refusals: '%s'", k_ps[pluto_state()]);
        }
        clean(&p.f);
    });
}

static std::vector<std::vector<uint8_t>> frames(int n, int from = 0)
{
    std::vector<std::vector<uint8_t>> v;
    for (int k = 0; k < n; ++k) {
        std::vector<uint8_t> f;
        for (int b = 0; b < 12 + (k * 37) % 200; ++b) f.push_back((uint8_t)(b * 7 + k + from));
        v.push_back(f);
    }
    return v;
}

/* the mesh's frames are the node's, in its order, none twice; what was on its way when it was pulled is missing */
static bool inOrder(const std::vector<std::vector<uint8_t>> &give)
{
    size_t k = 0;
    for (const std::vector<uint8_t> &f : g_mesh) {
        while (k < give.size() && give[k] != f) ++k;
        if (k++ >= give.size()) return false;
    }
    return true;
}

static void t_node()
{
    for (uint32_t s = 0; s < 8; ++s)
        run("a node, then the Pluto", 4000 + s, [] {
            NodePlug n;
            PlutoPlug p;
            n.give = frames(300);
            console("usblink", "on");
            UNTIL(sim::host(), 4000, "usblink on");
            CHECK(says("OK usblink on"), "usblink on: %s", sim::said.c_str());
            sim::plug(&n);
            UNTIL(says("\"event\":\"linked\",\"node\":\"A1B2C3\",\"kind\":\"test node\""), 3000, "a node plugged in");
            runFor(4000);
            const size_t before = g_mesh.size();
            CHECK(before > 40 && std::equal(g_mesh.begin(), g_mesh.end(), n.give.begin()), "%zu frames, or not the node's", before);
            CHECK(usblink_port() == UHP_NODE, "a node on it: '%s'", k_up[usblink_port()]);
            /* the SDR asks for the port while the node is on it: the node stays, the SDR is told */
            pluto_want(&k_use);
            runFor(3000);
            CHECK(pluto_state() == PLS_PORT && usblink_port() == UHP_NODE, "'%s', the port '%s'", k_ps[pluto_state()], k_up[usblink_port()]);
            CHECK(g_mesh.size() > before + 20, "the node's frames stopped: %zu", g_mesh.size());
            CHECK(n.asks >= 2, "asked %u times in 10 s", n.asks);
            sim::unplug();
            UNTIL(usblink_port() == UHP_NONE, 300, "the node pulled");
            const size_t had = g_mesh.size();
            sim::plug(&p);
            UNTIL(running(), 3000, "the Pluto after the node");
            runFor(1000);
            CHECK(g_mesh.size() == had, "frames from a Pluto");
            sim::unplug();
            runFor(sim::rnd(400));
            sim::plug(&n);
            UNTIL(usblink_port() == UHP_NODE, 1000, "the node after the Pluto");
            runFor(4000);
            CHECK(g_mesh.size() > had + 40 && inOrder(n.give), "%zu frames after %zu, or not the node's", g_mesh.size(), had);
            pluto_want(nullptr);
            CHECK(stays([] { return sim::host(); }, 9000), "the port given back with usblink on");
            CHECK(!sim::restarts, "it restarted");
            console("usblink", "off");
            CHECK(sim::restarts == 1, "usblink off did not give the port back");
            clean(&p.f);
        });
    run("usblink on and off without it", 4100, [] {
        sim::pc = true;
        console("usblink", "on");
        runFor(5000);
        console("usblink", "off");
        sim::pc = false;
        runFor(6000);
        CHECK(sim::console() && !sim::restarts, "taken, or a restart");
        console("usblink", "");
        CHECK(says("USBLINK {\"role\":\"recon\",\"on\":0,\"sdr\":0,\"state\":\"off\""), "its state: %s", sim::said.c_str());
        console("usblink", "maybe");
        CHECK(says("ERR usage"), "a wrong word taken");
    });
    run("usblink kept", 4101, [] {
        Preferences q;
        q.begin("usblink", false);
        q.putBool("on", true);
        NodePlug n;
        n.give = frames(20);
        sim::plug(&n);
        UNTIL(g_mesh.size() == 20, 9000, "on since the last power-up");
        /* the SDR comes and goes: the port stays the node's */
        pluto_want(&k_use);
        runFor(1000);
        pluto_want(nullptr);
        runFor(6000);
        CHECK(sim::host() && usblink_port() == UHP_NODE && !sim::restarts, "the node's port went with the SDR");
        sim::unplug();
        CHECK(stays([] { return sim::host(); }, 9000), "the port went with the node");
    });
    run("the SDR's, then usblink on and off", 4102, [] {
        pluto_want(&k_use);
        UNTIL(sim::host(), 4000, "asked for");
        console("usblink", "on");
        pluto_want(nullptr);
        CHECK(stays([] { return sim::host(); }, 9000), "usblink on, and the port given back");
        console("usblink", "off");
        CHECK(sim::restarts == 1, "usblink off: no restart");
    });
}

static void t_others()
{
    run("in its update mode", 5000, [] {
        static DeadPlug d(PLT_VID, PLT_PID_DFU, dfuDesc()), k(0x1234, 0x5678, otherDesc());
        PlutoPlug p;
        pluto_want(&k_use);
        sim::plug(&d);
        UNTIL(usblink_port() == UHP_DFU, 5000, "a Pluto in its update mode");
        CHECK(pluto_state() == PLS_PORT, "'%s'", k_ps[pluto_state()]);
        sim::plug(&k);
        UNTIL(usblink_port() == UHP_OTHER, 2000, "a keyboard");
        sim::plug(&p);
        UNTIL(running(), 3000, "the Pluto at last");
        clean(&p.f);
    });
    for (int k = 1; k < 4; ++k)
        run("no memory for its transfers", 5010 + (uint32_t)k, [k] {
            PlutoPlug p;
            sim::noXfer = k;
            pluto_want(&k_use);
            sim::plug(&p);
            UNTIL(usblink_port() == UHP_FAIL, 5000, "no memory");
            CHECK(pluto_state() == PLS_PORT, "'%s'", k_ps[pluto_state()]);
            runFor(500);
            sim::noXfer = 0;
            sim::unplug();
            UNTIL(usblink_port() == UHP_NONE, 500, "pulled");
            sim::plug(&p);
            UNTIL(running(), 3000, "with memory again");
            clean(&p.f);
        });
    run("no PSRAM", 5020, [] {
        PlutoPlug p;
        sim::noPsram = true;
        pluto_want(&k_use);
        sim::plug(&p);
        UNTIL(pluto_state() == PLS_FAIL, 5000, "no PSRAM");
        CHECK(strstr(pluto_error(), "memory"), "it says '%s'", pluto_error());
        sim::noPsram = false;
        UNTIL(running(), 3000, "with PSRAM again");
        clean(&p.f);
    });
    run("the library does not start", 5021, [] {
        PlutoPlug p;
        sim::noInstall = 1;
        pluto_want(&k_use);
        sim::plug(&p);
        UNTIL(usblink_port() == UHP_FAIL, 5000, "the library");
        runFor(2000);
        CHECK(usblink_port() == UHP_FAIL && sim::console(), "'%s'", k_up[usblink_port()]);
        pluto_want(nullptr);
        runFor(1000);
        CHECK(usblink_port() == UHP_OFF, "not asked for: '%s'", k_up[usblink_port()]);
        pluto_want(&k_use);
        UNTIL(running(), 5000, "asked for again");
        clean(&p.f);
    });
    run("the library does not start twice", 5022, [] {
        PlutoPlug p;
        sim::noInstall = 2;
        pluto_want(&k_use);
        sim::plug(&p);
        UNTIL(usblink_port() == UHP_FAIL, 5000, "the library");
        UNTIL(running(), 12000, "tried again by itself");
        CHECK(sim::said.find("would not start") == sim::said.rfind("would not start"), "said more than once: %s", sim::said.c_str());
        clean(&p.f);
    });
    for (int k = 0; k < 2; ++k)
        run("no task", 5030 + (uint32_t)k, [k] {
            PlutoPlug p;
            sim::noTask = 1;                        /* the port's */
            pluto_want(&k_use);
            sim::plug(&p);
            if (k) {                                /* the Pluto's own, the first time */
                sim::noTask = 0;
                UNTIL(sim::host(), 5000, "asked for");
                sim::noTask = 1;
            }
            UNTIL(running(), 12000, "with tasks again");
            clean(&p.f);
        });
}

/* Anything at any time; then it is left in peace, and has to be as asked for. */
static void t_walks()
{
    for (uint32_t s = 0; s < g_walks; ++s)
        run("a walk", 6000 + s, [] {
            static PlutoPlug p;
            static NodePlug n;
            static DeadPlug d(PLT_VID, PLT_PID_DFU, dfuDesc()), k(0x1234, 0x5678, otherDesc());
            p.lag = 12000;
            n.give = frames(60);
            bool want = false, on = false;
            for (int j = 0; j < 45; ++j) {
                switch (sim::rnd(12)) {
                case 0:
                case 1:
                    want = !want;
                    pluto_want(want ? &k_use : nullptr);
                    break;
                case 2:
                    on = !on;
                    console("usblink", on ? "on" : "off");
                    break;
                case 3:
                case 4:
                case 5:
                    if (!sim::pc) {
                        p.boot = sim::rnd(4) ? 0 : sim::rnd(6000000);
                        p.f.quietAt = sim::rnd(5) ? -1 : p.f.cmds + (int)sim::rnd(40);
                        sim::plug(&p);
                        if (!sim::rnd(3)) p.f.unplugAt = p.f.ops + (int)sim::rnd(120);
                    }
                    break;
                case 6:
                    if (!sim::pc) sim::plug(&n);
                    break;
                case 7:
                    if (!sim::pc) sim::plug(sim::rnd(2) ? (sim::Dev *)&d : &k);
                    break;
                case 8:
                case 9:
                    sim::unplug();
                    break;
                case 10:
                    if (!sim::host() && !sim::plugged()) sim::pc = !sim::pc;
                    break;
                default:
                    tune(k_tunes[sim::rnd(3)], sim::rnd(2) ? 20000000 : 3000000);
                    g_wrong = 0;                    /* two changes within a burst: only the last one before is kept */
                    break;
                }
                if (sim::restarts) break;           /* usblink off: the next power-up's */
                const double ms = sim::rnd(4) ? sim::rnd(700) : sim::rnd(6000);
                sim::at(sim::now + sim::rnd((uint32_t)ms + 1) * 1000.0, [] {
                    if (!sim::rnd(6)) sim::unplug();
                });
                runFor(ms);
                if (sim::host() && sim::pc) CHECK(false, "the port taken from a computer");
            }
            g_wrong = 0;
            if (sim::restarts) {
                clean();
                return;
            }
            sim::pc = false;
            p.boot = 0;
            p.f.quietAt = -1;
            p.f.unplugAt = -1;
            g_before = g_cfg;
            sim::plug(&p);
            pluto_want(&k_use);
            UNTIL(running(), 15000, "left in peace");
            pluto_want(nullptr);
            if (on) sim::restarts = 0;
            runFor(300);
            sim::unplug();
            if (on) {
                runFor(6000);
                CHECK(sim::host(), "usblink on, and the port given back");
            } else {
                UNTIL(sim::console(), 8000, "closed and pulled");
                CHECK(sim::tasks() == 0, "%d tasks left", sim::tasks());
            }
            clean(&p.f);
        });
}

int main(int argc, char **argv)
{
    if (argc > 1) g_only = (uint32_t)atoi(argv[1]);
    if (argc > 2) g_walks = (uint32_t)atoi(argv[2]);
    g = (int *)mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    t_port();
    t_receive();
    t_pulled();
    t_trouble();
    t_node();
    t_others();
    t_walks();
    printf("%s: %d checks, %d failed\n", g[1] ? "FAILED" : "ok", g[0], g[1]);
    return g[1] ? 1 : 0;
}
