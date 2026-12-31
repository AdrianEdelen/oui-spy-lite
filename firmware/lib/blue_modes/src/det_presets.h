/*
 * det_presets.h - the Detector's presets on the Recon and the bookkeeping of its filter list:
 * the preset tables, which presets are on, turning them on and off, ALL ON / ALL OFF, the
 * filters that are no preset's, old OUIs saved without colons, and a first run's defaults.
 *
 * Not a header to include anywhere: mode_detector.cpp includes it once, inside its anonymous
 * namespace after the raw detector, whose names it uses (FilterType, PresetEntry, TargetFilter,
 * targetFilters, PRESET_AXON / PRESET_META, saveConfiguration, preferences, pBLEScan) and
 * whose filter matcher it feeds; test/host/det_preset_test.cpp includes it the same way
 * against stand-ins for those. Nothing here touches a radio, but pauseScan() stops the
 * Detector's scan while the list changes, and a change it cannot stop the scan for is not
 * made (RB_BUSY: try again).
 *
 * A preset is on while one of its own signatures is in the list: Axon's two TASER service
 * UUIDs are POLICE's too, and say nothing of which of the two is on. Turning one off keeps a
 * signature another preset that stays on still has.
 */

// Signatures from ouispy-detector's presets that a BLE detector can match;
// axon and meta use the raw detector's own tables (PRESET_AXON, PRESET_META).
// A description stays within 39 characters with its preset's label ("Tracker: "): the mesh
// carries no more of it.
const PresetEntry RB_PRESET_IPRO[] = {
    { FT_MAC_PREFIX, "D42DC5", "I-PRO body cam" },
};
// Item trackers, each by a signature a primary source ties to that tracker's advert (the
// sources, line by line: side-session notes tracker-identifiers.md, 2026-11-17):
//  - Apple Find My away from its owner: company 004C, Find My type 12, its full length 19, then
//    the status byte (Heinrich et al., "Who Can Find My Devices?", PoPETs 2021, Table 2;
//    OpenHaystack's template). Its device type is status & 0x30 (AirGuard DeviceManager.kt):
//    1 AirTag, 2 another maker's Find My accessory (Chipolo ONE Spot, eufy...), 3 AirPods,
//    0 an iPhone, iPad or Mac (left out: not an item tracker). The 0x18 mask the fleet's older
//    rules use took AirPods for AirTags. Near its owner an accessory sends a short advert
//    (12 02) that no one can follow it by: not caught.
//  - Samsung: FD5A a SmartTag that is set up, FD59 one not yet (Yu et al., arXiv 2210.14702,
//    Sec. 3.1), both often in Service Data alone; a Galaxy phone in lost mode sends FD69 (left
//    out).
//  - Tile: FEED once activated, FEEC before (Kumar et al., arXiv 2510.00350, Secs. 5.2, 5.4).
//  - Chipolo on its own network: FE33, only while away from its owner (Heinrich et al., "Please
//    Unstalk Me", PoPETs 2024, Sec. 2.1.5; AirGuard Chipolo.kt). On Apple's or Google's network
//    a Chipolo is a Find My accessory or a Find Hub tag.
//  - Pebblebee on its own network: FA25 (AirGuard PebbleBee.kt, both apps; not a SIG-registered
//    UUID).
//  - The cross-maker standard (IETF DULT, draft-ietf-dult-accessory-protocol, Table 1): Service
//    Data FCB2, registered to Apple for it.
//  - Google's Find Hub network (formerly Find My Device network): no filter type says "Service
//    Data FEAA, frame 0x40 or 0x41", so the Detector looks for the frame itself while this
//    preset is on (det_sig.h ds_fmdn, rbTrackersOn).
// Left out: Tile's FD84 and company ID 067C, Chipolo's FE65 and company ID 08C3 (registered to
// them, but no source shows any in a tracker's advert: an older table had them).
const PresetEntry RB_PRESET_TRACKERS[] = {
    { FT_COMPANY_DATA,    "004C:121910/FFFF30", "AirTag, separated" },
    { FT_COMPANY_DATA,    "004C:121920/FFFF30", "Find My accessory, separated" },
    { FT_COMPANY_DATA,    "004C:121930/FFFF30", "AirPods, separated" },
    { FT_SERVICE_UUID_16, "FD5A", "Samsung SmartTag" },
    { FT_SERVICE_UUID_16, "FD59", "Samsung SmartTag, not set up" },
    { FT_SERVICE_UUID_16, "FEED", "Tile" },
    { FT_SERVICE_UUID_16, "FEEC", "Tile, not activated" },
    { FT_SERVICE_UUID_16, "FE33", "Chipolo" },
    { FT_SERVICE_UUID_16, "FA25", "Pebblebee" },
    { FT_SERVICE_UUID_16, "FCB2", "DULT standard, any make" },
};
// Meshtastic nodes: the service UUID of Meshtastic's phone API (firmware src/BluetoothCommon.h
// MESH_SERVICE_UUID), in the advert itself on nRF52 and on ESP32 since 2.0 (in the scan
// response on 1.x: the scan is active). Nothing else in the advert is Meshtastic's own: no
// company data, and the name (Meshtastic_xxxx, or the owner's short name) is user-set and in the
// scan response. No Wi-Fi signature exists: the firmware has been Wi-Fi client-only since 2.0
// (its soft AP went 2022-10-25, PR #1855), and an ESP32 node with Wi-Fi on has no BLE at all.
// (Sources: side-session notes meshtastic-identifiers.md, 2026-11-17.)
const PresetEntry RB_PRESET_MESHTASTIC[] = {
    { FT_SERVICE_UUID_128, "6BA1B21815A8461F9FA85DCAE273EAFD", "node" },
};
const PresetEntry RB_PRESET_FLIPPER[] = {
    { FT_SERVICE_UUID_16, "3081", "Flipper Zero (black)" },
    { FT_SERVICE_UUID_16, "3082", "Flipper Zero (white)" },
    { FT_SERVICE_UUID_16, "3083", "Flipper Zero (clear)" },
    { FT_SERVICE_UUID_16, "3080", "Flipper Zero" },
    { FT_COMPANY_ID,      "0E29", "Flipper Devices CID" },
    { FT_MAC_PREFIX,      "80E126", "Flipper Zero address" },
    { FT_MAC_PREFIX,      "80E127", "Flipper Zero address" },
    { FT_MAC_PREFIX,      "0CFA22", "Flipper Devices OUI (IEEE)" },
};
// Gear that is on Wi-Fi goes in by its maker's prefix too (WatchGuard Video to ShotSpotter, Teal
// Drones): the C5 matches a prefix on Wi-Fi (c5_coscan.cpp build_list), the Detector on Bluetooth.
// Each is registered to that maker (IEEE, checked 2026-12-12).
const PresetEntry RB_PRESET_POLICE[] = {
    { FT_SERVICE_UUID_16, "FE6B", "Axon / TASER svc UUID" },
    { FT_SERVICE_UUID_16, "FE6C", "Axon / TASER svc UUID" },
    { FT_COMPANY_ID,      "04EC", "Motorola Solutions CID (radios, body cams)" },
    { FT_SERVICE_UUID_16, "FD8E", "Motorola Solutions svc UUID" },
    { FT_SERVICE_UUID_16, "FE04", "Motorola Solutions svc UUID" },
    { FT_COMPANY_ID,      "060C", "Vuzix CID (smart glasses, HUDs)" },
    { FT_MAC_PREFIX,      "00047D", "Motorola Solutions OUI" },
    { FT_MAC_PREFIX,      "001885", "Motorola Solutions OUI" },
    { FT_MAC_PREFIX,      "001F92", "Motorola Solutions OUI" },
    { FT_MAC_PREFIX,      "4CCC34", "Motorola Solutions OUI" },
    { FT_MAC_PREFIX,      "10746F", "Motorola Solutions (radio plant) OUI" },
    { FT_MAC_PREFIX,      "9C862B", "Motorola Solutions (radio plant) OUI" },
    { FT_MAC_PREFIX,      "B8E28C", "Motorola Solutions (radio plant) OUI" },
    { FT_MAC_PREFIX,      "001D96", "WatchGuard Video cam" },
    { FT_MAC_PREFIX,      "0023BD", "Digital Ally cam" },
    { FT_MAC_PREFIX,      "0009BC", "Utility / BodyWorn" },
    { FT_MAC_PREFIX,      "0016ED", "Utility / BodyWorn" },
    { FT_MAC_PREFIX,      "00BF15", "Genetec plate reader" },
    { FT_MAC_PREFIX,      "0CBF15", "Genetec plate reader" },
    { FT_MAC_PREFIX,      "D411D6", "ShotSpotter sensor" },
};
const PresetEntry RB_PRESET_DRONES[] = {
    { FT_SERVICE_UUID_16, "FFFA", "Remote ID broadcast (Bluetooth)" },
    { FT_COMPANY_ID,      "08AA", "DJI CID (drones, RCs, Osmo)" },
    { FT_MAC_PREFIX,      "4C43F6", "DJI OUI" },
    { FT_MAC_PREFIX,      "882985", "DJI OUI" },
    { FT_MAC_PREFIX,      "B030C8", "Teal Drones" },
};
const PresetEntry RB_PRESET_WEARABLES[] = {
    { FT_COMPANY_ID,      "03C2", "Snap Spectacles CID" },
    { FT_SERVICE_UUID_16, "FE45", "Snap Spectacles svc UUID" },
    { FT_MAC_PREFIX,      "98A40E", "Snap Inc OUI" },
    { FT_COMPANY_ID,      "10F9", "Even Realities glasses CID" },
    { FT_SERVICE_UUID_16, "FEA6", "GoPro camera" },
    { FT_SERVICE_UUID_16, "FEA5", "GoPro camera" },
    { FT_COMPANY_ID,      "02F2", "GoPro CID" },
    { FT_COMPANY_ID,      "10D7", "Insta360 camera CID" },
    { FT_SERVICE_UUID_16, "FC2D", "Insta360 camera" },
    { FT_SERVICE_UUID_16, "FC2E", "Insta360 camera" },
    { FT_SERVICE_UUID_16, "FC2F", "Insta360 camera" },
    { FT_SERVICE_UUID_16, "FC30", "Insta360 camera" },
    { FT_COMPANY_ID,      "0FB2", "PLAUD voice recorder CID" },
};
const PresetEntry RB_PRESET_VEHICLES[] = {
    { FT_SERVICE_UUID_16, "FE96", "Tesla svc UUID" },
    { FT_SERVICE_UUID_16, "FE97", "Tesla svc UUID" },
    { FT_COMPANY_ID,      "022B", "Tesla CID" },
    { FT_NAME_SUBSTRING,  "OBDII", "OBD-II dongle" },
    { FT_NAME_SUBSTRING,  "OBDBLE", "OBD-II dongle" },
    { FT_NAME_SUBSTRING,  "OBDLink", "OBDLink dongle" },
    { FT_NAME_SUBSTRING,  "Vgate", "Vgate OBD dongle" },
    { FT_NAME_SUBSTRING,  "vLinker", "vLinker OBD dongle" },
    { FT_NAME_SUBSTRING,  "VEEPEAK", "Veepeak OBD dongle" },
};

