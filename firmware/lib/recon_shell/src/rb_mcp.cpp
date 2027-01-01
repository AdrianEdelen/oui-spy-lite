/**
 * rb_mcp.cpp - the Recon as an MCP server (Model Context Protocol, revision 2025-06-18), so
 * an AI can read the Recon and drive it: the same commands a person has, through one
 * standard any MCP client speaks (Claude, ChatGPT, Gemini, Ollama through an MCP host, the
 * OUI SPY apps).
 *
 * MCP's stdio transport is one JSON-RPC 2.0 message per line, which is what the console
 * already is. rb_mesh.cpp hands over a console line that starts with '{' (rbmesh_mcp); one
 * carrying "jsonrpc" is answered here, as one line, on the link it came in on: USB (a
 * desktop client through tools/ouispy_mcp_bridge.py) or the phone's Bluetooth console (the
 * apps). Nothing here touches the Bluetooth link itself: a reply is queued like any console
 * line, and only while a request is being answered.
 *
 * Tools: recon_status, recon_command (any console verb: anything a person can do), wardrive,
 * open_app, grove_sensors, set_theme, identify. Every call needs its grants (mcp_grants.h, the
 * phone app's nine, the same rules): device health always, the data and the actions only once a
 * person granted them, over USB and Bluetooth alike. The irreversible verbs (wipe, firmware, the
 * mesh key, forgetting pairings, deleting captures) need IRREVERSIBLE (rb_mcp.h); `mcp` itself
 * never runs through MCP, so an AI cannot allow itself anything.
 */
#include "rb_mcp.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <stdarg.h>
#include <string.h>

#include "app_siggen.h"
#include "freedriver.h"
#include "mcp_grants.h"
#include "apps.h"
#include "rb_ble.h"
#include "rb_mesh.h"
#include "rb_out.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console, like every console verb */
#include "sd_fmt.h"
#include "sensors.h"

/* This build's one stamp (rb_mesh.cpp, tools/build_stamp.py), as RST fw and Settings show it.
 * Never the compiler's date and time joined into one string: this file compiles seconds after
 * the stamp, the image then holds a newer stamp than the build the Recon reports, and the app
 * (firmware.dart buildStamp, the image's newest) took every update of the Recon for "not the
 * new build" (test/host/run_tests.sh, "one stamp"). */
extern "C" const char FW_BUILD[];

#define OUT_CAP (24 * 1024)               /* one reply, built in PSRAM */
#define CAP_CAP (16 * 1024)               /* what one tool's commands printed */
#define NVS_NS  "recon-mcp"

static char *s_out, *s_cap;
static size_t s_outN;

/* the latest calls, newest first, for the AI screen */
#define LOG_N 8
static rb_mcp_call_t s_log[LOG_N];
static int s_logN;
static uint32_t s_total, s_gen;

int rb_mcp_calls(const rb_mcp_call_t **out)
{
    *out = s_log;
    return s_logN;
}
uint32_t rb_mcp_total(void) { return s_total; }
uint32_t rb_mcp_gen(void) { return s_gen; }

static void logCall(uint8_t src, const char *what, bool ok)
{
    memmove(&s_log[1], &s_log[0], sizeof(s_log[0]) * (LOG_N - 1));
    s_log[0].ms = millis();
    s_log[0].src = src;
    s_log[0].ok = ok;
    strlcpy(s_log[0].what, what, sizeof(s_log[0].what));
    if (s_logN < LOG_N) s_logN++;
    s_total++;
    s_gen++;
}
static bool s_loaded, s_on, s_fresh;        /* MCP is off until a person switches it on */
static uint16_t s_grants;                    /* and every grant (mcp_grants.h) until a person grants it */
#define s_danger ((s_grants & MCPG_BIT(MCPG_DANGER)) != 0)
#define s_loc    ((s_grants & MCPG_BIT(MCPG_LOC)) != 0)

/* -------------------------------------------------------------- settings */
static void load(void)
{
    if (s_loaded) return;
    s_loaded = true;
    Preferences p;
    s_fresh = true;
    if (p.begin(NVS_NS, true)) {
        s_on = p.getBool("on", false);
        /* the grants, one bit each, in one key; IRREVERSIBLE and LOCATION also under their own
         * keys, which firmware from before the grants keeps (and may have changed since): theirs */
        s_fresh = !p.isKey("grants");
        s_grants = (uint16_t)(p.getUShort("grants", 0) & MCPG_ALL);
        s_grants &= (uint16_t)~(MCPG_BIT(MCPG_DANGER) | MCPG_BIT(MCPG_LOC));
        if (p.getBool("danger", false)) s_grants |= MCPG_BIT(MCPG_DANGER);
        if (p.getBool("loc", false)) s_grants |= MCPG_BIT(MCPG_LOC);
        p.end();
    }
}

bool rb_mcp_on(void) { load(); return s_on; }
bool rb_mcp_danger(void) { load(); return s_danger; }
bool rb_mcp_loc(void) { load(); return s_loc; }
uint16_t rb_mcp_grants(void) { load(); return s_grants; }

