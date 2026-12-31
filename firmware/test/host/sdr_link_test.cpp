/* sdr_link_test.cpp - the SDR's service (lib/recon_shell/src/sdr_link.cpp) and both its receivers, the real files:
 * the C5 with ESP-SDR on it (fake_espsdr.h) at the end of the board's link, and a PlutoSDR (fake_pluto.h) on the
 * display's USB-C (usb_sim/, usb_host_link.cpp, pluto_link.cpp). Each case is a Recon from power-up in a process of
 * its own, its tasks' turns drawn from a seed. What is looked at is what a person would see: the picture's columns,
 * the state's words, the phone's lines.
 *
 *   c5         as before the Pluto: its picture, its sweep, given back; the USB-C never taken
 *   pluto      nothing plugged in, plugged in, the picture; the C5 never asked for anything
 *   tuned      each kind of place: the carrier in its column; a scroll; gain, span, bins, detector
 *   sweeps     each of the Pluto's: both ends and the middle in their place, the phone's lines
 *   unit       one that hears 325 to 3800 MHz, 20 at once: said, and kept to; then another
 *   switched   from one receiver to the other at any moment: neither's picture in the other's, the C5 back scanning
 *   phone      its lines: JSON, as often as asked, none during an update or ahead of a slow link
 *   others     kept in NVS, a watch, no memory, a computer on the port, a C5 left in ESP-SDR
 *   app        a session as the phone's view has it: what `sdr_link_test 0 200` prints is the app's
 *              test/sdr_pluto_console.txt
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
#include "ArduinoJson.h"
#include "HWCDC.h"
#include "Preferences.h"
#include "c5_ota.h"
#include "fake_espsdr.h"
#include "map_tiles.h"
#include "mesh.h"
#include "pluto_link.h"
#include "rb_ble.h"
#include "sdr_bands.h"
#include "sdr_link.h"
#include "shell.h"
#include "usb_host_link.h"
#include "usb_sim/plugs.h"

static int *g;                                      /* checks, failures, the slowest retune's ms: shared with the cases */
static const char *g_case = "";
static uint32_t g_seed;
static uint32_t g_only, g_walks = 40;               /* the test's arguments: one case's seed alone, with what it said; how many walks */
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

/* ------------------------------------------------------------------ the C5, and what else the service calls */
static struct {
    Sim esp;
    int slot = 1;                                   /* what it runs: 0 C5VRX, 1 its scanner, 2 ESP-SDR */
    double upAt = 0;                                /* it restarts until then */
    double due = 0;                                 /* its next frame */
    bool begun = false;
    std::string bytes, status;                      /* on their way to the S3; its last status */
    double statusAt = -1, doneAt = -1;
    int pending = -1, done = -1;
    int asked = 0;                                  /* what the SDR wanted of it: a query, a boot, its link */
    bool own() const { return slot != 2 && sim::now >= upAt; }
    bool sdr() const { return slot == 2 && sim::now >= upAt; }
    void start(int s)
    {
        slot = s;
        upAt = sim::now + 700000;
        esp = Sim();
        esp.now = sim::now / 1e6;
        bytes.clear();
        begun = false;
    }
    void take()
    {
        bytes += esp.out;
        esp.out.clear();
        if (esp.rebooted) start(1);
    }
} c5;

static shell_link_sink_t g_sink;
static bool g_self, g_ota, g_ble, g_full;

static void c5Tick()
{
    sim::at(sim::now + 2000, c5Tick);
    if (!c5.sdr()) return;
    int k = 0;
    if (!c5.esp.streaming) {
        c5.begun = false;
    } else if (!c5.begun) {
        c5.begun = true;
        c5.due = sim::now + 30000;                  /* a retune's calibrations */
    } else {
        for (; c5.due <= sim::now; ++k) c5.due += (c5.esp.bins + 32) * 5.0;     /* 2 Mbaud */
    }
    c5.esp.run(0.002, k);
    c5.take();
}

void shell_link_divert(shell_link_sink_t s, uint32_t baud)
{
    if (s) c5.asked++;
    CHECK(!s || baud == 2000000u, "ESP-SDR's link at %u baud", (unsigned)baud);
    g_sink = s;
    g_self = false;
    c5.bytes.clear();
}
bool shell_link_diverted(void) { return g_sink != nullptr; }
void shell_link_hold_rate(uint32_t) {}
void shell_link_raw(const uint8_t *d, int n)
{
    CHECK(g_sink, "bytes for ESP-SDR on the scanner's link");
    if (!c5.sdr()) return;
    c5.esp.rx(d, (size_t)n);
    c5.take();
}
void shell_link_self_read(bool on) { g_self = on; }
int shell_link_read(uint8_t *b, int n, uint32_t ms)
{
    sim::wait([] { return !c5.bytes.empty(); }, ms * 1000.0);
    const int k = std::min(n, (int)c5.bytes.size());
    memcpy(b, c5.bytes.data(), (size_t)k);
    c5.bytes.erase(0, (size_t)k);
    return k;
}
static void c5Ask()
{
    if (g_sink) return;
    sim::at(sim::now + 20000, [] {
        if (!c5.own()) return;
        char t[200];
        snprintf(t, sizeof t,
                 "{\"run\":%d,\"s0\":{\"kind\":\"reconvrx\",\"app\":\"c5vrx3\"},\"s1\":{\"kind\":\"reconrid\",\"app\":\"recon\"},"
                 "\"s2\":{\"kind\":\"\",\"app\":\"esp_sdr\"}}",
                 c5.slot);
        c5.status = t;
        c5.statusAt = sim::now;
    });
}
void c5OtaQuery()
{
    c5.asked++;
    c5Ask();
}
bool c5OtaStatus(char *out, size_t n, uint32_t *age)
{
    if (c5.statusAt < 0) return false;
    snprintf(out, n, "%s", c5.status.c_str());
    *age = (uint32_t)((sim::now - c5.statusAt) / 1000);
    return true;
}
void c5OtaBootAuto(uint8_t s)
{
    c5.asked++;
    c5.pending = s;
    c5.statusAt = -1;
    if (!c5.own() || g_sink) return;
    sim::at(sim::now + 15000, [s] {
        c5.done = s;
        c5.doneAt = sim::now;
        c5.pending = -1;
        sim::at(sim::now + 300000, [s] { c5.start(s); });
    });
}
int c5OtaBootPending() { return c5.pending; }
void c5OtaBootCancel() { c5.pending = -1; }
int c5OtaBootDoneSlot() { return c5.done; }
uint32_t c5OtaBootDoneAge() { return c5.doneAt < 0 ? UINT32_MAX : (uint32_t)((sim::now - c5.doneAt) / 1000); }
const char *c5OtaBootError() { return ""; }
bool c5OtaBusy() { return false; }
uint8_t c5OtaPhase(uint32_t *, uint32_t *, const char **) { return 0; }
bool c5OtaStart(uint8_t *, uint32_t, const uint8_t *, String &) { return false; }
bool c5OtaIsC5Image(const uint8_t *, uint32_t) { return false; }
bool otaStaging() { return g_ota; }
bool map_sd_ready(void) { return false; }
bool rb_ble_connected(void) { return g_ble; }
size_t rb_ble_room(void) { return g_full ? 200 : 8000; }
bool meshInjectUsbFrame(const uint8_t *, uint8_t, int8_t, uint8_t) { return true; }