const PresetEntry RB_PRESET_FLOCK[] = {
    { FT_NAME_SUBSTRING,   "Penguin-", "Flock Penguin battery" },
    { FT_NAME_SUBSTRING,   "FS Ext Battery", "Flock ext battery" },
    { FT_NAME_SUBSTRING,   "Flock", "Flock device" },
    { FT_COMPANY_ID,       "09C8", "Flock battery CID (XUNTONG)" },
    { FT_SERVICE_UUID_128, "E8CCBB38953246A89FE51814DF172E6F", "Flock accessory GATT" },
    { FT_SERVICE_UUID_16,  "3100", "Raven / Flock sensor" },
    { FT_SERVICE_UUID_16,  "3200", "Raven / Flock sensor" },
    { FT_SERVICE_UUID_16,  "3300", "Raven / Flock sensor" },
    { FT_SERVICE_UUID_16,  "3400", "Raven / Flock sensor" },
    { FT_SERVICE_UUID_16,  "3500", "Raven / Flock sensor" },
    { FT_MAC_PREFIX,       "B41E52", "Flock Safety OUI" },
    { FT_MAC_PREFIX,       "588E81", "Flock ALPR OUI" },
    { FT_MAC_PREFIX,       "826BF2", "Flock ALPR OUI" },
};