static void save(void)
{
    Preferences p;
    if (!p.begin(NVS_NS, false)) return;
    p.putBool("on", s_on);
    p.putBool("danger", s_danger);
    p.putBool("loc", s_loc);
    if (!s_fresh) p.putUShort("grants", s_grants);   /* fresh: no grant set yet, the app may send its own */
    p.end();
}

static void setGrant(int g, bool on)
{
    if (on) s_grants |= MCPG_BIT(g);
    else s_grants &= (uint16_t)~MCPG_BIT(g);
    /* IRREVERSIBLE and LOCATION were kept before the grants: setting them leaves it fresh */
    if (g != MCPG_DANGER && g != MCPG_LOC) s_fresh = false;
    save();
    s_gen++;
}

/* `MCP {"on":...,"grants":{...}}`: every switch, for the phone app (recon_ctl.dart, case 'MCP') */
static void printJson(void)
{
    char j[320];
    mcp_grants_json(s_on, s_fresh, s_grants, j, sizeof j);
    Serial.printf("MCP %s\n", j);
}

/* `mcp`, for a person (the console, SETTINGS > MCP, the phone app); refused through MCP */
bool rb_mcp_console(const String &verb, const String &rest)
{
    if (verb != "mcp") return false;
    load();
    String r = rest;
    r.trim();
    r.toLowerCase();
    bool was = s_on;
    if (r == "on" || r == "off") {
        s_on = r == "on";
        save();
        s_gen++;
    } else if (r == "danger on" || r == "danger off") {
        setGrant(MCPG_DANGER, r == "danger on");
    } else if (r == "loc on" || r == "loc off" || r == "location on" || r == "location off") {
        setGrant(MCPG_LOC, r.endsWith(" on"));
    } else if (r == "json") {
        printJson();
        return true;
    } else if (r.startsWith("grant ")) {
        String a = r.substring(6);
        a.trim();
        int sp = a.lastIndexOf(' ');
        String key = sp < 0 ? a : a.substring(0, sp), val = sp < 0 ? String("") : a.substring(sp + 1);
        key.trim();
        int g = mcp_grant_find(key.c_str());
        if (g < 0 || (val != "on" && val != "off")) {
            Serial.println("ERR mcp grant: mcp grant devices|drones|wardrive|sensors|loc|mesh|files|control|danger on|off");
            return true;
        }
        setGrant(g, val == "on");
        printJson();
        return true;
    } else if (r.length()) {
        Serial.println("ERR usage: mcp [on | off | json | grant <grant> on|off | danger on | danger off | loc on | loc off]");
        return true;
    }
    Serial.printf("OK mcp %s, irreversible commands %s, location %s\n", s_on ? "on" : "off", s_danger ? "allowed" : "blocked",
                  s_loc ? "shared" : "off");
    printJson();
    if (s_on && !was)
        Serial.println("NOTE mcp: what MCP reads goes to the AI you connect; a cloud or enterprise AI sends it to its provider's "
                       "servers, which may keep it. A local model (Ollama) keeps it on your own hardware. MCP.md");
    return true;
}

/* ------------------------------------------------------------- the reply */
/* ArduinoJson in PSRAM: the S3's internal RAM is tight */
struct PsramAlloc : ArduinoJson::Allocator {
    void *allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
    void deallocate(void *p) override { heap_caps_free(p); }
    void *reallocate(void *p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
};
static PsramAlloc s_psram;

static char *s_red;                       /* a reply with its positions taken out (location off) */
static bool bufs(void)
{
    if (!s_out) s_out = (char *)heap_caps_malloc(OUT_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_cap) s_cap = (char *)heap_caps_malloc(CAP_CAP + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_red) s_red = (char *)heap_caps_malloc(CAP_CAP + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_out && s_cap && s_red;
}

/* Location off: every position in a reply becomes "[location off]". The console prints positions
 * (GPS, wardrive sightings, Remote ID drones and pilots, mesh nodes, the map's home) as decimal
 * degrees with 6 or 7 places; nothing else it prints has 5 or more, so a number with 5+ decimal
 * places and at most 3 whole digits is taken for a coordinate, whatever command printed it. */
static size_t redact(const char *in, size_t n, char *out, size_t cap)
{
    static const char k_off[] = "[location off]";
    const size_t kn = sizeof k_off - 1;
    size_t o = 0, i = 0;
    auto dig = [&](size_t k) { return k < n && in[k] >= '0' && in[k] <= '9'; };
    while (i < n && o < cap) {
        char p = i ? in[i - 1] : ' ';
        bool start = !((p >= '0' && p <= '9') || p == '.' || (p >= 'a' && p <= 'z') || (p >= 'A' && p <= 'Z') || p == '_');
        if (start && (dig(i) || (in[i] == '-' && dig(i + 1)))) {
            size_t j = in[i] == '-' ? i + 1 : i, d0 = j;
            while (dig(j)) j++;
            if (j - d0 <= 3 && j < n && in[j] == '.') {
                size_t f0 = ++j;
                while (dig(j)) j++;
                if (j - f0 >= 5) {
                    if (o + kn > cap) break;
                    memcpy(out + o, k_off, kn);
                    o += kn;
                    i = j;
                    continue;
                }
            }
        }
        out[o++] = in[i++];
    }
    return o;
}

static void put(const char *s, size_t n)
{
    if (s_outN + n >= OUT_CAP - 64) return;       /* room kept for the closing brackets */
    memcpy(s_out + s_outN, s, n);
    s_outN += n;
}
static void puts_(const char *s) { put(s, strlen(s)); }

/* JSON written across lines in the source (the tool list): MCP's stdio transport is one
 * message per line, so its line breaks are left out */
static void putOneLine(const char *s)
{
    for (const char *e; *s; s = e + 1) {
        e = strchr(s, '\n');
        if (!e) { puts_(s); return; }
        put(s, (size_t)(e - s));
    }
}

/* A JSON string's body: escaped, and only valid UTF-8 (a stray byte becomes '?') */
static void putEsc(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"') put("\\\"", 2);
        else if (c == '\\') put("\\\\", 2);
        else if (c == '\n') put("\\n", 2);
        else if (c == '\t') put("\\t", 2);
        else if (c == '\r') continue;
        else if (c < 0x20) {
            char e[8];
            snprintf(e, sizeof e, "\\u%04x", c);
            put(e, 6);
        } else if (c < 0x80) {
            put((const char *)&s[i], 1);
        } else {
            size_t len = c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
            bool ok = len && i + len <= n;
            for (size_t k = 1; ok && k < len; k++) ok = ((unsigned char)s[i + k] & 0xC0) == 0x80;
            if (ok) {
                put(&s[i], len);
                i += len - 1;
            } else {
                put("?", 1);
            }
        }
    }
}

