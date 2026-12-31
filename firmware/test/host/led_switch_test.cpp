/*
 * led_switch_test - the Recon's lights: their brightness and the board's LED switch, every light at once
 * (lib/recon_shell/src/neo_led.cpp with lib/oui_mesh/src/rb_led.cpp, both built here whole, so a made-up
 * restart sets their file statics back as power-up does), against NVS kept across restarts
 * (test/host/led_stub) and a link that records the level each C5 image is sent.
 *
 *  - a board never set: on, at MED, the C5 told at the first pass;
 *  - the top button twice (neo_led_switch, as shell_lights_twice calls it): the level 0 to the C5 at once,
 *    in the same call (before the pass's light), the phone told, the brightness kept; again on at once,
 *    at it; each saved, and so after a restart: off, the first level sent is 0 (the boot clip's breath
 *    dark), and on again comes back at the brightness kept;
 *  - the phone's LED switch and a mesh home (rbmesh_set_led, as AUDIO and `audio` call it): the C5 hears
 *    the level within a pass, ESP-SDR's too;
 *  - SETTINGS > LED: OFF while the switch is off (within the menu's refresh); its tap's round, OFF, LOW,
 *    MED, HIGH, turns the switch off at OFF (the brightness kept) and on at each level;
 *  - the console's `led`: on, off, toggle, low, med, high, 0-3, alone, and its usage for anything else;
 *  - a board from before the switch, its lights' level kept as OFF: off now, at MED, saved so once, dark as
 *    it was whatever the mesh's LED switch said; one whose mesh LED switch was off (the phone): every light
 *    off now; a level out of range: MED;
 *  - NVS full: the switch holds live, and says it was not saved;
 *  - the level again every 10 s while the scanner or C5VRX runs, never more often, 0 while off.
 *
 *   test/host/run_tests.sh
 */
#include <cstdio>
#include <string>
#include <vector>

#include "rb_led.cpp"
#include "neo_led.cpp"

/* --------------------------------------------------------------- checks */
static int g_pass, g_fail;
#define CHECK(cond, ...)                                          \
    do {                                                          \
        if (cond) {                                               \
            g_pass++;                                             \
        } else {                                                  \
            g_fail++;                                             \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);           \
            printf(__VA_ARGS__);                                  \
            printf("\n");                                         \
        }                                                         \
    } while (0)

/* ------------------------------------------------------------ the board */
LedNvs g_nvs;
#undef Serial                                    /* (rb_out_redirect.h's, for neo_led.cpp) */
HostSerial Serial;
RbOut rb_out;
static std::string g_out;                        /* what the console printed */
size_t RbOut::write(const uint8_t *b, size_t n)
{
    g_out.append((const char *)b, n);
    return n;
}
RbOut::operator bool() const { return true; }

static uint32_t g_ms = 1000;
uint32_t millis() { return g_ms; }
void pinMode(int, int) {}                        /* (the board's LED: buzz_test's) */
void digitalWrite(int, int) {}

static int g_img = COSCAN_IMG_SCAN;              /* the image the C5 runs */
int coscan_c5_image(void) { return g_img; }
static std::vector<int> g_link;                  /* LINK_CMD_LED's levels, as sent on the link */
static std::vector<int> g_sdr;                   /* FX L's levels, to the Recon's ESP-SDR */
void shell_link_command(uint8_t cmd, uint8_t arg)
{
    if (cmd == LINK_CMD_LED) g_link.push_back(arg);
}
static bool g_save;                              /* the shell's battery save (shell.cpp) */
int shell_bright(void) { return 0; }
int shell_bright_pct(void) { return 100; }
void shell_set_bright(int) {}
bool shell_batt_save(void) { return g_save; }
void shell_set_batt_save(bool on) { g_save = on; neo_led_saver(on); }
bool sdr_fx_level(uint8_t l)
{
    if (g_img != COSCAN_IMG_SDR) return false;   /* (none to one without lights) */
    g_sdr.push_back(l);
    return true;
}
bool feedback_test(const char *) { return true; }
void feedback_status(char *o, size_t n) { snprintf(o, n, "the look"); }
static int g_told;                               /* the phone told (rb_mesh.cpp: s_audioSay) */
bool rbmesh_set_led(bool on)                     /* rb_mesh.cpp's, as it is */
{
    g_told++;
    return rb_led_set(on);
}
bool rbmesh_led_on(void) { return rb_led_on(); }