uint8_t shell_info[LINK_INFO_LEN];
bool shell_have_info;
uint32_t shell_info_ms, shell_last_good_ms, shell_link_heard_ms;
uint16_t ui_accent_px;
void shell_link_command(uint8_t, uint8_t) {}
void shell_toast(const char *, uint16_t, uint32_t) {}
void shell_spi_lock(void) {}
void shell_spi_unlock(void) {}

/* ------------------------------------------------------------------ the Recon's loop, and what it said */
static std::vector<std::string> g_said;             /* whole lines */
static std::vector<double> g_states;                /* when the state's lines came */
static bool g_usb;                                  /* the USB-C was the host library's at some time */

static void hear()
{
    size_t k;
    while ((k = sim::said.find('\n')) != std::string::npos) {
        const std::string l = sim::said.substr(0, k);
        sim::said.erase(0, k + 1);
        g_said.push_back(l);
        const size_t b = l.find(" {");
        if (l.compare(0, 3, "SDR") || b == std::string::npos) continue;
        JsonDocument d;
        CHECK(!deserializeJson(d, l.c_str() + b + 1), "not JSON: %s", l.c_str());
        if (b == 3) g_states.push_back(sim::now);
        if (b == 3) CHECK(d["srcs"].size() == 2 && *(d["r"] | ""), "a state without its receiver: %s", l.c_str());
    }
}
static void loop1()
{
    static double ask = 0;
    if (c5.own() && !g_sink) {
        shell_link_heard_ms = shell_last_good_ms = millis();
        c5.bytes.clear();
        if (sim::now >= ask) c5Ask();               /* c5_ota.cpp's own, every 30 s */
        if (sim::now >= ask) ask = sim::now + 30e6;
    } else if (g_sink && !g_self && !c5.bytes.empty()) {
        const std::string b = c5.bytes;
        c5.bytes.clear();
        g_sink((const uint8_t *)b.data(), (int)b.size());
    }
    usblink_tick();
    sdr_tick(g_seed==847);
    g_usb = g_usb || sim::host();
    hear();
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
static const char *const k_ph[] = { "off", "look", "noimage", "install", "boot", "find", "run", "usb", "leave", "back", "fail", "probe", "plug", "start" };
#define UNTIL(f, ms, what)                                                                                             \
    CHECK(until([&] { return f; }, ms), "%s: after %d ms it is '%s' (%s %s), the C5 '%s' in slot %d", what, (int)(ms),  \
          k_ph[sdr_phase()], sdr_phase_text(), sdr_error(), k_ph[sdr_c5_phase()], c5.slot)

/* a verb of the console: its answer (the first line it said) */
static std::string verb(const char *rest)
{
    hear();
    const size_t was = g_said.size();
    sdr_console(String(rest));
    hear();
    return g_said.size() > was ? g_said[was] : "";
}
static void ok(const char *rest)
{
    const size_t was = g_said.size();
    const std::string a = verb(rest);
    bool yes = false;                               /* what it began or ended may be said first */
    for (size_t k = was; k < g_said.size(); ++k) yes = yes || !g_said[k].compare(0, 7, "OK sdr ");
    CHECK(yes, "'sdr %s': %s", rest, a.c_str());
}
static void err(const char *rest)
{
    const std::string a = verb(rest);
    CHECK(!a.compare(0, 3, "ERR"), "'sdr %s': %s", rest, a.c_str());
}
/* the newest line that starts with this, "" none */
static std::string last(const char *head)
{
    for (size_t k = g_said.size(); k-- > 0;)
        if (!g_said[k].compare(0, strlen(head), head)) return g_said[k];
    return "";
}
struct Json {
    JsonDocument d;
    explicit Json(const std::string &line)
    {
        const size_t b = line.find('{');
        CHECK(b != std::string::npos && !deserializeJson(d, line.c_str() + b), "no such line");
    }
};
static size_t count(const char *head, size_t from = 0)
{
    size_t n = 0;
    for (size_t k = from; k < g_said.size(); ++k) n += !g_said[k].compare(0, strlen(head), head);
    return n;
}

/* ------------------------------------------------------------------ the picture */
static bool columns(uint8_t *c) { return sdr_columns(c, nullptr, SDR_COLS); }
/* a frequency's level over the floor (2 a dB), its column and the two next to it; -1000 no picture */
static int level(double mhz)
{
    uint8_t c[SDR_COLS];
    if (!columns(c)) return -1000;
    const int at = (int)floor(((mhz - sdr_center_mhz()) / (sdr_span_hz() / 1e6) + 0.5) * SDR_COLS);
    int v = 0;
    for (int k = at - 1; k <= at + 1; ++k)
        if (k >= 0 && k < SDR_COLS && c[k] > v) v = c[k];
    return v - sdr_floor();
}
/* where the strongest is, MHz; -1 no picture */
static double strongest()
{
    uint8_t c[SDR_COLS];
    if (!columns(c)) return -1;
    const int b = (int)(std::max_element(c, c + SDR_COLS) - c);
    return sdr_center_mhz() + ((b + 0.5) / SDR_COLS - 0.5) * (sdr_span_hz() / 1e6);
}
static bool at(double mhz) { return fabs(strongest() - mhz) <= 2.0 * sdr_span_hz() / 1e6 / SDR_COLS && level(mhz) >= 30; }
/* the same from the phone's newest line: 128 columns */
static double phone_at(const std::string &line)
{
    Json j(line);
    const std::string b = j.d["d"] | "";
    static const char k64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<uint8_t> v;
    uint32_t w = 0;
    int bits = 0;
    for (char ch : b) {
        const char *p = strchr(k64, ch);
        if (!p || ch == '=') break;
        w = w << 6 | (uint32_t)(p - k64);
        bits += 6;
        if (bits >= 8) v.push_back((uint8_t)(w >> (bits -= 8)));
    }
    CHECK(v.size() == 128 && (j.d["n"] | 0) == 128, "%d columns for the phone", (int)v.size());
    if (v.empty()) return -1;
    const int best = (int)(std::max_element(v.begin(), v.end()) - v.begin());
    return (j.d["f"] | 0) + ((best + 0.5) / (double)v.size() - 0.5) * ((j.d["sr"] | 0.0) / 1e6);
}

/* ------------------------------------------------------------------ the cases' own */
static bool running() { return sdr_phase() == SDRP_RUN && sdr_streaming(); }
static PlutoPlug *pluto()                           /* one with a carrier in each place looked at below */
{
    PlutoPlug *p = new PlutoPlug;
    for (double f : { 98.9, 126.3, 434.6, 867.1, 927.4, 1091.2, 1273.0, 1575.9, 2425.0, 3306.1, 5769.0 }) p->f.air.push_back({ f * 1e6, 2.5 });
    return p;
}
static void clean(FakePluto *f = nullptr)
{
    for (const std::string &w : sim::faults) CHECK(false, "%s", w.c_str());
    sim::faults.clear();
    CHECK(sim::restarts == 0, "it restarted %d times", sim::restarts);
    if (!f) return;
    for (const std::string &w : f->misuse) CHECK(false, "the Pluto: %s", w.c_str());
    f->misuse.clear();
    CHECK(!f->txCal, "its transmitter calibrated %d times", f->txCal);
}
/* the Pluto asked for and there */
static void opened(PlutoPlug *p)
{
    ok("source pluto");
    ok("on 600");
    sim::plug(p);
    UNTIL(running(), 9000, "the Pluto opened");
    CHECK(!p->f.tx, "spectra from a Pluto whose transmitter is on");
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
        rnd_state = seed * 7919u + 1;
        sim::start(seed);
        sim::at(sim::now + 2000, c5Tick);
        f();
        hear();
        sim::stop();
        clean();
        for (size_t k = 16; k < g_states.size(); ++k)               /* each goes to the phone too */
            CHECK(g_states[k] - g_states[k - 16] > 2e6, "16 lines of its state in %.1f s", (g_states[k] - g_states[k - 16]) / 1e6);
        if (g_only)
            for (const std::string &l : g_said) printf("%s\n", l.c_str());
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

/* ------------------------------------------------------------------ the C5 */
static void t_c5()
{
    run("Wardrive never starts SDR and borrows only existing warm time", 847, [] {
        runFor(3000);
        CHECK(!sdr_cell_idle(true) && c5.own(), "idle scan must not boot SDR");
        sdr_want(SDR_BY_SCREEN,true);
        UNTIL(c5.slot==2,6000,"SDR boot");
        c5.esp.cell_cap=true;
        UNTIL(running(),6000,"SDR ready");
        CHECK(!sdr_cell_idle(true),"borrowed active receiver");
        sdr_want(SDR_BY_SCREEN,false);
        CHECK(sdr_cell_idle(true),"missed warm interval");
        int pci=-1,p,s;
        UNTIL(sdr_cell_poll(2355000,-1,&pci,&p,&s)==1,1200,"warm CELL response");
        CHECK(pci==333 && !sdr_wanted(),"borrower took ownership");
        sdr_want(SDR_BY_SCREEN,true);
        UNTIL(running(),1500,"SDR preempts CELL");
        sdr_want(SDR_BY_SCREEN,false);
        CHECK(sdr_cell_idle(true),"second interval");
        runFor(4200);
        CHECK(!sdr_cell_idle(true),"late capture allowed");
        UNTIL(c5.own() && sdr_c5_phase()==SDRP_OFF,5000,"no extended lease");
    });
    run("CELL captures, releases and returns to SDR", 845, [] {
        runFor(3000);
        CHECK(sdr_cell_begin(), "CELL unavailable");
        UNTIL(c5.slot == 2,6000,"SDR boot");
        c5.esp.cell_cap=true;
        int pci=-1,p=0,s=0;
        UNTIL(sdr_cell_poll(2355000,-1,&pci,&p,&s)==1,6000,"CELL response");
        CHECK(pci==333 && p==62 && s==81 && !c5.esp.streaming,"CELL response or ownership");
        sdr_cell_end();
        sdr_want(SDR_BY_SCREEN,true);
        UNTIL(running(),6000,"immediate return from CELL to SDR");
        sdr_want(SDR_BY_SCREEN,false);
        UNTIL(c5.own() && sdr_c5_phase()==SDRP_OFF,12000,"C5 released");
    });
    run("CELL with old firmware", 846, [] {
        runFor(3000);
        CHECK(sdr_cell_begin(), "CELL unavailable");
        int pci,p,s;
        UNTIL(sdr_cell_poll(2355000,0,&pci,&p,&s)==-1,6000,"old firmware warning");
        sdr_cell_end();
        UNTIL(c5.own() && sdr_c5_phase()==SDRP_OFF,12000,"C5 released");
    });
    run("the C5, as before", 1, [] {
        runFor(3000);
        CHECK(sdr_source() == SDR_SRC_C5 && sdr_phase() == SDRP_OFF, "it starts with '%s', %s", sdr_src_id(sdr_source()), k_ph[sdr_phase()]);
        ok("on 600");
        UNTIL(running(), 6000, "opened");
        CHECK(c5.slot == 2 && sdr_live() && sdr_wanted(), "the C5 is in slot %d", c5.slot);
        UNTIL(at(2442), 1000, "a carrier 5 MHz over 2437");
        CHECK(sdr_span_hz() == 80000000u && sdr_center_mhz() == 2437, "%u MHz round %u", (unsigned)(sdr_span_hz() / 1000000u), sdr_center_mhz());
        runFor(1000);
        {
            Json s(verb(""));
            CHECK(!strcmp(s.d["r"] | "", "c5") && !strcmp(s.d["st"] | "", "run") && s.d["usbc"].isNull() && s.d["rx"].isNull(), "its state: %s",
                  last("SDR ").c_str());
        }
        err("rate 7");
        ok("rate 20");
        UNTIL(sdr_span_hz() == 20000000u && at(2442), 1500, "20 MHz");
        ok("goto 4950 40");
        UNTIL(sdr_span_hz() == 40000000u && at(4955), 1500, "4950 MHz, 40 wide");
        err("goto 98");
        ok("goto 500");
        CHECK(sdr_mhz() == k_sdr_c5.lo, "500 MHz on the C5: %u", sdr_mhz());
        err("band adsb");
        ok("band mon58");
        UNTIL(sdr_sweep_pass_ms() > 0, 8000, "a sweep");
        runFor(sdr_sweep_pass_ms() + 200);
        for (unsigned f = 5665; f < 5925; f += 20) CHECK(level(f) > 30, "%u MHz in the sweep: %d over the floor", f, level(f));
        ok("off");
        UNTIL(c5.own() && sdr_c5_phase() == SDRP_OFF, 12000, "given back");
        CHECK(!g_sink && !sdr_live(), "its link is still ESP-SDR's");
        CHECK(!g_usb && sim::console() && pluto_state() == PLS_OFF && sim::tasks() == 1, "the USB-C was taken, or a task is left (%d)", sim::tasks());
    });
    /* left in ESP-SDR by a restart of the display, the Pluto picked: found, and sent back to its scanner */
    run("a C5 left in ESP-SDR, the Pluto in use", 2, [] {
        PlutoPlug *p = pluto();
        c5.start(2);
        opened(p);
        runFor(3000);
        bool held = true;
        UNTIL((held = held && running() && at(2425), c5.own()), 60000, "its C5 sent back");
        CHECK(held, "the Pluto's picture did not stay");
        UNTIL(!g_sink && sdr_c5_phase() == SDRP_OFF, 12000, "the C5 left alone again");
        CHECK(running() && at(2425), "the Pluto's picture after it: %.1f MHz", strongest());
        clean(&p->f);
    });
}

/* ------------------------------------------------------------------ the Pluto */
static void t_pluto()
{
    run("the Pluto", 10, [] {
        PlutoPlug *p = pluto();
        p->boot = 25e6;                             /* it has just been given its power */
        runFor(3000);
        const int was = c5.asked;
        ok("source pluto");
        CHECK(sdr_phase() == SDRP_OFF && sim::console(), "picked, not yet wanted: '%s'", k_ph[sdr_phase()]);
        ok("on 600");
        UNTIL(sdr_phase() == SDRP_PLUG, 3000, "nothing plugged in");
        runFor(600);
        {
            Json s(last("SDR "));
            CHECK(!strcmp(s.d["r"] | "", "pluto") && !strcmp(s.d["st"] | "", "plug") && !strcmp(s.d["usbc"] | "", "none") && (s.d["f"] | 0) == 2437 &&
                      (s.d["rx"][0] | 0) == 70 && (s.d["rx"][1] | 0) == 6000 && s.d["sps"].size() == 6 && (s.d["sps"][0] | 0) == 56,
                  "its state: %s", last("SDR ").c_str());
        }
        CHECK(!strcmp(sdr_phase_text(), "NO PLUTO YET") && strstr(sdr_phase_help(), "A CHARGER TO THE OTHER") && !*sdr_error(), "its words: '%s' '%s' '%s'",
              sdr_phase_text(), sdr_phase_help(), sdr_error());
        CHECK(!sdr_live() && !sdr_wanted() && !sdr_owns_c5(), "live, wanted or owner of the C5 without a Pluto");
        sim::plug(p);
        UNTIL(sdr_phase() == SDRP_START, 1500, "plugged in");
        CHECK(!strcmp(sdr_phase_text(), "SETTING UP THE PLUTO"), "its words: '%s'", sdr_phase_text());
        bool fail = false;
        UNTIL((fail = fail || sdr_phase() == SDRP_FAIL, running()), 32000, "started");
        CHECK(!fail || p->boot > 8e6, "it failed on the way");
        UNTIL(at(2425), 1000, "a carrier at 2425");
        CHECK(sdr_span_hz() == 56000000u && sdr_center_mhz() == 2437 && sdr_live(), "%u MHz round %u", (unsigned)(sdr_span_hz() / 1000000u), sdr_center_mhz());
        runFor(1500);
        CHECK(sdr_fps() > 60, "%u spectra a second", sdr_fps());
        const sdr_mark_t *m;
        CHECK(sdr_marks_now(&m) == 0, "a name for one of the Pluto's signals");
        CHECK(sdr_wf_rows() >= 12, "%d rows", sdr_wf_rows());
        {
            Json s(verb("pluto"));
            CHECK((s.d["known"] | 0) == 1 && (s.d["txoff"] | 0) == 1 && (s.d["lo"] | 0) == 70 && (s.d["hi"] | 0) == 6000 && (s.d["spectra"] | 0) > 60 &&
                      !strcmp(s.d["usbc"] | "", "pluto") && (s.d["top"] | 0) > 20,
                  "%s", last("SDRPLUTO").c_str());
        }
        sim::unplug();
        UNTIL(sdr_phase() == SDRP_PLUG, 1500, "pulled out");
        CHECK(!*sdr_error() && sdr_fps() == 0, "'%s', %u a second", sdr_error(), sdr_fps());
        p->boot = 0;
        sim::plug(p);
        UNTIL(running() && at(2425), 4000, "plugged in again");
        ok("off");
        runFor(500);
        CHECK(sdr_phase() == SDRP_OFF && !p->f.buf, "off: '%s'", k_ph[sdr_phase()]);
        sim::unplug();
        UNTIL(sim::console(), 4000, "the port given back");
        CHECK(c5.asked == was && c5.slot == 1, "the C5 was asked for something %d times", c5.asked - was);
        CHECK(sim::tasks() == 0, "%d tasks left", sim::tasks());
        clean(&p->f);
    });
    run("with the screen's session", 11, [] {
        PlutoPlug *p = pluto();
        sdr_set_source(SDR_SRC_PLUTO);
        sdr_want(SDR_BY_SCREEN, true);
        sim::plug(p);
        UNTIL(running() && at(2425), 8000, "opened");
        ok("usb off");
        err("usb on");
        ok("retry");
        sdr_want(SDR_BY_SCREEN, false);
        runFor(300);
        CHECK(sdr_phase() == SDRP_OFF && !sdr_live(), "closed: '%s'", k_ph[sdr_phase()]);
        sdr_want(SDR_BY_SCREEN, true);              /* within a minute: where it was */
        UNTIL(running() && at(2425), 3000, "opened again");
        clean(&p->f);
    });
}

static void t_tuned()
{
    run("the places", 20, [] {
        PlutoPlug *p = pluto();
        opened(p);
        static const struct { int mhz, span; double carrier; } k[] = {
            { 98, 20, 98.9 },      { 127, 20, 126.3 },    { 434, 5, 434.6 },     { 866, 10, 867.1 },   { 915, 40, 927.4 },  { 1090, 5, 1091.2 },
            { 1260, 56, 1273.0 },  { 1575, 10, 1575.9 },  { 2437, 56, 2425.0 },  { 3320, 56, 3306.1 }, { 5760, 40, 5769.0 }, { 98, 3, 98.9 },
        };
        for (const auto &c : k) {
            char v[32];
            snprintf(v, sizeof v, "goto %d %d", c.mhz, c.span);
            ok(v);
            const double t = sim::now;
            UNTIL(sdr_center_mhz() == (unsigned)c.mhz && at(c.carrier), 600, v);
            g[2] = std::max(g[2], (int)((sim::now - t) / 1000));
            CHECK(sdr_span_hz() == (uint32_t)c.span * 1000000u, "%s: %u MHz wide", v, (unsigned)(sdr_span_hz() / 1000000u));
            CHECK((int)p->f.fs == c.span * 1000000 && (int64_t)p->f.lo == c.mhz * 1000000LL, "%s: the radio at %.0f, %.0f", v, p->f.lo, p->f.fs);
        }
        clean(&p->f);
    });
    run("its settings", 21, [] {
        PlutoPlug *p = pluto();
        opened(p);
        ok("gain 33");
        UNTIL(p->f.manual && p->f.gain == 33, 300, "33 dB");
        ok("gain 99");
        CHECK(sdr_gain() == 71 && sdr_gain_max() == 71, "the most at 2.4 GHz: %d of %d", sdr_gain(), sdr_gain_max());
        ok("gain auto");
        UNTIL(!p->f.manual, 300, "its own gain");
        for (int n = 256; n <= 2048; n *= 2) {
            char v[16];
            snprintf(v, sizeof v, "bins %d", n);
            ok(v);
            UNTIL(p->f.bufN == n && at(2425), 600, v);
        }
        ok("rate 80");                              /* one of the C5's spans: the nearest */
        CHECK(sdr_recv_span(sdr_receiver(), sdr_rate()) == 56, "80 is %u", sdr_recv_span(sdr_receiver(), sdr_rate()));
        ok("rate 4");
        CHECK(sdr_recv_span(sdr_receiver(), sdr_rate()) == 5 || sdr_recv_span(sdr_receiver(), sdr_rate()) == 3, "4 is %u",
              sdr_recv_span(sdr_receiver(), sdr_rate()));
        ok("det mean");
        ok("goto 2430 20");
        UNTIL(at(2425), 800, "the mean of its spectra");
        ok("hold off");
        runFor(100);
        uint8_t line[SDR_COLS], peak[SDR_COLS];
        CHECK(sdr_columns(line, peak, SDR_COLS) && !*std::max_element(peak, peak + SDR_COLS), "a peak hold that is off");
        ok("hold on");
        runFor(500);
        CHECK(sdr_columns(line, peak, SDR_COLS) && *std::max_element(peak, peak + SDR_COLS) >= *std::max_element(line, line + SDR_COLS), "the peak hold");
        ok("step -100");
        CHECK(sdr_mhz() == 2330, "100 down: %u", sdr_mhz());
        ok("freq 12");
        CHECK(sdr_mhz() == 70, "12 MHz: %u", sdr_mhz());
        ok("freq 6000");
        UNTIL(p->f.lo == 6e9, 500, "6000 MHz");
        err("freq 6001");
        err("freq 0");
        err("bins 300");
        err("band all24");
        err("source hackrf");
        err("nonsense");
        clean(&p->f);
    });
    run("a scroll", 22, [] {
        PlutoPlug *p = pluto();
        opened(p);
        runFor(1500);
        int far = 0, rows = sdr_wf_rows();
        for (int k = 0; k < 400; ++k) {             /* 2437 up to 2537, down to 2337, and back */
            sdr_tune(sdr_mhz() + (k < 100 || k >= 300 ? 1 : -1));
            sdr_fast();
            loop1();
            far = std::max(far, abs((int)sdr_center_mhz() - (int)sdr_mhz()));
            CHECK(sdr_wf_rows() >= rows, "the waterfall started again at %u MHz", sdr_mhz());
            rows = sdr_wf_rows();
            const double off = fabs(sdr_center_mhz() - 2425.0);         /* on the LO itself it is taken out with the LO's spike */
            if (k > 5 && off > 1.5 && off < 24) CHECK(level(2425) > 20, "at %u MHz the carrier is not at its place", sdr_center_mhz());
        }
        CHECK(far <= 4, "the picture %d MHz behind the scroll", far);
        runFor(200);
        CHECK(sdr_mhz() == 2437 && sdr_center_mhz() == 2437 && at(2425), "back at %u, the picture at %u", sdr_mhz(), sdr_center_mhz());
        clean(&p->f);
    });
}

static void t_sweeps()
{
    run("the sweeps", 30, [] {
        PlutoPlug *p = pluto();
        opened(p);
        ok("stream 5");
        int n = 0;
        for (int k = 0, b; (b = sdr_recv_band_at(sdr_receiver(), k)) >= 0; ++k) {
            unsigned lo, hi, span, take;
            if (!sdr_recv_sweep(sdr_receiver(), b, &lo, &hi, &span, &take)) continue;
            n++;
            const double w = hi - lo, at3[3] = { lo + w * 0.013, lo + w * 0.507, hi - w * 0.017 };
            p->f.air.clear();
            for (double f : at3) p->f.air.push_back({ f * 1e6, 2.5 });
            char v[24];
            snprintf(v, sizeof v, "band %s", sdr_band_at(b)->id);
            ok(v);
            UNTIL(sdr_sweep_pass_ms() > 0, 20000, v);
            const size_t from = g_said.size();
            runFor(sdr_sweep_pass_ms() * 2 + 300);
            CHECK(sdr_sweeping() && sdr_center_mhz() == (lo + hi) / 2 && sdr_span_hz() == (hi - lo) * 1000000u, "%s: %u MHz round %u", v,
                  (unsigned)(sdr_span_hz() / 1000000u), sdr_center_mhz());
            for (double f : at3) CHECK(level(f) > 24, "%s: %.1f MHz %d over the floor", v, f, level(f));
            CHECK(count("SDRS ", from) >= 1, "%s: nothing for the phone", v);
            Json s(last("SDRS "));
            CHECK((s.d["sw"] | 0) == 1 && (s.d["f"] | 0) == (int)((lo + hi) / 2) && !strcmp(s.d["r"] | "", "pluto") && s.d["fx"].isNull(), "%s: %s", v,
                  last("SDRS ").c_str());
            const double ph = phone_at(last("SDRS "));
            CHECK(fabs(ph - at3[0]) < w / 64 || fabs(ph - at3[1]) < w / 64 || fabs(ph - at3[2]) < w / 64, "%s: the phone's at %.1f", v, ph);
            if (g_only) printf("%s: %u to %u MHz, %u steps, %u ms a pass\n", v, lo, hi, (hi - lo + take - 1) / take, (unsigned)sdr_sweep_pass_ms());
        }
        CHECK(n >= 9, "only %d sweeps", n);
        clean(&p->f);
    });
}

/* A unit that is an AD9363 to its driver, then one that is not. */
static void t_unit()
{
    run("what the unit hears", 40, [] {
        PlutoPlug *p = pluto();
        p->f.loMin = 325e6;
        p->f.loMax = 3800e6;
        p->f.bwCap = 20e6;
        ok("source pluto");
        ok("goto 5760");
        ok("on 600");
        sim::plug(p);
        UNTIL(running(), 9000, "opened");
        UNTIL(sdr_center_mhz() == 3800, 500, "5760 MHz on a unit that ends at 3800");
        runFor(600);
        {
            Json s(last("SDR "));
            CHECK((s.d["rx"][0] | 0) == 325 && (s.d["rx"][1] | 0) == 3800 && s.d["sps"].size() == 4 && (s.d["sps"][0] | 0) == 20 && (s.d["rate"] | 0) == 20000000,
                  "its state: %s", last("SDR ").c_str());
        }
        size_t from = g_said.size();
        ok("freq 98");
        CHECK(sdr_mhz() == 325, "98 MHz: %u", sdr_mhz());
        err("band fm");
        verb("bands");
        CHECK(count("SDRBAND {", from) > 5 && !count("SDRBAND {\"i\":0,\"id\":\"fm\"", from), "its bands");
        for (size_t k = from; k < g_said.size(); ++k)
            if (!g_said[k].compare(0, 8, "SDRBAND ")) {
                Json b(g_said[k]);
                CHECK((b.d["f"] | 0) >= 325 && (b.d["f"] | 0) <= 3800 && (b.d["lo"] | 325) >= 325 && (b.d["hi"] | 3800) <= 3800, "%s", g_said[k].c_str());
            }
        ok("band m433");
        UNTIL(at(434.6), 800, "433 MHz");
        ok("band mid");
        UNTIL(sdr_sweep_pass_ms() > 0, 30000, "a sweep of it");
        runFor(sdr_sweep_pass_ms() + 300);
        CHECK(level(2425) > 24 && level(1575.9) > 24, "the sweep in steps of 20 MHz at most: %d, %d", level(2425), level(1575.9));
        ok("freq 1000");
        runFor(500);
        sim::unplug();
        runFor(800);
        clean(&p->f);
        PlutoPlug *q = pluto();
        sim::plug(q);
        UNTIL(running(), 4000, "another one");
        runFor(50);
        ok("goto 5760");
        UNTIL(sdr_center_mhz() == 5760 && sdr_span_hz() == 56000000u && at(5769), 1000, "5760 MHz on one that hears it");
        clean(&q->f);
    });
}

/* From one receiver to the other at any moment. */
static void t_switched()
{
    for (uint32_t k = 0; k < 24; ++k)
        run("switched", 50 + k, [] {
            PlutoPlug *p = pluto();
            sim::plug(p);
            runFor(sim::rnd(4000));
            ok("on 600");
            bool pl = false;
            for (int n = 0; n < 8; ++n) {
                runFor(sim::rnd(3) ? sim::rnd(9000) : sim::rnd(300));
                pl = !pl;
                ok(pl ? "source pluto" : "source c5");
                CHECK(strongest() < 0 || !sdr_streaming(), "the other one's picture is still there");
                if (sim::rnd(2)) continue;
                UNTIL(running() && at(pl ? 2425 : 2442), 30000, pl ? "to the Pluto" : "to the C5");
                if (pl) UNTIL(c5.own() && sdr_c5_phase() == SDRP_OFF, 14000, "the C5 scanning again");
                CHECK(running() && at(pl ? 2425 : 2442), "its picture: %.1f MHz", strongest());
                if (pl) CHECK(!g_sink, "the C5's link is still ESP-SDR's");
                else CHECK(!p->f.buf, "the Pluto's samples still flow");
            }
            ok("off");
            UNTIL(c5.own() && sdr_c5_phase() == SDRP_OFF && pluto_state() == PLS_OFF, 20000, "off");
            runFor(500);
            CHECK(!g_sink && sim::tasks() <= 2, "its link, or a task, is left (%d)", sim::tasks());
            clean(&p->f);
        });
}

static void t_phone()
{
    run("the phone's lines", 100, [] {
        PlutoPlug *p = pluto();
        opened(p);
        ok("stream 5");
        runFor(1000);
        size_t from = g_said.size();
        runFor(10000);
        const size_t n = count("SDRS ", from);
        CHECK(n >= 40 && n <= 51, "%d lines in 10 s at 5 a second", (int)n);
        CHECK(fabs(phone_at(last("SDRS ")) - 2425) < 1, "the phone's carrier at %.1f", phone_at(last("SDRS ")));
        CHECK(count("SDR ", from) <= 3, "%d lines of its state in 10 s", (int)count("SDR ", from));
        g_ota = true;
        loop1();
        from = g_said.size();
        runFor(3000);
        CHECK(!count("SDRS ", from), "spectra during an update");
        g_ota = false;
        g_ble = g_full = true;
        loop1();
        from = g_said.size();
        runFor(3000);
        CHECK(!count("SDRS ", from), "spectra ahead of a full link");
        g_full = false;
        UNTIL(count("SDRS ", from) > 3, 1500, "the link clear again");
        ok("source c5");                            /* the phone's spectra go on with the other one */
        UNTIL(running(), 15000, "the C5");
        runFor(1500);
        CHECK(!last("SDRS ").compare(0, 12, "SDRS {\"r\":\"c") && fabs(phone_at(last("SDRS ")) - 2442) < 1, "%s", last("SDRS ").c_str());
        ok("source pluto");
        UNTIL(running(), 15000, "the Pluto again");
        runFor(8000);
        CHECK(!last("SDRS ").compare(0, 12, "SDRS {\"r\":\"p") && fabs(phone_at(last("SDRS ")) - 2425) < 1, "%s", last("SDRS ").c_str());
        ok("stream off");
        loop1();
        from = g_said.size();
        runFor(2000);
        CHECK(!count("SDRS ", from), "spectra nobody asked for");
        /* a scroll: its places go to the phone once a second, not each */
        from = g_said.size();
        for (int k = 0; k < 200; ++k) {
            sdr_tune(sdr_mhz() + 1);
            loop1();
        }
        CHECK(count("SDR ", from) <= 7, "%d lines of a 4 s scroll", (int)count("SDR ", from));
        clean(&p->f);
    });
}

static void t_others()
{
    run("kept", 110, [] {
        ok("source pluto");
        ok("gain 21");
        runFor(3500);
        auto &m = Preferences::all();
        CHECK(m["sdr/src"].size() == 1 && m["sdr/src"][0] == 1 && m["sdr/plgain"].size() == 4 && m["sdr/plgain"][0] == 21, "in NVS: %d, %d",
              (int)m["sdr/src"].size(), (int)m["sdr/plgain"].size());
        CHECK(m["sdr/gain"].size() == 4 && (uint8_t)m["sdr/gain"][0] == 255, "the C5's own gain");
        ok("source c5");
        CHECK(sdr_gain() == -1, "the C5's gain is the Pluto's, %d", sdr_gain());
        runFor(3500);
        CHECK(m["sdr/src"].size() == 1 && m["sdr/src"][0] == 0, "back to the C5");
    });
    run("from before the Pluto", 111, [] {              /* what a Recon has in NVS today */
        Preferences q;
        q.begin("sdr");
        q.putInt("band", 3);
        q.putInt("ch", 2);
        q.putUInt("mhz", 2412);
        q.putInt("gain", 40);
        CHECK(sdr_source() == SDR_SRC_C5 && sdr_band() == 3 && sdr_chan() == 2 && sdr_gain() == 40, "source %d, band %d, channel %d, gain %d", sdr_source(),
              sdr_band(), sdr_chan(), sdr_gain());
        CHECK(!Preferences::all().count("sdr/src"), "the source written though nobody picked one");
        ok("hold off");
        runFor(3500);
        CHECK(!Preferences::all().count("sdr/src") && !Preferences::all().count("sdr/plgain"), "... or with another setting");
    });
    run("kept across a restart", 112, [] {
        Preferences q;
        q.begin("sdr");
        q.putUChar("src", 1);
        q.putInt("plgain", 55);
        q.putInt("band", sdr_band_find("m433"));
        CHECK(sdr_source() == SDR_SRC_PLUTO && sdr_gain() == 55 && sdr_mhz() == 434, "source %d, gain %d, %u MHz", sdr_source(), sdr_gain(), sdr_mhz());
        PlutoPlug *p = pluto();
        ok("on 600");
        sim::plug(p);
        UNTIL(running(), 9000, "opened");
        UNTIL(sdr_center_mhz() == 2437 && p->f.manual && p->f.gain == 55, 500, "a session starts at 2437");
        clean(&p->f);
    });
    run("a watch", 113, [] {
        PlutoPlug *p = pluto();
        opened(p);
        ok("watch R3");
        runFor(600);
        CHECK(sdr_watching() && sdr_phase() == SDRP_OFF && !p->f.buf, "the C5's FPV: '%s'", k_ph[sdr_phase()]);
        {
            Json s(last("SDR "));
            CHECK(!strcmp(s.d["st"] | "", "watch") && !strcmp(s.d["wch"] | "", "R3"), "its state: %s", last("SDR ").c_str());
        }
        ok("watch off");
        UNTIL(running() && at(2425), 3000, "the Pluto again");
        ok("watch R3");
        ok("source c5");
        CHECK(!sdr_watching(), "a source picked during a watch");
        UNTIL(running() && at(2442), 15000, "the C5");
        clean(&p->f);
    });
    run("no memory", 114, [] {
        sim::noPsram = true;
        ok("source pluto");
        ok("on 600");
        runFor(500);
        CHECK(sdr_phase() == SDRP_FAIL && !strcmp(sdr_error(), "no memory for the SDR"), "'%s' '%s'", k_ph[sdr_phase()], sdr_error());
        CHECK(strstr(verb("").c_str(), "\"st\":\"fail\"") && strstr(last("SDR ").c_str(), "no memory"), "%s", last("SDR ").c_str());
        sim::noPsram = false;
        sim::plug(pluto());
        UNTIL(running(), 9000, "memory again");
    });
    run("a computer on the port", 115, [] {
        sim::pc = true;
        runFor(2000);
        ok("source pluto");
        ok("on 600");
        runFor(5000);
        CHECK(sdr_phase() == SDRP_PLUG && !strcmp(sdr_phase_text(), "A COMPUTER IS ON THE USB-C") && !g_usb, "'%s' '%s'", k_ph[sdr_phase()],
              sdr_phase_text());
        sim::pc = false;
        PlutoPlug *p = pluto();
        sim::at(sim::now + 500000, [p] { sim::plug(p); });
        UNTIL(running(), 9000, "the computer gone, the Pluto there");
        clean(&p->f);
    });
    run("other things on the port", 116, [] {
        ok("source pluto");
        ok("on 600");
        NodePlug n;
        sim::plug(&n);
        UNTIL(sdr_phase() == SDRP_PLUG && usblink_port() == UHP_NODE, 6000, "a mesh detect");
        CHECK(!strcmp(sdr_phase_text(), "A MESH DETECT IS ON THE USB-C"), "'%s'", sdr_phase_text());
        sim::unplug();
        runFor(500);
        DeadPlug d(PLT_VID, PLT_PID_DFU, dfuDesc());
        sim::plug(&d);
        UNTIL(usblink_port() == UHP_DFU, 4000, "a Pluto in its update mode");
        CHECK(sdr_phase() == SDRP_PLUG && !strcmp(sdr_phase_text(), "THE PLUTO WAITS FOR AN UPDATE"), "'%s'", sdr_phase_text());
        runFor(600);
        CHECK(strstr(last("SDR ").c_str(), "\"usbc\":\"dfu\""), "%s", last("SDR ").c_str());
    });
    run("a radio that is not there", 117, [] {
        PlutoPlug *p = pluto();
        p->f.has_phy = false;
        ok("source pluto");
        ok("on 600");
        sim::plug(p);
        UNTIL(sdr_phase() == SDRP_FAIL, 8000, "no radio on it");
        CHECK(*sdr_error() && !strcmp(sdr_phase_text(), "THE PLUTO DOES NOT WORK"), "'%s' '%s'", sdr_phase_text(), sdr_error());
        runFor(500);
        CHECK(!strstr(last("SDR ").c_str(), "\"err\":\"\""), "%s", last("SDR ").c_str());
    });
}

/* What the app's own tests read of it: one line of each kind at each step, notes between them. */
static void t_app()
{
    run("for the app's tests", 200, [] {
        std::vector<std::string> out = {
            "# What the Recon's firmware printed for the phone's SDR view with both receivers, from its own code (sdr_link.cpp,",
            "# pluto_link.cpp, usb_host_link.cpp) run on a computer against a made-up ESP-SDR and a made-up PlutoSDR:",
            "# sdr_link_test 0 200, in firmware/oui-spy-recon-blue/test/host. Lines starting with # are notes.",
        };
        const auto step = [&](const char *w) { out.push_back(std::string("# ") + w); };
        const auto state = [&](const char *st) {
            verb("");
            const std::string l = last("SDR {");
            CHECK(l.find(std::string("\"st\":\"") + st + "\"") != std::string::npos, "not '%s': %s", st, l.c_str());
            out.push_back(l);
        };
        const auto list = [&](int n) {
            const size_t from = g_said.size();
            verb("bands");
            CHECK((int)count("SDRBAND {", from) == n, "%d bands, not %d", (int)count("SDRBAND {", from), n);
            for (size_t k = from; k < g_said.size(); ++k)
                if (!g_said[k].compare(0, 8, "SDRBAND ") || !g_said[k].compare(0, 13, "OK sdr bands ")) out.push_back(g_said[k]);
        };
        const auto spec = [&](double mhz) {
            const std::string l = last("SDRS {");
            CHECK(mhz < 0 || fabs(phone_at(l) - mhz) < 1.5, "the phone's carrier at %.1f, not %.1f", phone_at(l), mhz);
            out.push_back(l);
        };
        PlutoPlug *p = pluto();
        runFor(3000);
        step("the C5, off");
        state("off");
        list(26);
        step("its receiver changed, and on: nothing plugged in");
        ok("source pluto");
        state("off");
        ok("on 30");
        UNTIL(sdr_phase() == SDRP_PLUG, 3000, "nothing plugged in");
        state("plug");
        step("plugged in");
        sim::plug(p);
        UNTIL(sdr_phase() == SDRP_START, 1500, "plugged in");
        state("start");
        UNTIL(running() && at(2425), 9000, "opened");
        ok("stream 4");
        runFor(1500);
        state("run");
        spec(2425);
        list(42);
        step("FM, 20 MHz of it");
        ok("goto 98 20");
        out.push_back(last("OK sdr goto"));
        runFor(1200);
        state("run");
        spec(98.9);
        step("433 MHz, 5 MHz of it, at 40 dB");
        ok("goto 434 5");
        ok("gain 40");
        runFor(1200);
        state("run");
        spec(434.6);
        step("a sweep of 70 to 1000 MHz");
        ok("band low");
        UNTIL(sdr_sweep_pass_ms() > 0, 8000, "a pass");
        runFor(sdr_sweep_pass_ms() + 500);
        state("run");
        spec(-1);
        step("pulled out");
        sim::unplug();
        UNTIL(sdr_phase() == SDRP_PLUG, 1500, "pulled out");
        state("plug");
        step("one that ends at 3800 MHz, 20 MHz at once");
        p->f.loMin = 325e6;
        p->f.loMax = 3800e6;
        p->f.bwCap = 20e6;
        ok("goto 2430");
        sim::plug(p);
        UNTIL(running() && at(2425), 9000, "opened");
        runFor(600);
        state("run");
        spec(2425);
        list(23);
        step("one without a radio");
        sim::unplug();
        runFor(1000);
        p->f.has_phy = false;
        sim::plug(p);
        UNTIL(sdr_phase() == SDRP_FAIL, 8000, "no radio on it");
        state("fail");
        step("back to the C5");
        ok("source c5");
        ok("goto 2437");                            /* (20 MHz round 2430 has no carrier of the C5's) */
        UNTIL(running() && at(2442), 15000, "the C5");
        runFor(1500);
        state("run");
        spec(2442);
        g_said = out;
    });
}

/* All of it at random: no state it does not come back from, no fault of the tasks or the port. */
static void walk()
{
    std::vector<PlutoPlug *> all = { pluto(), pluto() };
    all[1]->f.loMin = 325e6;
    all[1]->f.loMax = 3800e6;
    all[1]->f.bwCap = 20e6;
    NodePlug node;
    DeadPlug dfu(PLT_VID, PLT_PID_DFU, dfuDesc());
    ok("on 600");
    for (int k = 0; k < 60; ++k) {
        char v[40];
        const uint32_t what = sim::rnd(20);
        if (what < 3) verb(sim::rnd(3) ? "source pluto" : "source c5");
        else if (what < 4) verb("off");
        else if (what < 6) verb("on 600");
        else if (what < 8) {
            const int n = sdr_recv_band_at(sdr_receiver(), (int)sim::rnd(30));
            if (n >= 0) sdr_set_band(n);
        } else if (what < 10) {
            snprintf(v, sizeof v, "goto %u %u", 60 + sim::rnd(6000), sim::rnd(90));
            verb(v);
        } else if (what < 11) {
            const int d = (int)sim::rnd(61) - 30;
            for (int i = 0; i < 25; ++i) {
                snprintf(v, sizeof v, "step %d", d);
                sdr_console_quiet(String(v));
                loop1();
            }
        } else if (what < 12) verb(sim::rnd(2) ? "gain auto" : "gain 30");
        else if (what < 13) verb(sim::rnd(2) ? "bins 256" : "bins 2048");
        else if (what < 14) verb(sim::rnd(2) ? "stream 10" : "stream off");
        else if (what < 15) verb(sim::rnd(2) ? "watch R3" : "watch off");
        else if (what < 16) verb(sim::rnd(2) ? "usb on" : "usb off");
        else if (what < 18) {
            if (sim::plugged()) sim::unplug();
            else if (sim::rnd(4)) sim::plug(all[sim::rnd(2)]);
            else sim::rnd(2) ? sim::plug(&node) : sim::plug(&dfu);
        } else if (what < 19) sim::pc = !sim::plugged() && sim::console() && sim::rnd(2);
        else g_ota = !g_ota;
        runFor(sim::rnd(3) ? sim::rnd(400) : sim::rnd(6000));
        for (PlutoPlug *p : all) clean(&p->f);
    }
    /* whatever it went through: the Pluto works when it is there, and so does the C5 */
    sim::pc = false;
    g_ota = false;
    if (sim::plugged()) sim::unplug();
    runFor(600);
    ok("watch off");
    verb("usb off");
    ok("source pluto");
    ok("on 600");
    sim::plug(all[0]);
    UNTIL(running(), 20000, "at the end, the Pluto");
    runFor(50);                                     /* what this one hears is read in with the loop's next pass */
    ok("goto 2437");
    UNTIL(at(2425), 1500, "at the end, its picture");
    ok("source c5");
    UNTIL(running() && at(2442), 45000, "at the end, the C5");
    ok("off");
    sim::unplug();
    UNTIL(c5.own() && sdr_c5_phase() == SDRP_OFF && !g_sink && sim::console(), 45000, "at the end, off");
    CHECK(sim::tasks() <= 1, "%d tasks left", sim::tasks());
    for (PlutoPlug *p : all) clean(&p->f);
}

int main(int argc, char **argv)
{
    g = (int *)mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (argc > 1) g_walks = (uint32_t)atoi(argv[1]);
    if (argc > 2) g_only = (uint32_t)atoi(argv[2]);
    t_c5();
    t_pluto();
    t_tuned();
    t_sweeps();
    t_unit();
    t_switched();
    t_phone();
    t_others();
    t_app();
    for (uint32_t k = 0; k < g_walks; ++k) run("a walk", 1000 + k, walk);
    printf("%d checks, %d failed (a new place on the screen within %d ms)\n", g[0], g[1], g[2]);
    return g[1] != 0;
}