static void begin(JsonVariantConst id)
{
    s_outN = 0;
    puts_("{\"jsonrpc\":\"2.0\",\"id\":");
    char ib[64];
    size_t n = serializeJson(id, ib, sizeof ib);
    put(n ? ib : "null", n ? n : 4);
}

/* the reply, one line, back on the link the request came in on */
static void send(uint8_t src)
{
    put("\n", 1);
    if (src == RBM_SRC_BLE) rb_ble_text((const uint8_t *)s_out, s_outN);
    else rb_out_usb_wait((const uint8_t *)s_out, s_outN, 400);
}

static void error(uint8_t src, JsonVariantConst id, int code, const char *msg)
{
    begin(id);
    char b[48];
    snprintf(b, sizeof b, ",\"error\":{\"code\":%d,\"message\":\"", code);
    puts_(b);
    putEsc(msg, strlen(msg));
    puts_("\"}}");
    send(src);
}

static char s_what[44];                   /* the call being answered, for the log */

static void toolResult(uint8_t src, JsonVariantConst id, const char *text, size_t n, bool isError)
{
    logCall(src, s_what, !isError);
    if (!s_loc) {                                   /* positions only while a person shares them */
        n = redact(text, n, s_red, CAP_CAP);
        text = s_red;
    }
    begin(id);
    puts_(",\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"");
    putEsc(text, n);
    puts_("\"}],\"isError\":");
    puts_(isError ? "true" : "false");
    puts_("}}");
    send(src);
}

/* ------------------------------------------------------- running commands */
/* One console line, its print kept at s_cap + at; the new length */
static size_t runInto(const char *line, size_t at)
{
    if (at >= CAP_CAP) return at;
    rb_out_capture_begin(s_cap + at, CAP_CAP - at);
    bool ours = rbmesh_console_line(line);
    size_t n = at + rb_out_capture_end();
    if (!ours && n < CAP_CAP) n += snprintf(s_cap + n, CAP_CAP - n, "ERR %s: not a Recon command\n", line);
    else if (n == at && n < CAP_CAP) n += snprintf(s_cap + n, CAP_CAP - n, "OK %s (done)\n", line);
    return n > CAP_CAP ? CAP_CAP : n;
}

static String verbOf(const String &line, String *rest)
{
    String l = line;
    l.trim();
    int sp = l.indexOf(' ');
    String v = sp < 0 ? l : l.substring(0, sp);
    if (rest) {
        *rest = sp < 0 ? String("") : l.substring(sp + 1);
        rest->trim();
        rest->toLowerCase();
    }
    v.toLowerCase();
    return v;
}

/* Why a line may not run through MCP, or nullptr */
static const char *refused(const String &line)
{
    String rest;
    String v = verbOf(line, &rest);
    if (v == "mcp") return "the MCP settings (on, irreversible, location) are a person's to change (on the Recon: SETTINGS > MCP, or the phone app)";
    if (v == "shot") return "a screenshot is a 220 KB dump for USB tools, not an MCP reply";
    if (v == "crash" && rest == "clear") return "clearing the crash record is a person's to do";
    if (v == "crash" && rest.startsWith("test")) return "a crash on purpose is a person's to run, on the console";
    if (v == "capget" && rest.startsWith("crash/")) return "the crash recorder's files go to USB tools alone, not an MCP reply";
    /* the card log's files are full of positions, sent as base64 the redaction cannot read */
    if (!s_loc && (v == "logget" || (v == "capget" && rest.startsWith("log/"))))
        return "the card's logs hold positions: they go over MCP only while a person shares location (SETTINGS > MCP > LOCATION)";
    static const char *const k_gated[] = {"wipe", "rwipe", "capdel", "logdel", "fwbegin", "fwdata", "fwdata64", "fwend", "fwself", "fwsend", "fwc5", "fwabort", "meshkey", "provisiondone", "blepin"};
    bool gated = v == "ble" && (rest.startsWith("forget") || rest == "0");
    /* the fleet key by sound: giving, taking, sending or accepting one (its state, stop and decline are not) */
    gated = gated || (v == "skey" && rest.length() && rest != "stats" && rest != "stop" && rest != "decline");
    gated = gated || (v == "sdfmt" && rest.length());   /* the SD card formatted (what card is in is not) */
    for (const char *g : k_gated) gated = gated || v == g;
    if (gated && !s_danger)
        return "irreversible commands are blocked over MCP; a person can allow them on the Recon (SETTINGS > MCP) or in the phone app";
#ifndef BOARD_OUISPY_XIAO   /* (the OUI-SPY board has no C5, so no SIGGEN) */
    /* SIGGEN puts the C5 on the air: a person starts it, or allows it here as they allow the above */
    if (v == "siggen" && rest.startsWith("start") && !s_danger)
        return "transmitting (siggen start) is a person's to start, on the Recon's SIGGEN screen; a person can allow it over MCP "
               "(SETTINGS > MCP, as for irreversible commands)";
    /* ...and its START is a button on that screen: no taps or presses there either */
    if (siggen_open() && !s_danger && (v == "uitap" || v == "uibtn" || v == "uihold" || v == "uipinch"))
        return "the SIGGEN screen is open, and its buttons put the C5 on the air: a person's to press (siggen stop and the other "
               "siggen settings still work); a person can allow it over MCP (SETTINGS > MCP, as for irreversible commands)";
    /* FREEDRIVER's CHECK joins the open networks around, CHECK NOW (net one) that one: only ever pressed by
     * hand, or allowed here the same way */
    if (v == "net" && rest.startsWith("on") && !s_danger)
        return "turning CHECK on (net on) and CHECK NOW (net one), which join open networks around, are a person's to do, on the "
               "Recon's FREEDRIVER screen or in the phone app; a person can allow it over MCP (SETTINGS > MCP, as for irreversible "
               "commands)";
    if (freedriver_open() && !s_danger && (v == "uitap" || v == "uibtn" || v == "uihold" || v == "uipinch"))
        return "the FREEDRIVER screen is open, and its CHECK buttons join the open networks around: a person's to press (net list "
               "reads them); a person can allow it over MCP (SETTINGS > MCP, as for irreversible commands)";
    /* FORMAT CARD's page has the button that erases the SD card: the same */
    if (sdfmt_open() && !s_danger && (v == "uitap" || v == "uibtn" || v == "uihold" || v == "uipinch"))
        return "the FORMAT CARD page is open, and its button erases the SD card: a person's to press (sdfmt says what card is in); "
               "a person can allow it over MCP (SETTINGS > MCP, as for irreversible commands)";
#endif
    return nullptr;
}

/* ------------------------------------------------------------------ tools */
#ifdef BOARD_OUISPY_XIAO
static const char k_instructions[] =
    "OUI SPY: an ESP32-S3 board with no screen (a long-range ESP-NOW mesh, the phone's Bluetooth link, GPS from the "
    "phone). Its one 2.4 GHz radio scans Bluetooth LE and 2.4 GHz Wi-Fi itself, taking turns with the mesh and the "
    "phone's link; it has no 5 GHz, FPV, SDR, 802.15.4 or Grove port. Start with recon_status. recon_command runs any "
    "console command, so it can do anything a person can; a command run with no or wrong arguments prints its usage. "
    "Sightings and detections stream to the phone app. Positions (GPS, sightings, drones and pilots, mesh nodes) come "
    "through only while a person has LOCATION on (in the phone app); otherwise they read [location off]: say so, and do "
    "not guess where anything is. Each kind of data and each change needs its grant, which a person switches on in the phone "
    "app (DEVICES, DRONES, WARDRIVE, SENSORS, LOCATION, MESH, CAPTURES, CONTROL, IRREVERSIBLE): a refused call names the "
    "missing grant; tell the user, and do not retry it.";

static const char k_tools[] = R"JSON([
{"name":"recon_status","title":"OUI SPY status","description":"Everything about the board now: node and uptime, the running mode, the mesh, the wardriver's counts and channels, GPS (the phone's; its position only while a person shares location) and the phone's Bluetooth link. Start here.","inputSchema":{"type":"object","properties":{}}},
{"name":"recon_command","title":"Run a console command","description":"Runs one console command on the board and returns what it printed: anything a person can do. Commands include: status, mode, wd (wardriver), gps, ble, blepin, blescan, filters, rid (Remote ID drones), det (detector), sniff, fox (foxhunt), pcap, capfiles, capget, capstop, cap, blue, mesh, rstatus, ralias, raudio, rident, rlocate, rpreset, rreboot, rwd, meshpush, mfadd, mfdel, alias (alias list: every name), nodealias, audio, ident, locate, preset, reboot, faa (faa list: every FAA record), faaput, dash list (the newest catches), det log (the catches kept for the phone app). A command with no or wrong arguments prints its usage. Irreversible ones (wipe, rwipe, capdel <name> and capdel * for every capture, fw*, meshkey, ble forget) are refused unless a person allowed them.","inputSchema":{"type":"object","properties":{"command":{"type":"string","description":"The command line, e.g. \"wd on\" or \"blue detector\""}},"required":["command"]}},
{"name":"wardrive","title":"Wardriver","description":"Turns the wardriver on or off, sets its Wi-Fi channels, or reports it: how many Wi-Fi and BLE devices it has, its channels and GPS. Its sightings stream to the phone app, which catches up on any it missed.","inputSchema":{"type":"object","properties":{"action":{"type":"string","enum":["status","on","off"]},"channels":{"type":"string","description":"Wi-Fi channels: all, 6, 1-6 or 1,6,11"}}}},
{"name":"identify","title":"Identify","description":"Flashes the board's LED and sounds its buzzer so a person can find it.","inputSchema":{"type":"object","properties":{"seconds":{"type":"integer","minimum":1,"maximum":120}}}}
])JSON";
#else
static const char k_instructions[] =
    "OUI SPY Recon: a handheld ESP32-S3 (screen, a long-range ESP-NOW mesh, the phone's Bluetooth link, GPS "
    "from the phone or onboard) with an ESP32-C5 co-processor that scans BLE, Wi-Fi 2.4 and 5 GHz and 802.15.4, receives "
    "5.8 GHz FPV video and reads Grove sensors. Start with recon_status. recon_command runs any console command, "
    "so it can do anything a person can; a command run with no or wrong arguments prints its usage. The screen is "
    "320x172 (uitap x y, uiswipe l|r|d, uibtn top|bottom hold zooms a list or the map in|out, uibtn top double: every light off|on, uibtn bottom double: back one level). Sightings and detections stream to the phone app. Positions (GPS, "
    "sightings, drones and pilots, mesh nodes, the map's home) come through only while a person has LOCATION on "
    "(SETTINGS > MCP); otherwise they read [location off]: say so, and do not guess where anything is. Each kind of "
    "data and each change needs its grant, which a person switches on (SETTINGS > MCP on the Recon, or the phone app): "
    "DEVICES, DRONES, WARDRIVE, SENSORS, LOCATION, MESH, CAPTURES, CONTROL, IRREVERSIBLE. A refused call names the "
    "missing grant: tell the user, and do not retry it.";

