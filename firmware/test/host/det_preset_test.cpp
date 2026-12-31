// Host test of the Detector's presets (lib/blue_modes/src/det_presets.h, the code the Recon runs)
// against stand-ins for the raw detector's names: a first run's defaults, ON / OFF by a preset's
// own signatures (AXON and POLICE share two), turning one off keeping what a preset still on
// needs, ALL ON / ALL OFF, the filters that are no preset's, old OUIs saved without colons; an
// older Recon's list brought up to the tables' revision once, its first run marked or not
// (trackers renewed, MESHTASTIC's own filter out: off by default since revision 4, back on by its
// button and then kept), and the trackers preset's state that the Find Hub check follows.
#include <Arduino.h>
#include <strings.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

/* ------------------------------------------------- the raw detector's names (raw/detector.cpp) */
enum FilterType : uint8_t {
    FT_MAC_PREFIX = 0, FT_FULL_MAC = 1, FT_COMPANY_ID = 2, FT_SERVICE_UUID_16 = 3, FT_NAME_SUBSTRING = 4,
    FT_META_COMPOSITE = 5, FT_SERVICE_UUID_128 = 8, FT_COMPANY_DATA = 9, FT_NAME_PREFIX = 10, FT_NAME_PATTERN = 11,
};
struct TargetFilter {
    String identifier;
    bool isFullMAC;
    String description;
    FilterType type = FT_MAC_PREFIX;
};
struct PresetEntry {
    FilterType type;
    const char *identifier;
    const char *description;
};
static const PresetEntry PRESET_META[] = {
    { FT_META_COMPOSITE, "0x0D53+0xFD5F", "Composite: Luxottica CID + Meta svc UUID, or Ray-Ban/Wayfarer/Oakley Meta name" },
};
static const size_t PRESET_META_COUNT = sizeof(PRESET_META) / sizeof(PRESET_META[0]);
static const PresetEntry PRESET_AXON[] = {
    { FT_MAC_PREFIX, "0025DF", "Axon Enterprise OUI (IEEE)" },
    { FT_COMPANY_ID, "034D", "TASER International CID (Axon body cams)" },
    { FT_SERVICE_UUID_16, "FC81", "Axon Enterprise service UUID" },
    { FT_SERVICE_UUID_16, "FE6B", "TASER International service UUID" },
    { FT_SERVICE_UUID_16, "FE6C", "TASER International service UUID" },
};
static const size_t PRESET_AXON_COUNT = sizeof(PRESET_AXON) / sizeof(PRESET_AXON[0]);

static std::vector<TargetFilter> targetFilters;
static int g_saves, g_stops;
static uint32_t g_now = 1000;
static void saveConfiguration() { g_saves++; }
/* NimBLEScan as rb_scan.cpp leaves it: a refused stop (a report still being handed over after
 * 1.5 s) returns false, and the scan reads as stopped all the same. */
struct FakeScan {
    bool on = true, refuse = false;
    bool isScanning() { return on; }
    bool stop() { on = false; g_stops++; return !refuse; }
};
static FakeScan g_scan;
static FakeScan *pBLEScan = &g_scan;
static struct {
    std::map<std::string, bool> b;
    std::map<std::string, uint8_t> u;
    std::string ns;
    bool begin(const char *n, bool) { ns = n; return true; }
    void end() {}
    bool getBool(const char *k, bool d) { auto it = b.find(ns + "/" + k); return it == b.end() ? d : it->second; }
    size_t putBool(const char *k, bool v) { b[ns + "/" + k] = v; return 1; }
    uint8_t getUChar(const char *k, uint8_t d) { auto it = u.find(ns + "/" + k); return it == u.end() ? d : it->second; }
    size_t putUChar(const char *k, uint8_t v) { u[ns + "/" + k] = v; return 1; }
} preferences;
static struct {
    int printf(const char *f, ...)
    {
        va_list a;
        va_start(a, f);
        int n = vprintf(f, a);
        va_end(a);
        return n;
    }
} rb_serial;
uint32_t millis() { return g_now; }

#define BOARD_OUISPY_RECON
namespace {
#include "det_presets.h"
}