#define RB_N(a) (sizeof(a) / sizeof(a[0]))

// dflt applies only on the first empty setup. Vehicles and Meshtastic require
// an explicit choice. Flock and Trackers are enabled by default in OUI-SPY Lite.
struct RbPreset { const char *name, *label; const PresetEntry *t; size_t n; bool dflt; };
const RbPreset k_rbPresets[] = {
    { "flock", "Flock / ALPR", RB_PRESET_FLOCK, RB_N(RB_PRESET_FLOCK), true },
    { "axon", "Axon body cam", PRESET_AXON, PRESET_AXON_COUNT, true },
    { "meta", "Meta glasses", PRESET_META, PRESET_META_COUNT, true },
    { "ipro", "I-PRO body cam", RB_PRESET_IPRO, RB_N(RB_PRESET_IPRO), true },
    { "trackers", "Tracker", RB_PRESET_TRACKERS, RB_N(RB_PRESET_TRACKERS), true },
    { "flipper", "Flipper", RB_PRESET_FLIPPER, RB_N(RB_PRESET_FLIPPER), true },
    { "police", "Police gear", RB_PRESET_POLICE, RB_N(RB_PRESET_POLICE), true },
    { "drones", "Drone", RB_PRESET_DRONES, RB_N(RB_PRESET_DRONES), true },
    { "wearables", "Wearable cam", RB_PRESET_WEARABLES, RB_N(RB_PRESET_WEARABLES), true },
    { "vehicles", "Vehicle", RB_PRESET_VEHICLES, RB_N(RB_PRESET_VEHICLES), false },
    { "meshtastic", "Meshtastic", RB_PRESET_MESHTASTIC, RB_N(RB_PRESET_MESHTASTIC), false },
};
constexpr int RB_NPRESETS = (int)RB_N(k_rbPresets);