static const char k_tools[] = R"JSON([
{"name":"recon_status","title":"Recon status","description":"Everything about the Recon now: node and uptime, the running mode, the mesh, the wardriver's counts and channels, GPS (the phone's or onboard; its position only while a person shares location), battery, the C5 co-processor, the phone's Bluetooth link and the screen theme. Start here.","inputSchema":{"type":"object","properties":{}}},
{"name":"recon_command","title":"Run a console command","description":"Runs one console command on the Recon and returns what it printed: anything a person can do. Commands include: status, mode, wd (wardriver), gps, bat, c5, ble, theme, filters, rid (Remote ID drones), det (detector), sniff, fox (foxhunt), pcap, capfiles, capget, capstop, log (the card log: what it writes, on|off, a kind on|off, new, mount, eject, sync), logfiles, logget, sdfmt (the SD card in the slot: its size, what is on it; sdfmt yes formats it, only once a person allowed it), fpv (5.8 GHz video receiver), mic (the microphone: levels, on|off), siggen (the C5 as a test signal generator: settings, stop; start only once a person allowed it), net (FREEDRIVER: net list, the open networks and which reach the internet; net on, the check, and net one <bssid>, a check of that one, only once a person allowed them), c5boot, blue, uiopen, uitap, uiswipe, uihold, uipinch, uibtn, uiscreen (the 320x172 screen), map, mapopen, maplayer, mapopt, mapsd, maphome, mesh, rstatus, ralias, raudio, rident, rlocate, rpreset, rreboot, rwd, meshpush, mfadd, mfdel, alias (alias list: every name), nodealias, audio, ident, locate, preset, reboot, wifi, faa (faa list: every FAA record), faaput, dash list (the DASH screen's newest catches), det log (the catches kept for the phone app). A command with no or wrong arguments prints its usage. Irreversible ones (wipe, rwipe, capdel <name> and capdel * for every capture, logdel, sdfmt yes, fw*, meshkey, ble forget) are refused unless a person allowed them.","inputSchema":{"type":"object","properties":{"command":{"type":"string","description":"The command line, e.g. \"wd on\" or \"uiopen dash 5\""}},"required":["command"]}},
{"name":"wardrive","title":"Wardriver","description":"Turns the wardriver on or off, sets its Wi-Fi channels, or reports it: how many Wi-Fi, BLE and 802.15.4 devices it has, its channels and GPS. Its sightings stream to the phone app, which catches up on any it missed.","inputSchema":{"type":"object","properties":{"action":{"type":"string","enum":["status","on","off"]},"channels":{"type":"string","description":"Wi-Fi channels: all, 6, 1-6 or 1,6,11"}}}},
{"name":"open_app","title":"Open a screen","description":"Shows an app on the Recon's own screen. dash also takes a view.","inputSchema":{"type":"object","properties":{"app":{"type":"string","enum":["home","live","fpv","modes","pcap","dash","mesh","settings","about","wardrive","sensors","mcp","mic"]},"view":{"type":"string","enum":["overview","alerts","devices","fleet","drones","map"]}},"required":["app"]}},
{"name":"grove_sensors","title":"Grove sensors","description":"What is plugged into the Recon's Grove port (M5Stack and Seeed units, found by themselves, and each unit behind M5Stack's PaHub on its channel) and its latest readings: temperature, humidity, pressure, CO2, TVOC, light, IR temperature, a thermal camera's hottest, coldest and centre, distance, weight, presence and motion, heading, acceleration, colour; and with M5Stack's UnitV2 camera on the port, what its function finds (its boxes, a code's content, the best match).","inputSchema":{"type":"object","properties":{}}},
{"name":"set_theme","title":"Screen theme","description":"Sets the Recon's screen colours: 1 RECON, 2 NEON, 3 SYNTH, 4 GRID, 5 MIAMI, 6 ICE, 7 PLASMA, 8 ABYSS, 9 AURORA, 10 COBALT, 11 OUTRUN, 12 BLACKLIGHT (a number or a name).","inputSchema":{"type":"object","properties":{"theme":{"type":"string"}},"required":["theme"]}},
{"name":"identify","title":"Identify","description":"Flashes the Recon's LEDs and sounds its buzzer so a person can find it.","inputSchema":{"type":"object","properties":{"seconds":{"type":"integer","minimum":1,"maximum":120}}}}
])JSON";
#endif