/* A restart, made up: every file static as at power-up; NVS kept. Then the shell's start (neo_led_init). */
static void power_up(void)
{
    s_ledOn = true;
    s_ledLoaded = false;
    s_ledEpoch = 0;
    s_level = NEO_MED;
    s_sentMs = 0;
    s_sentEpoch = 0;
    s_sent = false;
    g_link.clear();
    g_sdr.clear();
    g_told = 0;
    g_out.clear();
    g_img = COSCAN_IMG_SCAN;
}
static void boot(void)
{
    power_up();
    neo_led_init();
}

static std::string led(const char *rest)         /* `led <rest>`: what it printed */
{
    g_out.clear();
    neo_led_console(String("led"), String(rest));
    return g_out;
}
static bool starts(const std::string &s, const char *p) { return s.compare(0, strlen(p), p) == 0; }
static bool has(const std::string &s, const char *p) { return s.find(p) != std::string::npos; }

/* SETTINGS > LED as app_settings.cpp shows it (v_lights) and taps it (t_lights: through `led`). */
static std::string settings_text(void)
{
    int l = neo_led_level();
    return l ? std::string("ON ") + neo_led_level_name(l) : std::string("OFF");
}
static void settings_tap(void)
{
    char c[4];
    snprintf(c, sizeof c, "%d", (neo_led_level() + 1) % NEO_LEVELS);
    led(c);
}
static int nvs(const char *ns, const char *k) { return g_nvs.ns[ns].count(k) ? g_nvs.ns[ns][k] : -1; }
static int last(const std::vector<int> &v) { return v.empty() ? -1 : v.back(); }

/* ---------------------------------------------------------------- cases */
static void t_switch(void)
{
    g_nvs = LedNvs();
    boot();
    CHECK(rb_led_on() && neo_led_level() == NEO_MED && neo_led_brightness() == NEO_MED, "a board never set: on, at MED");
    neo_led_tick();
    CHECK(g_link.size() == 1 && last(g_link) == NEO_MED, "the C5 told MED at the first pass");

    /* the top button twice */
    g_link.clear();
    CHECK(neo_led_switch(false), "twice: off, saved");
    CHECK(g_link.size() == 1 && last(g_link) == 0, "twice: the level 0 to the C5 in the same call");
    CHECK(g_told == 1, "twice: the phone told");
    CHECK(!rb_led_on() && neo_led_level() == NEO_OFF && neo_led_brightness() == NEO_MED, "off, the brightness kept");
    CHECK(nvs("ouispy-mesh", "led") == 0 && nvs("recon-ui", "nled") == -1, "the switch saved off, the brightness untouched");
    neo_led_tick();
    CHECK(g_link.size() == 1, "nothing again before 10 s");
    g_ms += RESEND_MS;
    neo_led_tick();
    CHECK(g_link.size() == 2 && last(g_link) == 0, "again after 10 s: still 0");

    /* a restart: off from the start */
    boot();
    CHECK(!rb_led_on() && neo_led_level() == NEO_OFF, "off after a restart, before any light");
    CHECK(neo_led_brightness() == NEO_MED, "the brightness after a restart");
    neo_led_tick();
    CHECK(g_link.size() == 1 && last(g_link) == 0, "after a restart: 0 the first level sent");

    /* twice again: on at the brightness kept */
    g_link.clear();
    CHECK(neo_led_switch(true), "twice again: on, saved");
    CHECK(g_link.size() == 1 && last(g_link) == NEO_MED, "on: MED to the C5 at once");
    CHECK(nvs("ouispy-mesh", "led") == 1, "saved on");
    boot();
    CHECK(rb_led_on() && neo_led_level() == NEO_MED, "on after a restart, at MED");

    /* the same through ESP-SDR */
    g_img = COSCAN_IMG_SDR;
    g_sdr.clear();
    neo_led_switch(false);
    CHECK(last(g_sdr) == 0, "ESP-SDR: FX L 0 at once");
    neo_led_switch(true);
    CHECK(last(g_sdr) == NEO_MED, "ESP-SDR: FX L 2 at once");
    g_img = COSCAN_IMG_SCAN;
}