const RbPreset *findPreset(const char *name)
{
    for (const RbPreset &p : k_rbPresets) if (!strcasecmp(p.name, name)) return &p;
    return nullptr;
}

// "985949" -> "98:59:49": the matcher compares against "aa:bb:cc:..".
String colonHex(const char *hex, size_t n)
{
    String s;
    for (size_t i = 0; i < n; i++) {
        if (i && i % 2 == 0) s += ':';
        s += (char)tolower((unsigned char)hex[i]);
    }
    return s;
}

// The identifier as the list stores it (OUI and MAC with colons).
String storedId(uint8_t type, const char *id, size_t n)
{
    if (type == FT_MAC_PREFIX || type == FT_FULL_MAC) return colonHex(id, n);
    String s;
    for (size_t i = 0; i < n; i++) s += id[i];
    return s;
}

// An identifier to compare, in out (no heap): an OUI or a MAC as its hex digits alone
// ("00:25:DF", "0025df" and "00-25-df" are one), anything else in lower case.
void idKey(uint8_t type, const char *id, char *out, size_t n)
{
    bool mac = type == FT_MAC_PREFIX || type == FT_FULL_MAC;
    bool uuid = type == FT_SERVICE_UUID_128;       /* with its dashes or without: one UUID */
    size_t k = 0;
    for (const char *p = id; *p && k + 1 < n; ++p) {
        char c = (char)tolower((unsigned char)*p);
        if ((mac || uuid) && !isxdigit((unsigned char)c)) continue;
        out[k++] = c;
    }
    out[k] = 0;
}