static void call(uint8_t src, JsonVariantConst id, JsonVariantConst params)
{
    const char *name = params["name"] | "";
    JsonVariantConst a = params["arguments"];
    /* the gist for the AI screen: the tool, and its command, app or action */
    const char *gist = "";
    for (const char *k : {"command", "app", "action", "theme"})
        if (a[k].is<const char *>()) {
            gist = a[k].as<const char *>();
            break;
        }
    snprintf(s_what, sizeof s_what, "%s%s%s", name, *gist ? " " : "", gist);
    size_t n = 0;
    char line[256];
    /* the grants this call needs: the phone app's rules (mcp_grants.h); none for device health */
    {
        char miss[112];
        uint16_t needs = mcp_tool_needs(name, a["command"] | "", a["action"] | "", a["channels"] | "");
        if (mcp_missing(needs, s_grants, miss, sizeof miss)) {
            n = snprintf(s_cap, CAP_CAP, "refused: %s not granted (SETTINGS > MCP on the Recon, or Settings > MCP in the phone app)", miss);
            toolResult(src, id, s_cap, n, true);
            return;
        }
    }
    if (!strcmp(name, "recon_status")) {
#ifdef BOARD_OUISPY_XIAO
        static const char *const verbs[] = {"status", "mode", "wd", "gps", "ble", "mcp"};
#else
        static const char *const verbs[] = {"status", "mode", "wd", "gps", "bat", "c5", "ble", "theme", "mcp"};
#endif
        for (const char *v : verbs) {
            n += snprintf(s_cap + n, CAP_CAP - n, "## %s\n", v);
            if (n >= CAP_CAP) break;
            n = runInto(v, n);
        }
        toolResult(src, id, s_cap, n, false);
        return;
    }
    if (!strcmp(name, "recon_command")) {
        String cmd = a["command"] | "";
        cmd.trim();
        if (!cmd.length()) { toolResult(src, id, "command is empty", 16, true); return; }
        if (const char *why = refused(cmd)) {
            n = snprintf(s_cap, CAP_CAP, "refused: %s", why);
            toolResult(src, id, s_cap, n, true);
            return;
        }
        n = runInto(cmd.c_str(), 0);
        toolResult(src, id, s_cap, n, n >= 4 && !strncmp(s_cap, "ERR ", 4));
        return;
    }
    if (!strcmp(name, "wardrive")) {
        String act = a["action"] | "status";
        const char *ch = a["channels"] | "";
        if (act == "on" || act == "off") {
            snprintf(line, sizeof line, "wd %s", act.c_str());
            n = runInto(line, n);
        }
        if (*ch) {
            snprintf(line, sizeof line, "wd ch %s", ch);
            n = runInto(line, n);
        }
        n = runInto("wd", n);
        toolResult(src, id, s_cap, n, false);
        return;
    }
#ifndef BOARD_OUISPY_XIAO   /* the screen's and the Grove port's tools: the Recon's alone */
    if (!strcmp(name, "open_app")) {
        const char *app = a["app"] | "";
        const char *view = a["view"] | "";
        static const struct { const char *name; int idx; } k_apps[] = {
            {"live", APP_IDX_live}, {"fpv", APP_IDX_video}, {"modes", APP_IDX_blue}, {"pcap", APP_IDX_capture},
            {"dash", APP_IDX_dash}, {"mesh", APP_IDX_mesh}, {"settings", APP_IDX_settings}, {"about", APP_IDX_about},
            {"wardrive", APP_IDX_wardrive}, {"sensors", APP_IDX_sensors}, {"mcp", APP_IDX_ai}, {"mic", APP_IDX_mic},
        };
        static const char *const k_views[] = {"overview", "alerts", "devices", "fleet", "drones", "map"};
        line[0] = 0;
        if (!strcmp(app, "home")) snprintf(line, sizeof line, "uiopen home");
        else if (!strcmp(app, "dash") && *view) {
            for (int i = 0; i < 6; i++)
                if (!strcmp(view, k_views[i])) snprintf(line, sizeof line, "uiopen dash %d", i);
        } else {
            for (auto &x : k_apps)
                if (!strcmp(app, x.name)) snprintf(line, sizeof line, "uiopen app %d", x.idx);
        }
        if (!line[0]) { toolResult(src, id, "unknown app or view", 19, true); return; }
        n = runInto(line, 0);
        toolResult(src, id, s_cap, n, n >= 4 && !strncmp(s_cap, "ERR ", 4));
        return;
    }
    if (!strcmp(name, "grove_sensors")) {
        const sensor_val_t *v = nullptr;
        int nv = sensors_vals(&v);
        uint32_t now = millis();
        n = 0;
        /* appended to s_cap, never past it; capEsc: a string's body, escaped */
        auto capf = [&](const char *fmt, ...) {
            if (n >= CAP_CAP) return;
            va_list ap;
            va_start(ap, fmt);
            int k = vsnprintf(s_cap + n, CAP_CAP - n, fmt, ap);
            va_end(ap);
            if (k > 0) n += k;
        };
        auto capEsc = [&](const char *t) {
            for (; *t && n + 7 < CAP_CAP; t++) {
                unsigned char c = (unsigned char)*t;
                if (c == '"' || c == '\\') {
                    s_cap[n++] = '\\';
                    s_cap[n++] = (char)c;
                } else if (c < 0x20) n += snprintf(s_cap + n, CAP_CAP - n, "\\u%04x", c);
                else s_cap[n++] = (char)c;
            }
            s_cap[n < CAP_CAP ? n : CAP_CAP] = 0;
        };
        capf("{\"reporting\":%s,\"unit\":\"%s\",\"chips\":\"%s\",\"sda\":%d,\"scl\":%d", sensors_heard() ? "true" : "false",
             sensors_unit(), sensors_list(), sensors_sda(), sensors_scl());
        if (sensors_hub()) {                    /* M5Stack's PaHub: each channel's unit */
            capf(",\"hub\":[");
            bool first = true;
            for (int ch = 0; ch < SENSORS_HUB_CHS; ch++) {
                if (!sensors_hub_unit(ch)[0]) continue;
                capf("%s{\"ch\":%d,\"unit\":\"%s\",\"chips\":\"%s\"}", first ? "" : ",", ch, sensors_hub_unit(ch),
                     sensors_hub_list(ch));
                first = false;
            }
            capf("]");
        }
        capf(",\"readings\":[");
        for (int i = 0; i < nv; i++) {
            capf("%s{\"key\":\"%s\",\"what\":\"%s\",\"value\":\"", i ? "," : "", v[i].key, sensors_label(v[i].key));
            capEsc(v[i].val);
            capf("\",\"chip\":\"%s\"", v[i].chip);
            if (v[i].ch >= 0) capf(",\"ch\":%d", v[i].ch);
            capf(",\"age_s\":%lu}", (unsigned long)((now - v[i].at) / 1000));
        }
        capf("]");
        bool warmed = false;                    /* a chip warming up (the TVOC unit's first 15 s): no reading from it yet */
        for (int ch = -1; ch < SENSORS_HUB_CHS; ch++) {
            const char *wc;
            int w = sensors_warmup(ch, &wc);
            if (!w) continue;
            capf("%s{\"chip\":\"%s\"", warmed ? "," : ",\"warming_up\":[", wc);
            if (ch >= 0) capf(",\"ch\":%d", ch);
            capf(",\"seconds_to_reading\":%d}", w);
            warmed = true;
        }
        if (warmed) capf("]");
        sensors_image_t im;
        if (sensors_image(&im)) {               /* a thermal camera's last frame, its readings (the picture: the app) */
            capf(",\"thermal\":{\"cols\":%d,\"rows\":%d,\"hottest_c\":%.2f,\"coldest_c\":%.2f", im.w, im.h, im.hi / 100.0f,
                 im.lo / 100.0f);
            if (im.ctr != INT16_MIN) capf(",\"center_c\":%.2f", im.ctr / 100.0f);
            if (im.amb != INT16_MIN) capf(",\"ambient_c\":%.2f", im.amb / 100.0f);
            capf(",\"age_s\":%lu}", (unsigned long)((now - im.at) / 1000));
        }
        if (sensors_cam_on()) {                 /* the UnitV2 camera: its function and what it found */
            const sensors_cam_t *k = sensors_cam();
            capf(",\"camera\":{\"function\":\"");
            capEsc(k->fn);
            capf("\"");
            if (k->n >= 0) capf(",\"found\":%d", k->n);
            capf(",\"objects\":[");
            for (int i = 0; i < k->nobj; i++) {
                capf("%s{\"type\":\"", i ? "," : "");
                capEsc(k->obj[i].type);
                capf("\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d", k->obj[i].x, k->obj[i].y, k->obj[i].w, k->obj[i].h);
                if (k->obj[i].p >= 0) capf(",\"confidence_pct\":%d", k->obj[i].p);
                capf("}");
            }
            capf("],\"frame\":[640,480]");
            if (k->txt[0]) {
                capf(",\"text\":\"");
                capEsc(k->txt);
                capf("\"%s", k->more ? ",\"text_cut\":true" : "");
            }
            if (k->sc >= 0) capf(",\"score_pct\":%d", k->sc);
            if (k->lane) capf(",\"lane\":{\"x\":%d,\"y\":%d,\"slope\":%.3f}", k->lx, k->ly, k->lk);
            if (k->at) capf(",\"age_s\":%lu", (unsigned long)((now - k->at) / 1000));
            capf("}");
        }
        capf(",\"note\":\"%s\"}", !sensors_heard() ? "the C5 has not reported the Grove port lately (it does every 10 s)"
                                  : !sensors_unit()[0] ? "nothing is plugged into the Grove port"
                                                       : "readings refresh every few seconds; console: grove, grove cam [function], grove tare");
        toolResult(src, id, s_cap, n > CAP_CAP ? CAP_CAP : n, false);
        return;
    }
    if (!strcmp(name, "set_theme")) {
        String t = a["theme"].is<int>() ? String(a["theme"].as<int>()) : String(a["theme"] | "");
        snprintf(line, sizeof line, "theme %s", t.c_str());
        n = runInto(line, 0);
        toolResult(src, id, s_cap, n, n >= 4 && !strncmp(s_cap, "ERR ", 4));
        return;
    }
#endif
    if (!strcmp(name, "identify")) {
        int secs = a["seconds"] | 10;
        snprintf(line, sizeof line, "ident %d", secs);
        n = runInto(line, 0);
        toolResult(src, id, s_cap, n, false);
        return;
    }
    error(src, id, -32602, "unknown tool");
}