static void t_phone(void)
{
    g_nvs = LedNvs();
    boot();
    neo_led_tick();
    g_link.clear();
    rbmesh_set_led(false);                       /* the phone's LED switch, a mesh home's AUDIO, `audio 1 0` */
    CHECK(!rb_led_on() && neo_led_level() == NEO_OFF, "the phone's switch: off");
    neo_led_tick();
    CHECK(g_link.size() == 1 && last(g_link) == 0, "the phone's switch: the C5 hears 0 within a pass");
    neo_led_tick();
    CHECK(g_link.size() == 1, "and once");
    g_img = COSCAN_IMG_SDR;
    g_sdr.clear();
    rbmesh_set_led(true);
    neo_led_tick();
    CHECK(rb_led_on() && last(g_sdr) == NEO_MED, "the phone's switch on: ESP-SDR hears MED within a pass");
    g_img = COSCAN_IMG_VRX;
    rbmesh_set_led(false);
    neo_led_tick();
    CHECK(last(g_link) == 0, "the phone's switch off: C5VRX hears 0 within a pass");
    boot();
    CHECK(!rb_led_on(), "the phone's switch off: so after a restart");
    CHECK(settings_text() == "OFF", "SETTINGS > LED says OFF");
}

static void t_settings(void)
{
    g_nvs = LedNvs();
    boot();
    CHECK(settings_text() == "ON MED", "SETTINGS > LED: ON MED");
    settings_tap();
    CHECK(settings_text() == "ON HIGH" && rb_led_on(), "a tap: ON HIGH");
    g_link.clear();
    settings_tap();
    CHECK(settings_text() == "OFF" && !rb_led_on() && neo_led_brightness() == NEO_HIGH, "a tap: OFF, the switch off, HIGH kept");
    CHECK(last(g_link) == 0, "OFF: 0 to the C5 at once");
    neo_led_switch(true);                        /* the top button twice */
    CHECK(settings_text() == "ON HIGH", "twice: back at HIGH");
    neo_led_switch(false);
    CHECK(settings_text() == "OFF", "twice: OFF");
    settings_tap();
    CHECK(settings_text() == "ON LOW" && rb_led_on() && last(g_link) == NEO_LOW, "a tap from OFF: ON LOW, at once");
    boot();
    CHECK(settings_text() == "ON LOW", "ON LOW after a restart");
}