bool sameFilter(const TargetFilter &f, uint8_t type, const char *id)
{
    if (f.type != type) return false;
    char a[48], b[48];
    idKey(type, f.identifier.c_str(), a, sizeof(a));
    idKey(type, id, b, sizeof(b));
    return !strcmp(a, b);
}
bool sameFilter(const TargetFilter &f, uint8_t type, const String &id) { return sameFilter(f, type, id.c_str()); }

bool hasFilter(uint8_t type, const char *id)
{
    for (const TargetFilter &f : targetFilters) if (sameFilter(f, type, id)) return true;
    return false;
}

// The BLE scan's callback reads targetFilters (and the devices) from the NimBLE task: stop it
// while they change (the loop restarts it within 3 s). False: the stop was refused (rb_scan.cpp:
// a report still being handed to the callback after 1.5 s), and nothing may change; nor for 3 s
// after, while the scan reads as stopped and that report may still be at work. RB_BUSY then.
constexpr int RB_BUSY = -4;
bool s_refused;
uint32_t s_refusedMs;
bool pauseScan()
{
    if (s_refused && millis() - s_refusedMs < 500) return false;
    s_refused = false;
    if (!pBLEScan || !pBLEScan->isScanning()) return true;
    for (int i = 0; i < 4; ++i) {
        if (!pBLEScan->isScanning() || pBLEScan->stop()) return true;
        delay(120);
    }
    s_refused = true;
    s_refusedMs = millis();
    return false;
}

// OUIs go in with colons like the web form's, or they never match. save: false to save
// once after several (ALL ON).
int presetByTable(const PresetEntry *t, size_t n, const char *label, bool save = true)
{
    int added = 0;
    for (size_t i = 0; i < n; i++) {
        const PresetEntry &e = t[i];
        if (hasFilter(e.type, e.identifier)) continue;
        TargetFilter f;
        f.type = e.type;
        f.identifier = storedId(e.type, e.identifier, strlen(e.identifier));
        f.isFullMAC = e.type == FT_FULL_MAC;
        f.description = String(label) + ": " + e.description;
        targetFilters.push_back(f);
        added++;
    }
    if (added && save) saveConfiguration();
    return added;
}

bool sameEntry(const PresetEntry &a, const PresetEntry &b)
{
    if (a.type != b.type) return false;
    char x[48], y[48];
    idKey(a.type, a.identifier, x, sizeof(x));
    idKey(b.type, b.identifier, y, sizeof(y));
    return !strcmp(x, y);
}

// A preset in mask (bit i = k_rbPresets[i]) other than `but` that has signature e too: Axon's
// two TASER service UUIDs are POLICE's as well.
bool presetsHave(uint16_t mask, int but, const PresetEntry &e)
{
    for (int j = 0; j < RB_NPRESETS; ++j) {
        if (j == but || !(mask & (1u << j))) continue;
        for (size_t m = 0; m < k_rbPresets[j].n; ++m)
            if (sameEntry(k_rbPresets[j].t[m], e)) return true;
    }
    return false;
}

bool isPresetFilter(const TargetFilter &f)
{
    for (const RbPreset &p : k_rbPresets)
        for (size_t k = 0; k < p.n; ++k)
            if (sameFilter(f, p.t[k].type, p.t[k].identifier)) return true;
    return false;
}

// Which presets are on and how many filters are no preset's (the app's, the mesh's, the
// console's). A preset is on while one of its own signatures is in the list; one it shares
// with another preset says nothing of which of them is on. Worked out again only when the
// list changed (its signature), so the screen can ask twice a second.
uint16_t s_onMask;
int s_others;
uint32_t s_listSig;

uint32_t listSig()
{
    uint32_t h = 2166136261u ^ (uint32_t)targetFilters.size();
    for (const TargetFilter &f : targetFilters) {
        h = (h ^ (uint8_t)f.type) * 16777619u;
        for (const char *p = f.identifier.c_str(); *p; ++p) h = (h ^ (uint8_t)*p) * 16777619u;
    }
    return h | 1;
}