/* ---------------------------------------------------------------- the server */
bool rbmesh_mcp(const char *line, uint8_t src)
{
    if (!strstr(line, "\"jsonrpc\"")) return false;   /* not MCP: the console has it */
    if (!bufs()) return true;
    load();
    JsonDocument doc(&s_psram);
    if (deserializeJson(doc, line)) {
        error(src, JsonVariantConst(), -32700, "Parse error");
        return true;
    }
    JsonVariantConst id = doc["id"];
    const char *method = doc["method"] | "";
    bool request = !id.isNull() && *method;
    if (!request) return true;                         /* a notification, or a reply to us: nothing to say */
    if (!s_on) {
        error(src, id, -32001, "MCP is switched off on this Recon (SETTINGS > MCP, or the phone app)");
        return true;
    }
    if (!strcmp(method, "initialize")) {
        char who[44];
        snprintf(who, sizeof who, "connected: %s", (const char *)(doc["params"]["clientInfo"]["name"] | "a client"));
        logCall(src, who, true);
        const char *want = doc["params"]["protocolVersion"] | "";
        const char *ver = !strcmp(want, "2025-06-18") || !strcmp(want, "2025-03-26") || !strcmp(want, "2024-11-05") ? want : "2025-06-18";
        begin(id);
        puts_(",\"result\":{\"protocolVersion\":\"");
        puts_(ver);
#ifdef BOARD_OUISPY_XIAO
        puts_("\",\"capabilities\":{\"tools\":{\"listChanged\":false}},\"serverInfo\":{\"name\":\"oui-spy\",\"title\":\"OUI SPY\",\"version\":\"");
#else
        puts_("\",\"capabilities\":{\"tools\":{\"listChanged\":false}},\"serverInfo\":{\"name\":\"oui-spy-recon\",\"title\":\"OUI SPY Recon\",\"version\":\"");
#endif
        putEsc(FW_BUILD, strlen(FW_BUILD));
        puts_("\"},\"instructions\":\"");
        putEsc(k_instructions, sizeof(k_instructions) - 1);
        puts_("\"}}");
        send(src);
    } else if (!strcmp(method, "ping")) {
        begin(id);
        puts_(",\"result\":{}}");
        send(src);
    } else if (!strcmp(method, "tools/list")) {
        begin(id);
        puts_(",\"result\":{\"tools\":");
        putOneLine(k_tools);
        puts_("}}");
        send(src);
    } else if (!strcmp(method, "tools/call")) {
        call(src, id, doc["params"]);
    } else if (!strcmp(method, "resources/list")) {
        begin(id);
        puts_(",\"result\":{\"resources\":[]}}");
        send(src);
    } else if (!strcmp(method, "resources/templates/list")) {
        begin(id);
        puts_(",\"result\":{\"resourceTemplates\":[]}}");
        send(src);
    } else if (!strcmp(method, "prompts/list")) {
        begin(id);
        puts_(",\"result\":{\"prompts\":[]}}");
        send(src);
    } else {
        error(src, id, -32601, "Method not found");
    }
    return true;
}
