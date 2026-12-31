/**
 * mcp_grants.c - the MCP grants' rules (mcp_grants.h). Kept word for word with the phone app's
 * reconRefusal and reconCommandNeeds (app/lib/data/mcp_app_tools.dart): the Recon's firmware and
 * the app must refuse the same calls, or a desktop AI over USB would get what the app withholds.
 */
#include "mcp_grants.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static const char *const k_keys[MCPG_N] = {"devices", "drones", "wardrive", "sensors", "loc",
                                           "mesh", "files", "control", "danger"};
static const char *const k_labels[MCPG_N] = {"DEVICES", "DRONES", "WARDRIVE", "SENSORS", "LOCATION",
                                             "MESH", "CAPTURES", "CONTROL", "IRREVERSIBLE"};

const char *mcp_grant_key(int g) { return g >= 0 && g < MCPG_N ? k_keys[g] : ""; }
const char *mcp_grant_label(int g) { return g >= 0 && g < MCPG_N ? k_labels[g] : ""; }

static bool ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    return !*a && !*b;
}

int mcp_grant_find(const char *key)
{
    if (!key) return -1;
    for (int g = 0; g < MCPG_N; g++)
        if (ieq(key, k_keys[g]) || ieq(key, k_labels[g])) return g;
    if (ieq(key, "location")) return MCPG_LOC;
    if (ieq(key, "irreversible")) return MCPG_DANGER;
    if (ieq(key, "captures")) return MCPG_FILES;
    return -1;
}

static bool in(const char *v, const char *const *set, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (!strcmp(v, set[i])) return true;
    return false;
}
#define IN(v, set) in((v), (set), sizeof(set) / sizeof((set)[0]))

static bool starts(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }

#define B(g) MCPG_BIT(MCPG_##g)

uint16_t mcp_command_needs(const char *line)
{
    /* the line lower-cased and split on blanks: v the verb, rest the other words joined by one
     * space (the app: line.trim().toLowerCase().split(RegExp(r'\s+'))) */
    char v[32] = "", rest[224] = "";
    size_t nv = 0, nr = 0;
    int word = 0;
    const char *p = line ? line : "";
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        if (word > 0 && word > 1 && nr + 1 < sizeof rest) rest[nr++] = ' ';
        while (*p && !isspace((unsigned char)*p)) {
            char c = (char)tolower((unsigned char)*p++);
            if (word == 0) {
                if (nv + 1 < sizeof v) v[nv++] = c;
            } else if (nr + 1 < sizeof rest) {
                rest[nr++] = c;
            }
        }
        word++;
    }
    v[nv] = 0;
    rest[nr] = 0;
    const bool bare = word <= 1;

    static const char *const health[] = {"status", "mode", "bat", "c5", "version", "help", "mcp"};
    /* (blepin, read or set: whoever has the pairing PIN can pair a phone) */
    static const char *const irreversible[] = {"wipe", "rwipe", "capdel", "logdel", "meshkey", "provisiondone", "blepin"};
    static const char *const other_nodes[] = {"rstatus", "ralias", "raudio", "rident", "rlocate", "rpreset",
                                              "rreboot", "rwd", "meshpush", "mfadd", "mfdel", "nodealias"};
    static const char *const screens[] = {"uiopen", "uitap", "uiswipe", "uihold", "uipinch", "map",
                                          "mapopen", "maplayer", "mapopt", "mapsd", "maphome"};

    if (IN(v, irreversible) || starts(v, "fw") || (!strcmp(v, "ble") && (starts(rest, "forget") || !strcmp(rest, "0"))))
        return B(DANGER);
    /* skey, the fleet key by sound: its state read; stopping it; giving, taking, sending or accepting one
     * hands the fleet key on (or replaces it), as meshkey does */
    if (!strcmp(v, "skey")) {
        if (bare || !strcmp(rest, "stats")) return B(MESH);
        if (!strcmp(rest, "stop") || !strcmp(rest, "decline")) return (uint16_t)(B(MESH) | B(CONTROL));
        return B(DANGER);
    }
    /* sdfmt: the card in the slot, its size and what kind it is; sdfmt yes formats it */
    if (!strcmp(v, "sdfmt")) return bare ? 0 : B(DANGER);
    /* SIGGEN's START puts the C5 on the air; its state is only read, its settings and STOP change things */
    if (!strcmp(v, "siggen")) return bare ? 0 : starts(rest, "start") ? (uint16_t)(B(CONTROL) | B(DANGER)) : B(CONTROL);
    /* net, FREEDRIVER: its state, its networks and its last checks read; net on has the C5 join the open
     * networks around, and net one that one ("on" begins both): a person's to press, as SIGGEN's START is; the
     * rest are its settings and a check asked for again */
    if (!strcmp(v, "net")) {
        if (bare || !strcmp(rest, "list") || !strcmp(rest, "log")) return B(WARDRIVE);
        return starts(rest, "on") ? (uint16_t)(B(WARDRIVE) | B(CONTROL) | B(DANGER)) : (uint16_t)(B(WARDRIVE) | B(CONTROL));
    }
    if (IN(v, health) || ((!strcmp(v, "ble") || !strcmp(v, "theme") || !strcmp(v, "tempunit") || !strcmp(v, "carmode") ||
                           !strcmp(v, "gps") || !strcmp(v, "log")) && bare))
        return 0;
    if (IN(v, other_nodes)) return B(MESH);
    /* meshcount: the link counters read; meshcount clear zeroes them */
    if (!strcmp(v, "mesh") || !strcmp(v, "meshcount")) return bare ? B(MESH) : (uint16_t)(B(MESH) | B(CONTROL));
    if (!strcmp(v, "wd")) return bare || !strcmp(rest, "status") ? B(WARDRIVE) : (uint16_t)(B(WARDRIVE) | B(CONTROL));
    if (!strcmp(v, "rid")) return bare ? B(DRONES) : (uint16_t)(B(DRONES) | B(CONTROL));
    /* grove: the Grove port read; grove cam alone lists the UnitV2's functions; grove thermal counts a
     * thermal camera's frames; grove send puts a message on the serial unit's mesh; grove cam <function>
     * and grove tare change the unit; grove mode alone reads the port's mode, grove mode <mode> sets it */
    if (!strcmp(v, "grove")) {
        if (bare || !strcmp(rest, "cam") || !strcmp(rest, "thermal") || !strcmp(rest, "mode")) return B(SENSORS);
        if (starts(rest, "send")) return (uint16_t)(B(SENSORS) | B(MESH) | B(CONTROL));
        return (uint16_t)(B(SENSORS) | B(CONTROL));
    }
    /* tracker: how fast the radars' people come and the motion tracker draws them (rates and times, no places) */
    if (!strcmp(v, "tracker")) return bare ? B(SENSORS) : (uint16_t)(B(SENSORS) | B(CONTROL));
    /* rarray: the radar arrays PRESENCE draws (radar_array_core.h): listed; set, deleted or cleared (no places) */
    if (!strcmp(v, "rarray")) return bare || !strcmp(rest, "list") ? B(SENSORS) : (uint16_t)(B(SENSORS) | B(CONTROL));
    if (!strcmp(v, "faaput")) return (uint16_t)(B(DRONES) | B(CONTROL));
    if (!strcmp(v, "det") || !strcmp(v, "fox"))
        return bare || !strcmp(rest, "devices") || !strcmp(rest, "filters") || !strcmp(rest, "near") ? B(DEVICES)
                                                                                                        : (uint16_t)(B(DEVICES) | B(CONTROL));
    if (!strcmp(v, "filters") || !strcmp(v, "flock")) return bare || !strcmp(rest, "ouis") ? B(DEVICES) : (uint16_t)(B(DEVICES) | B(CONTROL));
    if (!strcmp(v, "alias")) return (uint16_t)(B(DEVICES) | B(CONTROL));
    if (!strcmp(v, "capfiles") || !strcmp(v, "logfiles") || !strcmp(v, "capget") || !strcmp(v, "logget")) return B(FILES);
    if (!strcmp(v, "pcap") || !strcmp(v, "sniff")) return bare ? B(FILES) : (uint16_t)(B(FILES) | B(CONTROL));
    if (!strcmp(v, "capstop")) return (uint16_t)(B(FILES) | B(CONTROL));
    if (IN(v, screens)) return B(CONTROL);
    return B(CONTROL);   /* everything else changes something (modes, the theme, audio, wifi, reboot ...) */
}