static int g_fail, g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static bool has(FilterType t, const char *id)
{
    for (const TargetFilter &f : targetFilters) if (f.type == t && f.identifier == id) return true;
    return false;
}
static void add(FilterType t, const char *id)
{
    TargetFilter f;
    f.type = t;
    f.identifier = id;
    f.isFullMAC = t == FT_FULL_MAC;
    f.description = "mine";
    targetFilters.push_back(f);
}
static size_t entries(const char *name) { const RbPreset *p = findPreset(name); return p ? p->n : 0; }
static void addD(FilterType t, const char *id, const char *d)
{
    add(t, id);
    targetFilters.back().description = d;
}
static String descOf(FilterType t, const char *id)
{
    for (const TargetFilter &f : targetFilters) if (f.type == t && f.identifier == id) return f.description;
    return "";
}
/* A Recon an older image ran: its first run done, no revision kept. */
static void olderRecon()
{
    preferences.b.clear();
    preferences.u.clear();
    preferences.b["ouispy/rbdef"] = true;
    targetFilters.clear();
}
/* A Recon whose list is older than the first-run mark (d83c856): no rbdef, no revision. The
 * user's own Recon was one; revision 2 skipped its list and marked it 2 as it was. */
static void unmarkedRecon()
{
    preferences.b.clear();
    preferences.u.clear();
    targetFilters.clear();
}
/* The trackers preset as the older table put it in. */
static void oldTrackers()
{
    for (const char *id : { "FD5A", "FEED", "FEEC", "FD84", "FE33", "FE65", "FA25" }) addD(FT_SERVICE_UUID_16, id, "Tracker: Tile tracker");
    addD(FT_COMPANY_ID, "067C", "Tracker: Tile (mfr data)");
    addD(FT_COMPANY_ID, "08C3", "Tracker: Chipolo (mfr data)");
}