static void t_console(void)
{
    g_nvs = LedNvs();
    boot();
    std::string o = led("");
    CHECK(starts(o, "OK led MED, the look"), "led: %s", o.c_str());
    o = led("off");
    CHECK(!rb_led_on() && starts(o, "OK led OFF, every light (MED when on), the look"), "led off: %s", o.c_str());
    o = led("");
    CHECK(starts(o, "OK led OFF, every light (MED when on)"), "led while off: %s", o.c_str());
    o = led("on");
    CHECK(rb_led_on() && starts(o, "OK led MED"), "led on: %s", o.c_str());
    led("toggle");
    CHECK(!rb_led_on(), "led toggle: off");
    led("toggle");
    CHECK(rb_led_on() && neo_led_level() == NEO_MED, "led toggle again: on at MED");
    led("off");
    o = led("high");
    CHECK(rb_led_on() && neo_led_level() == NEO_HIGH && starts(o, "OK led HIGH"), "led high while off: on at HIGH: %s", o.c_str());
    led("0");
    CHECK(!rb_led_on() && neo_led_brightness() == NEO_HIGH, "led 0: off, HIGH kept");
    led("1");
    CHECK(rb_led_on() && neo_led_level() == NEO_LOW, "led 1: on at LOW");
    led("Medium");
    CHECK(neo_led_level() == NEO_MED, "led Medium: MED");
    led("3");
    CHECK(neo_led_level() == NEO_HIGH, "led 3: HIGH");
    o = led("bright");
    CHECK(starts(o, "ERR usage: led [on|off|toggle|low|med|high|0-3|test <name>]") && rb_led_on() && neo_led_level() == NEO_HIGH,
          "led bright: its usage, nothing changed: %s", o.c_str());
    o = led("test tap");
    CHECK(starts(o, "OK led test tap (led HIGH)"), "led test tap: %s", o.c_str());
    led("off");
    o = led("test tap");
    CHECK(starts(o, "OK led test tap (led OFF)"), "led test while off: %s", o.c_str());
    boot();
    CHECK(!rb_led_on() && neo_led_brightness() == NEO_HIGH, "led off: so after a restart, HIGH kept");
}

static void t_before(void)
{
    /* the lights' OFF, kept as the level before the switch: off now, MED kept, saved so once */
    g_nvs = LedNvs();
    g_nvs.ns["recon-ui"]["nled"] = 0;
    boot();
    CHECK(!rb_led_on() && neo_led_brightness() == NEO_MED, "the lights' OFF from before: the switch off, MED");
    CHECK(nvs("recon-ui", "nled") == NEO_MED && nvs("ouispy-mesh", "led") == 0, "saved so");
    int w = g_nvs.writes;
    boot();
    CHECK(!rb_led_on() && neo_led_brightness() == NEO_MED && g_nvs.writes == w, "the next restart: the same, nothing written");
    neo_led_switch(true);
    boot();
    CHECK(rb_led_on() && neo_led_level() == NEO_MED, "on again: on after a restart (once only)");

    /* OFF, and the mesh's LED switch on since (the phone): as dark as it was */
    g_nvs = LedNvs();
    g_nvs.ns["recon-ui"]["nled"] = 0;
    g_nvs.ns["ouispy-mesh"]["led"] = 1;
    boot();
    CHECK(!rb_led_on() && neo_led_level() == NEO_OFF, "the lights' OFF, the mesh's LED on: off");

    /* a level from before: kept, on */
    g_nvs = LedNvs();
    g_nvs.ns["recon-ui"]["nled"] = NEO_HIGH;
    boot();
    CHECK(rb_led_on() && neo_led_level() == NEO_HIGH, "HIGH from before: on at HIGH");

    /* the mesh's LED switch off from before (the phone's Alert LED): every light off now */
    g_nvs = LedNvs();
    g_nvs.ns["recon-ui"]["nled"] = NEO_LOW;
    g_nvs.ns["ouispy-mesh"]["led"] = 0;
    boot();
    CHECK(!rb_led_on() && neo_led_level() == NEO_OFF && neo_led_brightness() == NEO_LOW,
          "the mesh's LED switch off from before: every light off, LOW kept");

    g_nvs = LedNvs();
    g_nvs.ns["recon-ui"]["nled"] = 9;
    boot();
    CHECK(rb_led_on() && neo_led_level() == NEO_MED, "a level out of range: MED");

    /* the lights' OFF from before, the switch's save failing (the brightness's would go): off now all the
     * same, the OFF kept to move at the next start, not dropped with the switch unsaved */
    g_nvs = LedNvs();
    g_nvs.ns["recon-ui"]["nled"] = 0;
    g_nvs.failNs = "ouispy-mesh";
    boot();
    CHECK(!rb_led_on() && neo_led_brightness() == NEO_MED, "the lights' OFF from before, the switch not saved: off, MED");
    CHECK(nvs("recon-ui", "nled") == 0 && nvs("ouispy-mesh", "led") == -1, "the switch not saved: the OFF kept as it was");
    g_nvs.failNs.clear();
    boot();
    CHECK(!rb_led_on() && nvs("recon-ui", "nled") == NEO_MED && nvs("ouispy-mesh", "led") == 0,
          "room again: moved onto the switch at the next start");
}