uint16_t mcp_tool_needs(const char *tool, const char *cmd, const char *action, const char *channels)
{
    if (!tool) tool = "";
    if (!strcmp(tool, "recon_status")) return 0;                /* device health */
    if (!strcmp(tool, "grove_sensors")) return B(SENSORS);
    if (!strcmp(tool, "wardrive")) {
        bool change = (action && (!strcmp(action, "on") || !strcmp(action, "off"))) || (channels && *channels);
        return change ? (uint16_t)(B(WARDRIVE) | B(CONTROL)) : B(WARDRIVE);
    }
    if (!strcmp(tool, "open_app") || !strcmp(tool, "set_theme") || !strcmp(tool, "identify")) return B(CONTROL);
    if (!strcmp(tool, "recon_command")) return mcp_command_needs(cmd);
    return B(CONTROL);                                          /* a tool this does not know: it may change things */
}

int mcp_missing(uint16_t needs, uint16_t granted, char *out, size_t cap)
{
    int n = 0;
    size_t o = 0;
    if (cap) out[0] = 0;
    for (int g = 0; g < MCPG_N; g++) {
        if (!(needs & MCPG_BIT(g)) || (granted & MCPG_BIT(g))) continue;
        int w = snprintf(out + o, o < cap ? cap - o : 0, "%s%s", n ? ", " : "", k_labels[g]);
        if (w > 0) o = o + (size_t)w < cap ? o + (size_t)w : (cap ? cap - 1 : 0);
        n++;
    }
    return n;
}

size_t mcp_grants_json(bool on, bool fresh, uint16_t granted, char *out, size_t cap)
{
    size_t o = 0;
    int w = snprintf(out, cap, "{\"on\":%s,%s\"grants\":{", on ? "true" : "false", fresh ? "\"fresh\":true," : "");
    if (w < 0) return 0;
    o = (size_t)w;
    for (int g = 0; g < MCPG_N && o < cap; g++) {
        w = snprintf(out + o, cap - o, "%s\"%s\":%s", g ? "," : "", k_keys[g], (granted & MCPG_BIT(g)) ? "true" : "false");
        if (w < 0) return o;
        o += (size_t)w;
    }
    if (o < cap) {
        w = snprintf(out + o, cap - o, "}}");
        if (w > 0) o += (size_t)w;
    }
    return o < cap ? o : cap - 1;
}