void presetsRead()
{
    uint32_t sig = listSig();
    if (sig == s_listSig) return;
    s_listSig = sig;
    s_onMask = 0;
    s_others = 0;
    const uint16_t all = (uint16_t)((1u << RB_NPRESETS) - 1);
    for (const TargetFilter &f : targetFilters) {
        bool mine = false;
        for (int i = 0; i < RB_NPRESETS; ++i) {
            const RbPreset &p = k_rbPresets[i];
            for (size_t k = 0; k < p.n; ++k) {
                if (!sameFilter(f, p.t[k].type, p.t[k].identifier)) continue;
                mine = true;
                if (!presetsHave(all, i, p.t[k])) s_onMask |= 1u << i;
                break;
            }
        }
        if (!mine) s_others++;
    }
}

// Preset p's filters out of the list (its OUIs too, unlike the web page's remove), but for a
// signature another preset that stays on has too.
int presetRemove(const RbPreset &p)
{
    presetsRead();
    const int me = (int)(&p - k_rbPresets);
    const uint16_t stays = s_onMask & ~(1u << me);
    int removed = 0;
    for (size_t i = 0; i < p.n; i++) {
        const PresetEntry &e = p.t[i];
        if (presetsHave(stays, me, e)) continue;
        for (size_t j = 0; j < targetFilters.size();) {
            if (sameFilter(targetFilters[j], e.type, e.identifier)) { targetFilters.erase(targetFilters.begin() + j); removed++; }
            else j++;
        }
    }
    return removed;
}

// A filter saved before OUIs had their colons ("0025DF", the Axon preset's own table did
// that) never matched an address: it gets them, as the web form writes them.
bool fixMacIds()
{
    bool changed = false;
    for (TargetFilter &f : targetFilters) {
        if (f.type != FT_MAC_PREFIX && f.type != FT_FULL_MAC) continue;
        if (f.identifier.indexOf(':') >= 0 || f.identifier.indexOf('-') >= 0) continue;
        char k[40];
        idKey(f.type, f.identifier.c_str(), k, sizeof(k));
        size_t n = strlen(k);
        if (n != f.identifier.length() || (n != 6 && n != 12)) continue;   /* not plain hex: leave it */
        f.identifier = colonHex(k, n);
        changed = true;
    }
    return changed;
}

// Keep the filters that are (keepPresets) or are not a preset's; how many went, RB_BUSY.
int keepOnly(bool keepPresets)
{
    std::vector<TargetFilter> keep;
    for (const TargetFilter &f : targetFilters)
        if (isPresetFilter(f) == keepPresets) keep.push_back(f);
    int n = (int)(targetFilters.size() - keep.size());
    if (!n) return 0;
    if (!pauseScan()) return RB_BUSY;
    targetFilters = keep;
    saveConfiguration();
    return n;
}

// rb_det_preset: filters added, -2 unknown, -3 nothing a BLE detector can match, RB_BUSY.
// Every table goes through presetByTable: the firmware's own applyPreset stored Axon's OUI as
// "0025DF", which no address matched (the web page reads its presets by their CIDs and UUIDs,
// stored the same either way).
int presetOn(const char *name)
{
    if (!strcasecmp(name, "verkada")) return -3;   // WiFi-only cameras: nothing over BLE
    const RbPreset *p = findPreset(name);
    if (!p) return -2;
    if (!pauseScan()) return RB_BUSY;
    return presetByTable(p->t, p->n, p->label);
}

int presetState(const char *name)                  // 1 on, 0 off, -2 unknown
{
    const RbPreset *p = findPreset(name);
    if (!p) return -2;
    presetsRead();
    return s_onMask & (1u << (p - k_rbPresets)) ? 1 : 0;
}

int presetOff(const char *name)                    // filters removed, -2 unknown, RB_BUSY
{
    const RbPreset *p = findPreset(name);
    if (!p) return -2;
    if (!pauseScan()) return RB_BUSY;
    int removed = presetRemove(*p);
    if (removed) saveConfiguration();
    return removed;
}

int presetsAll(bool on)                            // filters added / removed, RB_BUSY
{
    if (!on) return keepOnly(false);               // every preset's filters out, the others stay
    if (!pauseScan()) return RB_BUSY;
    int n = 0;
    for (const RbPreset &p : k_rbPresets) n += presetByTable(p.t, p.n, p.label, false);
    if (n) saveConfiguration();                    // once for the lot
    return n;
}