int main()
{
    static const char *const dflt[] = { "axon", "meta", "ipro", "flipper", "police", "drones", "wearables" };

    /* a first run: an empty list and no rbdef: trackers, vehicles and meshtastic off, saved once */
    rbDetLoaded();
    for (const char *n : dflt) CHECK(presetState(n) == 1, "first run: %s on", n);
    CHECK(presetState("vehicles") == 0, "first run: vehicles off");
    CHECK(presetState("meshtastic") == 0, "first run: meshtastic off");
    size_t want = 0;
    for (const char *n : dflt) want += entries(n);
    want -= 2;                                     /* FE6B and FE6C once: axon's and police's */
    CHECK(targetFilters.size() == want, "first run: %zu filters, want %zu", targetFilters.size(), want);
    CHECK(g_saves == 1, "first run: saved %d times", g_saves);
    CHECK(preferences.b["ouispy/rbdef"], "first run: rbdef kept");
    CHECK(preferences.u["ouispy/rbrev"] == RB_PRESETS_REV, "first run: the tables' revision kept");
    CHECK(!has(FT_COMPANY_DATA, "004C:121910/FFFF30") && !has(FT_SERVICE_UUID_128, "6BA1B21815A8461F9FA85DCAE273EAFD"),
          "first run: no Find My or Meshtastic");
    CHECK(!rbTrackersOn() && presetState("trackers") == 0, "first run: trackers off");
    for (const auto &entry : RB_PRESET_TRACKERS)
        CHECK(!has(entry.type, entry.identifier), "first run: no tracker signature %s", entry.identifier);
    CHECK(has(FT_MAC_PREFIX, "00:25:df") && has(FT_MAC_PREFIX, "d4:2d:c5"), "OUIs stored with colons");
    CHECK(othersCount() == 0, "first run: no other filters");

    /* the next start changes nothing */
    size_t was = targetFilters.size();
    rbDetLoaded();
    CHECK(targetFilters.size() == was && g_saves == 1, "next start: no change");

    CHECK(!rbTrackersOn(), "restart: trackers stay off");
    CHECK(presetOn("trackers") > 0, "trackers can be selected");
    rbDetLoaded();
    CHECK(rbTrackersOn(), "restart: keep explicit tracker selection");
    CHECK(presetOff("trackers") > 0, "trackers can be cleared");

    /* AXON off: POLICE stays on and keeps the two TASER UUIDs */
    int r = presetOff("axon");
    CHECK(r == 3, "axon off: %d removed, want 3 (OUI, CID, FC81)", r);
    CHECK(presetState("axon") == 0 && presetState("police") == 1, "axon off, police on");
    CHECK(has(FT_SERVICE_UUID_16, "FE6B") && has(FT_SERVICE_UUID_16, "FE6C"), "police keeps FE6B and FE6C");
    CHECK(!g_scan.on && g_stops > 0, "the scan stopped while the list changed");

    /* POLICE off too: the shared two go */
    presetOff("police");
    CHECK(presetState("police") == 0 && !has(FT_SERVICE_UUID_16, "FE6B"), "police off, FE6B gone");

    /* AXON on: POLICE stays off though its two TASER UUIDs are back */
    r = presetOn("axon");
    CHECK(r == 5 && presetState("axon") == 1 && presetState("police") == 0, "axon on (%d): police still off", r);
    CHECK(presetOn("axon") == 0, "axon twice adds nothing");
    r = presetOff("axon");
    CHECK(r == 5 && !has(FT_SERVICE_UUID_16, "FE6C"), "axon off with police off: all 5 go (%d)", r);

    /* names */
    CHECK(presetOn("verkada") == -3, "verkada: nothing a BLE detector can match");
    CHECK(presetOn("nope") == -2 && presetState("nope") == -2 && presetOff("nope") == -2, "an unknown preset");
    CHECK(presetOn("AXON") == 5 && presetState("axon") == 1, "a preset by any case");

    /* other filters: counted, kept by ALL OFF, cleared on their own */
    add(FT_COMPANY_ID, "ABCD");
    add(FT_MAC_PREFIX, "11:22:33");
    CHECK(othersCount() == 2, "two other filters (%d)", othersCount());
    presetsAll(false);
    CHECK(targetFilters.size() == 2 && othersCount() == 2, "ALL OFF keeps the other two (%zu left)", targetFilters.size());
    for (const char *n : dflt) CHECK(presetState(n) == 0, "ALL OFF: %s off", n);
    int saves = g_saves;
    presetsAll(true);
    for (const char *n : dflt) CHECK(presetState(n) == 1, "ALL ON: %s on", n);
    CHECK(presetState("vehicles") == 1 && presetState("meshtastic") == 1, "ALL ON: vehicles and meshtastic on");
    CHECK(g_saves == saves + 1, "ALL ON saves once");
    r = othersClear();
    CHECK(r == 2 && othersCount() == 0 && presetState("trackers") == 1, "others cleared (%d), presets kept", r);

    /* an OUI and a MAC saved without colons (the old Axon table's) are fixed as they load */
    targetFilters.clear();
    add(FT_MAC_PREFIX, "0025DF");
    add(FT_FULL_MAC, "AABBCCDDEEFF");
    add(FT_NAME_SUBSTRING, "0025DF");              /* a name, not an address: left as it is */
    saves = g_saves;
    rbDetLoaded();                                 /* rbdef kept: only the fix */
    CHECK(has(FT_MAC_PREFIX, "00:25:df") && has(FT_FULL_MAC, "aa:bb:cc:dd:ee:ff"), "OUI and MAC fixed");
    CHECK(has(FT_NAME_SUBSTRING, "0025DF"), "a name is not an address");
    CHECK(g_saves == saves + 1, "the fix is saved");
    CHECK(presetState("axon") == 1 && othersCount() == 2, "the fixed OUI is Axon's");
    r = presetOff("axon");
    CHECK(r == 1 && !has(FT_MAC_PREFIX, "00:25:df"), "axon off takes the fixed OUI (%d)", r);

    /* a stop the scan refuses: nothing changes, nor for 3 s after (the scan reads as stopped
     * while the report that held it up may still be read) */
    targetFilters.clear();
    g_scan.on = false;
    presetOn("trackers");
    std::vector<TargetFilter> before = targetFilters;
    saves = g_saves;
    g_scan.on = true;
    g_scan.refuse = true;
    CHECK(presetOn("vehicles") == RB_BUSY, "refused stop: vehicles on is busy");
    CHECK(targetFilters.size() == before.size() && g_saves == saves, "refused stop: the list is as it was");
    g_scan.refuse = false;
    CHECK(presetOn("vehicles") == RB_BUSY, "the same millisecond: still busy");
    g_now += 1000;                                 /* the scan reads as stopped now */
    CHECK(presetOff("trackers") == RB_BUSY && presetsAll(true) == RB_BUSY && presetsAll(false) == RB_BUSY,
          "1 s after a refused stop: still busy");
    add(FT_COMPANY_ID, "ABCD");
    CHECK(othersClear() == RB_BUSY && othersCount() == 1, "1 s after: the other filter stays");
    g_now += 2500;
    CHECK(presetOff("trackers") > 0 && presetState("trackers") == 0, "3.5 s after: trackers off");
    CHECK(othersClear() == 1 && presetOn("vehicles") > 0 && g_saves > saves, "3.5 s after: the rest goes through");
    g_scan.on = true;
    int stops = g_stops;
    CHECK(presetOff("vehicles") > 0 && g_stops == stops + 1 && !g_scan.on, "a stop that goes through: changed at once");

    /* a list that was never empty (an older Recon's own filters): no defaults, rbdef kept */
    preferences.b.clear();
    targetFilters.clear();
    add(FT_COMPANY_ID, "ABCD");
    rbDetLoaded();
    CHECK(targetFilters.size() == 1 && preferences.b["ouispy/rbdef"], "an existing list: no defaults");

    /* an older Recon (the user's): the older trackers preset, axon, one filter of its own */
    olderRecon();
    oldTrackers();
    g_scan.on = false;
    presetOn("axon");
    add(FT_COMPANY_ID, "ABCD");
    saves = g_saves;
    rbDetLoaded();
    CHECK(!has(FT_SERVICE_UUID_16, "FD84") && !has(FT_SERVICE_UUID_16, "FE65") && !has(FT_COMPANY_ID, "067C") && !has(FT_COMPANY_ID, "08C3"),
          "upgrade: the signatures no source ties to a tracker go");
    CHECK(has(FT_COMPANY_DATA, "004C:121910/FFFF30") && has(FT_COMPANY_DATA, "004C:121920/FFFF30") && has(FT_COMPANY_DATA, "004C:121930/FFFF30"),
          "upgrade: Find My away from its owner comes");
    CHECK(has(FT_SERVICE_UUID_16, "FD59") && has(FT_SERVICE_UUID_16, "FCB2") && has(FT_SERVICE_UUID_16, "FEED"), "upgrade: FD59 and FCB2 come, FEED stays");
    CHECK(descOf(FT_SERVICE_UUID_16, "FEEC") == "Tracker: Tile, not activated" && descOf(FT_SERVICE_UUID_16, "FD5A") == "Tracker: Samsung SmartTag",
          "upgrade: the kept ones say what they are now (%s)", descOf(FT_SERVICE_UUID_16, "FEEC").c_str());
    CHECK(presetState("trackers") == 1 && presetState("axon") == 1 && presetState("meshtastic") == 0, "upgrade: trackers, axon on; meshtastic off");
    CHECK(presetState("police") == 0 && presetState("vehicles") == 0, "upgrade: nothing else switched on");
    CHECK(has(FT_COMPANY_ID, "ABCD") && othersCount() == 1, "upgrade: its own filter stays");
    CHECK(g_saves == saves + 1 && preferences.u["ouispy/rbrev"] == RB_PRESETS_REV, "upgrade: saved once, revision kept");
    size_t n = targetFilters.size();
    rbDetLoaded();
    CHECK(targetFilters.size() == n && g_saves == saves + 1, "upgrade: once only");
    /* switched on after it, it stays on */
    presetOn("meshtastic");
    rbDetLoaded();
    CHECK(presetState("meshtastic") == 1, "meshtastic on again stays on");
    presetOff("trackers");
    CHECK(!rbTrackersOn(), "trackers off: no Find Hub check");

    /* an older Recon whose trackers were off: they stay off, and meshtastic does not come */
    olderRecon();
    presetOn("axon");
    rbDetLoaded();
    CHECK(presetState("trackers") == 0 && presetState("meshtastic") == 0, "trackers off stays off; no meshtastic");

    /* an older Recon with filters of its own only: left as it is */
    olderRecon();
    add(FT_COMPANY_ID, "ABCD");
    add(FT_SERVICE_UUID_16, "FD84");               /* a filter of its own that the old table also had */
    rbDetLoaded();
    CHECK(targetFilters.size() == 2 && presetState("meshtastic") == 0 && preferences.u["ouispy/rbrev"] == RB_PRESETS_REV,
          "own filters only: nothing added (%zu)", targetFilters.size());
    CHECK(has(FT_SERVICE_UUID_16, "FD84") && has(FT_COMPANY_ID, "ABCD"), "own filters only: kept");

    /* the older trackers preset beside someone's own FE65: the preset's FE65 would have gone, theirs stays */
    olderRecon();
    oldTrackers();
    for (TargetFilter &f : targetFilters) if (f.identifier == "FE65") f.description = "my Chipolo";
    rbDetLoaded();
    CHECK(has(FT_SERVICE_UUID_16, "FE65") && !has(FT_SERVICE_UUID_16, "FD84") && presetState("trackers") == 1,
          "someone's own FE65 stays, the preset's FD84 goes");

    /* a list older than the first-run mark (no rbdef): brought up all the same */
    unmarkedRecon();
    g_scan.on = false;
    oldTrackers();
    presetOn("axon");
    add(FT_COMPANY_ID, "ABCD");
    saves = g_saves;
    rbDetLoaded();
    CHECK(!has(FT_SERVICE_UUID_16, "FD84") && !has(FT_COMPANY_ID, "08C3") && has(FT_COMPANY_DATA, "004C:121910/FFFF30") &&
          has(FT_SERVICE_UUID_16, "FCB2"), "unmarked: trackers renewed");
    CHECK(presetState("meshtastic") == 0 && presetState("axon") == 1 && presetState("police") == 0 && presetState("vehicles") == 0,
          "unmarked: nothing switched on, meshtastic neither");
    CHECK(has(FT_COMPANY_ID, "ABCD") && othersCount() == 1, "unmarked: its own filter stays");
    CHECK(g_saves == saves + 1 && preferences.b["ouispy/rbdef"] && preferences.u["ouispy/rbrev"] == RB_PRESETS_REV,
          "unmarked: saved once, marked, revision kept");
    n = targetFilters.size();
    rbDetLoaded();
    CHECK(targetFilters.size() == n && g_saves == saves + 1, "unmarked: once only");

    /* one revision 2 marked as it was (the user's Recon after f623a39): brought up */
    unmarkedRecon();
    preferences.b["ouispy/rbdef"] = true;
    preferences.u["ouispy/rbrev"] = 2;
    oldTrackers();
    presetOn("axon");
    rbDetLoaded();
    CHECK(!has(FT_SERVICE_UUID_16, "FD84") && has(FT_COMPANY_DATA, "004C:121920/FFFF30") && presetState("meshtastic") == 0 &&
          preferences.u["ouispy/rbrev"] == RB_PRESETS_REV, "marked 2 as it was: brought up");

    /* an unmarked list of its own filters only: left as it is, marked */
    unmarkedRecon();
    add(FT_SERVICE_UUID_16, "FD84");
    rbDetLoaded();
    CHECK(targetFilters.size() == 1 && presetState("meshtastic") == 0 && preferences.b["ouispy/rbdef"] &&
          preferences.u["ouispy/rbrev"] == RB_PRESETS_REV, "unmarked, own filters only: nothing added (%zu)", targetFilters.size());

    /* revision 3 with MESHTASTIC on, as it came by default: its own filter goes, once; the rest stays */
    olderRecon();
    preferences.u["ouispy/rbrev"] = 3;
    g_scan.on = false;
    presetOn("axon");
    presetOn("trackers");
    presetOn("meshtastic");
    add(FT_COMPANY_ID, "ABCD");
    size_t had = targetFilters.size();
    saves = g_saves;
    rbDetLoaded();
    CHECK(presetState("meshtastic") == 0 && !has(FT_SERVICE_UUID_128, "6BA1B21815A8461F9FA85DCAE273EAFD"), "revision 3: meshtastic off");
    CHECK(presetState("axon") == 1 && presetState("trackers") == 1 && has(FT_COMPANY_ID, "ABCD") && targetFilters.size() == had - 1,
          "revision 3: only meshtastic's filter went (%zu of %zu left)", targetFilters.size(), had);
    CHECK(g_saves == saves + 1 && preferences.u["ouispy/rbrev"] == RB_PRESETS_REV, "revision 3: saved once, revision kept");
    rbDetLoaded();
    CHECK(g_saves == saves + 1, "revision 3: once only");
    presetOn("meshtastic");
    saves = g_saves;
    rbDetLoaded();
    CHECK(presetState("meshtastic") == 1 && g_saves == saves, "revision 3: on again by its button, it stays");

    /* revision 3 with someone's own Meshtastic filter (not the preset's): it stays */
    olderRecon();
    preferences.u["ouispy/rbrev"] = 3;
    presetOn("axon");
    addD(FT_SERVICE_UUID_128, "6BA1B21815A8461F9FA85DCAE273EAFD", "my base station");
    rbDetLoaded();
    CHECK(has(FT_SERVICE_UUID_128, "6BA1B21815A8461F9FA85DCAE273EAFD") && preferences.u["ouispy/rbrev"] == RB_PRESETS_REV,
          "revision 3: someone's own Meshtastic filter stays");

    /* revision 3 without MESHTASTIC: nothing to change, nothing saved, the revision kept */
    olderRecon();
    preferences.u["ouispy/rbrev"] = 3;
    presetOn("axon");
    had = targetFilters.size();
    saves = g_saves;
    rbDetLoaded();
    CHECK(targetFilters.size() == had && g_saves == saves && preferences.u["ouispy/rbrev"] == RB_PRESETS_REV,
          "revision 3 without meshtastic: left as it is");

    /* revision 4 with POLICE and DRONES as they were: the Wi-Fi makers come in, once, and nothing else
     * changes: MESHTASTIC switched on since stays on, a filter taken out by hand stays out */
    static const char *const wifi5[] = { "00:1d:96", "00:23:bd", "00:09:bc", "00:16:ed", "00:bf:15", "0c:bf:15", "d4:11:d6", "b0:30:c8" };
    olderRecon();
    preferences.u["ouispy/rbrev"] = 4;
    for (const char *n : { "trackers", "police", "drones", "meshtastic" }) presetOn(n);
    for (size_t j = 0; j < targetFilters.size();) {
        bool out = targetFilters[j].identifier == "00:04:7d" || targetFilters[j].identifier == "FEED";
        for (const char *w : wifi5) out = out || targetFilters[j].identifier == w;
        if (out) targetFilters.erase(targetFilters.begin() + j);
        else j++;
    }
    had = targetFilters.size();
    saves = g_saves;
    rbDetLoaded();
    for (const char *w : wifi5) CHECK(has(FT_MAC_PREFIX, w), "revision 4: %s added", w);
    CHECK(targetFilters.size() == had + 8 && g_saves == saves + 1 && preferences.u["ouispy/rbrev"] == RB_PRESETS_REV,
          "revision 4: eight more, saved once (%zu from %zu)", targetFilters.size(), had);
    CHECK(descOf(FT_MAC_PREFIX, "00:1d:96") == "Police gear: WatchGuard Video cam", "revision 4: described as the preset's");
    CHECK(presetState("meshtastic") == 1 && !has(FT_MAC_PREFIX, "00:04:7d") && !has(FT_SERVICE_UUID_16, "FEED"),
          "revision 4: meshtastic still on, what was taken out still out");
    rbDetLoaded();
    CHECK(targetFilters.size() == had + 8 && g_saves == saves + 1, "revision 4: once only");

    /* revision 4 with neither on, someone's own Motorola prefix in the list: nothing added */
    olderRecon();
    preferences.u["ouispy/rbrev"] = 4;
    presetOn("axon");
    addD(FT_MAC_PREFIX, "00:04:7d", "MOTOROLA SOLUTIONS");
    had = targetFilters.size();
    saves = g_saves;
    rbDetLoaded();
    CHECK(targetFilters.size() == had && g_saves == saves, "revision 4, police and drones off: left as it is");

    /* every preset on fits what the display hands the C5 (c5_coscan.cpp: 4096 bytes of records, 96 of
     * them prefixes, addresses and names), and the new descriptions fit the mesh's 39 characters */
    targetFilters.clear();
    presetsAll(true);
    size_t bytes = 0, c5 = 0;
    for (const TargetFilter &f : targetFilters) {
        bytes += 4 + f.identifier.length() + std::min<size_t>(f.description.length(), 48);
        if (f.type == FT_MAC_PREFIX || f.type == FT_FULL_MAC || f.type == FT_NAME_SUBSTRING) c5++;
    }
    CHECK(bytes < 4096 && c5 <= 96, "every preset on: %zu bytes, %zu for the C5", bytes, c5);
    for (const char *w : wifi5) CHECK(descOf(FT_MAC_PREFIX, w).length() <= 39, "%s: description too long for the mesh", w);

    /* a 128-bit UUID with its dashes is the one without */
    targetFilters.clear();
    add(FT_SERVICE_UUID_128, "6ba1b218-15a8-461f-9fa8-5dcae273eafd");
    CHECK(presetState("meshtastic") == 1 && presetOn("meshtastic") == 0, "Meshtastic's UUID with dashes counts as the preset's");

    printf("det_preset_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