static void t_full(void)
{
    g_nvs = LedNvs();
    boot();
    g_nvs.full = true;
    CHECK(!neo_led_switch(false), "NVS full: the switch off not saved");
    CHECK(!rb_led_on() && neo_led_level() == NEO_OFF, "and live all the same");
    std::string o = led("");
    CHECK(starts(o, "OK led OFF"), "led while off, NVS full: %s", o.c_str());
    o = led("toggle");
    CHECK(rb_led_on() && has(o, "not saved"), "led toggle, NVS full: on, says it was not saved: %s", o.c_str());
    led("off");
    o = led("high");
    CHECK(rb_led_on() && neo_led_level() == NEO_HIGH && has(o, "not saved"),
          "led high while off, NVS full: on at HIGH, says the switch was not saved: %s", o.c_str());
    g_nvs.full = false;
    o = led("off");
    CHECK(!has(o, "not saved"), "room again: saved: %s", o.c_str());
}

/* battery save: every light off while it is on, the setting kept; back as it was after */
static void t_save(void)
{
    power_up();
    boot();
    if (neo_led_level() == NEO_OFF) neo_led_switch(true);   /* (t_full leaves them off) */
    int was = neo_led_level();
    CHECK(was != NEO_OFF, "on before battery save");
    shell_set_batt_save(true);
    CHECK(neo_led_level() == NEO_OFF, "battery save: lights off");
    shell_set_batt_save(false);
    CHECK(neo_led_level() == was, "battery save off: lights as they were");

    /* the stuck state (2026-12-10): under battery save every way of turning them on must light them */
    shell_set_batt_save(true);
    g_link.clear();
    neo_led_set_level((neo_led_level() + 1) % NEO_LEVELS);   /* SETTINGS > LED's tap: led 1 */
    CHECK(neo_led_level() == NEO_LOW && !g_link.empty() && g_link.back() == NEO_LOW,
          "battery save, LED button: lit at LOW, sent (%d)", neo_led_level());
    shell_set_batt_save(true);
    CHECK(neo_led_level() == NEO_OFF, "battery save on again: dark");
    neo_led_switch(neo_led_level() == NEO_OFF);            /* the top button twice */
    CHECK(neo_led_level() == NEO_LOW, "battery save, top button twice: lit");
    neo_led_switch(neo_led_level() == NEO_OFF);
    CHECK(neo_led_level() == NEO_OFF && !rb_led_on(), "top button twice again: off");
    shell_set_batt_save(true);
    std::string o = led("toggle");
    CHECK(neo_led_level() != NEO_OFF, "battery save, led toggle while dark: lit: %s", o.c_str());
    shell_set_batt_save(true);
    rbmesh_set_led(false); neo_led_tick();
    rbmesh_set_led(true); neo_led_tick();                    /* the phone's switch, off then on */
    CHECK(neo_led_level() != NEO_OFF && g_link.back() != NEO_OFF, "battery save, phone on: lit");
    shell_set_batt_save(false);
    shell_set_batt_save(true);
    boot();                                                  /* a restart with the saver kept on: dark */
    CHECK(neo_led_level() == NEO_OFF, "restart under battery save: dark");
    shell_set_batt_save(false);
}

int main()
{
    t_switch();
    t_phone();
    t_settings();
    t_console();
    t_before();
    t_full();
    t_save();
    printf("%d checks, %d failed (the switch: twice, the phone, SETTINGS > LED, led, restarts, a board from before it, NVS full)\n",
           g_pass + g_fail, g_fail);
    return g_fail ? 1 : 0;
}