int othersCount()
{
    presetsRead();
    return s_others;
}

int othersClear() { return keepOnly(true); }

// The trackers preset is on (any of its signatures in the list): the Detector's own Find Hub
// check runs only then (raw detector findHubHit). Read in the loop, before a scan starts.
bool rbTrackersOn() { return presetState("trackers") == 1; }

#ifdef BOARD_OUISPY_RECON
// The preset tables' revision a Recon's list was last brought up to (NVS ouispy/rbrev):
//   2  trackers by the signatures sources tie to them (Find My away from its owner, FD59,
//      FCB2; FD84, FE65 and the Tile and Chipolo company IDs gone), and MESHTASTIC.
//   3  the same tables. 2 came only to a list whose first run was marked (rbdef), so a list
//      older than that mark was marked 2 as it was (f623a39, the user's own Recon).
//   4  MESHTASTIC off: it came on by default (2), and one's own nodes set the Detector off all
//      day. Its own filter goes once, wherever it is; its button puts it back (the Recon's
//      Detector menu, the app's Detector chips), and then it stays.
//   5  POLICE and DRONES with the makers that are on Wi-Fi: a list either was on in gets those.
constexpr uint8_t RB_PRESETS_REV = 5;

// The trackers preset as revision 1 had it: what a Recon that ran it has in its list.
const PresetEntry k_trackersRev1[] = {
    { FT_SERVICE_UUID_16, "FD5A", "" }, { FT_SERVICE_UUID_16, "FEED", "" }, { FT_SERVICE_UUID_16, "FEEC", "" },
    { FT_SERVICE_UUID_16, "FD84", "" }, { FT_COMPANY_ID, "067C", "" },      { FT_SERVICE_UUID_16, "FE33", "" },
    { FT_SERVICE_UUID_16, "FE65", "" }, { FT_COMPANY_ID, "08C3", "" },      { FT_SERVICE_UUID_16, "FA25", "" },
};

// A filter the trackers preset put in (presetByTable: its description starts "Tracker: "), not
// one someone added with the same signature.
bool trackersPut(const TargetFilter &f, const PresetEntry &e)
{
    return sameFilter(f, e.type, e.identifier) && f.description.startsWith("Tracker: ");
}

// What revision 5 added to preset `name`, into a list that preset had put filters in (their
// descriptions start with its label): only those, so one taken out by hand stays out.
bool presetsAdd5(const char *name, const char *const *ids, size_t n)
{
    const RbPreset *p = findPreset(name);
    const String mine = String(p->label) + ": ";
    bool on = false;
    for (const TargetFilter &f : targetFilters) on = on || f.description.startsWith(mine.c_str());
    if (!on) return false;
    bool changed = false;
    for (size_t k = 0; k < n; ++k)
        for (size_t i = 0; i < p->n; ++i)
            if (p->t[i].type == FT_MAC_PREFIX && !strcmp(p->t[i].identifier, ids[k]))
                changed = presetByTable(&p->t[i], 1, p->label, false) > 0 || changed;
    return changed;
}

// A Recon whose list came from older presets (revision `from`), brought up to this revision once: a
// trackers preset that was on gets the new table (the signatures it no longer has out, the new ones
// in, each with its new description), MESHTASTIC's own filter goes (revision 4; one switched on
// since stays), and POLICE and DRONES get revision 5's. Filters someone added are left as they are,
// whatever they match, and a list of such filters only is left alone. True when the list changed.
bool presetsUpgrade(uint8_t from)
{
    static const char *const police5[] = { "001D96", "0023BD", "0009BC", "0016ED", "00BF15", "0CBF15", "D411D6" };
    static const char *const drones5[] = { "B030C8" };
    const bool police = presetsAdd5("police", police5, RB_N(police5));
    const bool drones = presetsAdd5("drones", drones5, RB_N(drones5));
    if (police || drones) rb_serial.printf("DETECTOR: presets brought up to revision %u (Wi-Fi makers:%s%s)\n", RB_PRESETS_REV,
                                           police ? " police" : "", drones ? " drones" : "");
    if (from >= 4) return police || drones;
    bool changed = false;
    bool trackers = false;
    for (const PresetEntry &e : k_trackersRev1)
        for (const TargetFilter &f : targetFilters) trackers = trackers || trackersPut(f, e);
    if (trackers) {
        const RbPreset *p = findPreset("trackers");
        for (const PresetEntry &e : k_trackersRev1) {
            bool kept = false;
            for (size_t i = 0; i < p->n; ++i) kept = kept || sameEntry(p->t[i], e);
            if (kept) continue;
            for (size_t j = 0; j < targetFilters.size();) {
                if (trackersPut(targetFilters[j], e)) { targetFilters.erase(targetFilters.begin() + j); changed = true; }
                else j++;
            }
        }
        for (TargetFilter &f : targetFilters)
            for (size_t i = 0; i < p->n; ++i) {
                if (!sameFilter(f, p->t[i].type, p->t[i].identifier)) continue;
                String d = String(p->label) + ": " + p->t[i].description;
                if (f.description != d) { f.description = d; changed = true; }
            }
        changed = presetByTable(p->t, p->n, p->label, false) > 0 || changed;
    }
    /* MESHTASTIC's own filter (presetByTable wrote it "Meshtastic: ..."), not one someone added */
    const RbPreset *m = findPreset("meshtastic");
    char mine[24];
    snprintf(mine, sizeof mine, "%s: ", m->label);
    bool mesh = false;
    for (size_t i = 0; i < m->n; ++i)
        for (size_t j = 0; j < targetFilters.size();) {
            const TargetFilter &f = targetFilters[j];
            if (sameFilter(f, m->t[i].type, m->t[i].identifier) && f.description.startsWith(mine)) {
                targetFilters.erase(targetFilters.begin() + j);
                mesh = changed = true;
            } else {
                j++;
            }
        }
    if (changed) rb_serial.printf("DETECTOR: presets brought up to revision %u (trackers%s, meshtastic%s)\n", RB_PRESETS_REV,
                                  trackers ? " renewed" : " off, left off", mesh ? " switched off" : " was off");
    return changed || police || drones;
}

// Setup, right after the filters loaded and before the scan starts (raw setup): the old
// colon-less OUIs fixed, and on a Recon's first run (NVS ouispy/rbdef not set yet) with an
// empty list, the default presets on. Once only: what is switched off afterwards stays off.
// A list from older presets is brought up to date once (presetsUpgrade), its first run marked
// or not: a list older than the mark (d83c856) has none.
void rbDetLoaded()
{
    bool save = fixMacIds();
    preferences.begin("ouispy", true);
    bool done = preferences.getBool("rbdef", false);
    uint8_t rev = preferences.getUChar("rbrev", 0);
    bool flockMigrated = preferences.getBool("flock_v1", false);
    preferences.end();
    if (!done && targetFilters.empty()) {
        int on = 0;
        for (const RbPreset &p : k_rbPresets)
            if (p.dflt && presetByTable(p.t, p.n, p.label, false) > 0) on++;
        save = save || on > 0;
        flockMigrated = true;
        rb_serial.printf("DETECTOR: first run, %d presets on (det unpreset <name> takes one off)\n", on);
    } else if (rev < RB_PRESETS_REV) {
        save = presetsUpgrade(rev) || save;
    }
    if (!flockMigrated) {
        int added = presetByTable(RB_PRESET_FLOCK, RB_N(RB_PRESET_FLOCK), "Flock / ALPR", false);
        if (added > 0) save = true;
        rb_serial.printf("DETECTOR: flock_v1 migration added %d Flock / ALPR signatures\n", added);
    }
    if (!done || rev < RB_PRESETS_REV || !flockMigrated) {
        preferences.begin("ouispy", false);
        preferences.putBool("rbdef", true);
        preferences.putUChar("rbrev", RB_PRESETS_REV);
        preferences.putBool("flock_v1", true);
        preferences.end();
    }
    if (save) saveConfiguration();
}
#endif
