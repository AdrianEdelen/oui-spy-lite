// det_sig_test.cpp - the Detector's signatures read from an advert's bytes
// (lib/blue_modes/src/det_sig.c), on adverts laid out as the specs and the published research
// give them:
//   Apple Find My: OpenHaystack's ESP32 template and Heinrich et al., "Who Can Find My Devices?"
//     (PoPETs 2021) Table 2 (4C 00 12 19, status, 22 key bytes, key bits, hint); the status
//     byte's device type (status & 0x30) as AirGuard classifies it (DeviceManager.kt).
//   Samsung SmartTag2: AirCatch (arXiv 2602.07656) Fig. 8(c), the service data example of
//     Yu et al. (arXiv 2210.14702) Fig. 3.
//   Google Find Hub (FMDN): the Find Hub Network Accessory Specification, Tables 15 and 16.
//   Eddystone: its protocol specification (UID 0x00, URL 0x10, TLM 0x20, EID 0x30).
//   Meshtastic: firmware src/BluetoothCommon.cpp (the UUID's bytes as sent), the adverts of its
//     nRF52, ESP32 2.2-2.7, ESP32 2.8 and ESP32 1.x builds.
//   DULT: draft-ietf-dult-accessory-protocol, Table 1.
//
//   test/host/run_tests.sh
#include "det_sig.h"

#include <stdio.h>
#include <string.h>

#include <initializer_list>
#include <vector>

static int checks, fails;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        ++checks;                                                          \
        if (!(cond)) {                                                     \
            ++fails;                                                       \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);         \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

typedef std::vector<uint8_t> Adv;

static Adv cat(std::initializer_list<Adv> parts)
{
    Adv a;
    for (const Adv &p : parts) a.insert(a.end(), p.begin(), p.end());
    return a;
}

static Adv fill(size_t n, uint8_t from)
{
    Adv a;
    for (size_t i = 0; i < n; ++i) a.push_back((uint8_t)(from + i * 7));
    return a;
}

static bool svc(const Adv &a, uint16_t v) { return ds_has_svc16(a.data(), a.size(), v); }
static bool mfr(const Adv &a, const char *id) { return ds_mfr_match(a.data(), a.size(), id); }

/* An Apple Find My advert away from its owner: the whole 31 bytes, nothing else in them. */
static Adv findMy(uint8_t status) { return cat({ { 0x1E, 0xFF, 0x4C, 0x00, 0x12, 0x19, status }, fill(22, 0x31), { 0x02, 0x00 } }); }
/* Near its owner: status and the key's top bits only. */
static Adv findMyNear(uint8_t status) { return { 0x07, 0xFF, 0x4C, 0x00, 0x12, 0x02, status, 0x01 }; }

static const uint8_t k_mesh[16] = { 0x6b, 0xa1, 0xb2, 0x18, 0x15, 0xa8, 0x46, 0x1f, 0x9f, 0xa8, 0x5d, 0xca, 0xe2, 0x73, 0xea, 0xfd };
/* The UUID as sent: least significant byte first (BluetoothCommon.cpp MESH_SERVICE_UUID_16). */
static const Adv k_meshAir = { 0xfd, 0xea, 0x73, 0xe2, 0xca, 0x5d, 0xa8, 0x9f, 0x1f, 0x46, 0xa8, 0x15, 0x18, 0xb2, 0xa1, 0x6b };

static void apple()
{
    const char *airtag = "004C:121910/FFFF30", *acc = "004C:121920/FFFF30", *pods = "004C:121930/FFFF30";
    Adv tag = findMy(0x10), tagLow = findMy(0x90), tagKept = findMy(0x14);
    CHECK(tag.size() == 31, "a full Find My advert is 31 bytes, %zu", tag.size());
    CHECK(mfr(tag, airtag), "an AirTag");
    CHECK(mfr(tagLow, airtag), "an AirTag whose battery is low (bits 6-7)");
    CHECK(mfr(tagKept, airtag), "an AirTag with bit 2 set");
    CHECK(!mfr(tag, acc) && !mfr(tag, pods), "an AirTag is no other kind");
    CHECK(mfr(findMy(0x20), acc) && !mfr(findMy(0x20), airtag), "a third-party Find My accessory");
    CHECK(mfr(findMy(0x30), pods) && !mfr(findMy(0x30), airtag) && !mfr(findMy(0x30), acc), "AirPods");
    /* the 0x18 mask the old presets used took AirPods (0x30) for an AirTag */
    CHECK(mfr(findMy(0x30), "004C:121910/FFFF18"), "the old mask's mistake, kept as a reminder");
    for (uint8_t st : { 0x00, 0x04, 0x40, 0xC0 })
        CHECK(!mfr(findMy(st), airtag) && !mfr(findMy(st), acc) && !mfr(findMy(st), pods), "an iPhone or Mac (status %02X) is no tracker", st);
    CHECK(mfr(findMy(0x00), "004C:1219"), "any Find My device away from its owner, no mask");
    CHECK(mfr(findMy(0x00), "004c:121900/ffff30"), "lower case");
    /* near its owner it says too little to follow anyone: never the away-from-owner rules */
    CHECK(!mfr(findMyNear(0x10), airtag), "an AirTag near its owner");
    CHECK(mfr(findMyNear(0x10), "004C:1202"), "but a rule for it can be written");
    /* another Apple advert (Nearby Info) is not Find My */
    CHECK(!mfr({ 0x07, 0xFF, 0x4C, 0x00, 0x10, 0x02, 0x0B, 0x00 }, "004C:12"), "Nearby Info");
    /* another company's data with the same bytes */
    CHECK(!mfr({ 0x08, 0xFF, 0x4D, 0x00, 0x12, 0x19, 0x10, 0x00, 0x00 }, airtag), "company 0x004D");
    /* the second of two 0xFF structures */
    CHECK(mfr(cat({ { 0x05, 0xFF, 0x75, 0x00, 0x01, 0x02 }, findMy(0x10) }), airtag), "after Samsung's data");
    /* too short for the rule's bytes */
    CHECK(!mfr({ 0x05, 0xFF, 0x4C, 0x00, 0x12, 0x19 }, airtag), "cut short after the length");
}

static void ids()
{
    Adv tag = findMy(0x10);
    for (const char *bad : { "004C", "004C:", "004C:1", "004C:12/F", "004C:12/FFFF", "ZZZZ:12", "004C:12/GG", "004C:1G", "04C:12", "004C-12",
                             "004C:/FF", "" })
        CHECK(!mfr(tag, bad), "\"%s\" is not company data", bad);
    CHECK(!ds_mfr_match(tag.data(), tag.size(), nullptr), "no identifier");
    CHECK(!ds_mfr_match(nullptr, 0, "004C:12"), "no advert");

    uint8_t u[16];
    CHECK(ds_parse_uuid128("6ba1b218-15a8-461f-9fa8-5dcae273eafd", u) && !memcmp(u, k_mesh, 16), "with its dashes");
    CHECK(ds_parse_uuid128("6BA1B21815A8461F9FA85DCAE273EAFD", u) && !memcmp(u, k_mesh, 16), "32 hex digits");
    CHECK(!ds_parse_uuid128("6ba1b218-15a8-461f-9fa8-5dcae273eaf", u), "31 digits");
    CHECK(!ds_parse_uuid128("6ba1b218-15a8-461f-9fa8-5dcae273eafd0", u), "33 digits");
    CHECK(!ds_parse_uuid128("6ba1b218-15a8-461f-9fa8-5dcae273eafg", u), "not hex");
    CHECK(!ds_parse_uuid128(nullptr, u), "nothing");
}

static void samsung()
{
    /* SmartTag2 (AirCatch Fig. 8c): Flags, FD5A in an incomplete 16-bit list, its Service Data */
    Adv sd = { 0x15, 0x6b, 0xfa, 0x00, 0xc8, 0x40, 0x62, 0xb2, 0x8f, 0x00, 0xe2, 0x60, 0xc3, 0x00, 0x00, 0x00, 0xad, 0x01, 0x8b, 0x47 };
    Adv tag2 = cat({ { 0x02, 0x01, 0x04, 0x03, 0x02, 0x5a, 0xfd, 0x17, 0x16, 0x5a, 0xfd }, sd });
    CHECK(tag2.size() == 31, "SmartTag2's advert is 31 bytes, %zu", tag2.size());
    CHECK(svc(tag2, 0xFD5A), "SmartTag2");
    /* the same in Service Data alone: what the old matcher (the service list only) missed */
    Adv only = cat({ { 0x02, 0x01, 0x06, 0x17, 0x16, 0x5a, 0xfd }, sd });
    CHECK(svc(only, 0xFD5A), "SmartTag in Service Data alone");
    CHECK(!svc(only, 0xFD59) && !svc(only, 0xFD69), "not the unregistered tag, not a Galaxy phone");
    CHECK(svc({ 0x03, 0x03, 0x69, 0xfd }, 0xFD69) && !svc({ 0x03, 0x03, 0x69, 0xfd }, 0xFD5A), "a Galaxy phone in lost mode is FD69");
}

static void tile()
{
    Adv t = cat({ { 0x02, 0x01, 0x06, 0x03, 0x03, 0xed, 0xfe, 0x0d, 0x16, 0xed, 0xfe, 0x02, 0x00 }, fill(8, 0x11) });
    CHECK(svc(t, 0xFEED) && !svc(t, 0xFEEC), "an activated Tile");
    CHECK(svc({ 0x03, 0x16, 0xec, 0xfe }, 0xFEEC), "a Tile not yet activated, in Service Data");
    /* the 32-bit and 128-bit forms of a 16-bit UUID */
    CHECK(svc({ 0x05, 0x05, 0xed, 0xfe, 0x00, 0x00 }, 0xFEED), "32-bit list");
    CHECK(svc({ 0x11, 0x07, 0xfb, 0x34, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00, 0xed, 0xfe, 0x00, 0x00 }, 0xFEED), "base UUID");
    /* a maker's own 128-bit UUID that holds ED FE where the base form keeps it: not FEED */
    CHECK(!svc({ 0x11, 0x07, 0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0xed, 0xfe, 0x40, 0x6e }, 0xFEED), "vendor UUID");
    /* padding and a structure cut short */
    CHECK(svc({ 0x00, 0x00, 0x02, 0x01, 0x06, 0x03, 0x03, 0xed, 0xfe }, 0xFEED), "zero padding first");
    CHECK(!svc({ 0x05, 0x03, 0xed, 0xfe }, 0xFEED), "a list that runs past the end");
    CHECK(!svc({}, 0xFEED) && !ds_has_svc16(nullptr, 3, 0xFEED), "nothing");
}

static void google()
{
    Adv flags = { 0x02, 0x01, 0x06 };
    Adv f160 = cat({ flags, { 0x18, 0x16, 0xaa, 0xfe, 0x40 }, fill(20, 0x21) });
    Adv f160h = cat({ flags, { 0x19, 0x16, 0xaa, 0xfe, 0x41 }, fill(20, 0x21), { 0x5c } });
    Adv f256 = cat({ flags, { 0x24, 0x16, 0xaa, 0xfe, 0x40 }, fill(32, 0x21) });
    CHECK(ds_fmdn(f160.data(), f160.size()) == 0x40, "a 160-bit frame");
    CHECK(ds_fmdn(f160h.data(), f160h.size()) == 0x41, "unwanted-tracking protection on, hashed flags");
    CHECK(ds_fmdn(f256.data(), f256.size()) == 0x40, "a 256-bit frame");
    /* the frame from a phone or headphones: they support BR/EDR, so their Flags cannot say LE only */
    Adv phone = cat({ { 0x02, 0x01, 0x02 }, { 0x18, 0x16, 0xaa, 0xfe, 0x40 }, fill(20, 0x21) });
    CHECK(ds_fmdn(phone.data(), phone.size()) == 0, "a phone's frame");
    Adv noFlags = cat({ { 0x18, 0x16, 0xaa, 0xfe, 0x40 }, fill(20, 0x21) });
    CHECK(ds_fmdn(noFlags.data(), noFlags.size()) == 0, "no Flags");
    /* Eddystone's own frames are never a tracker, whatever their length */
    for (uint8_t ft : { 0x00, 0x10, 0x20, 0x30 }) {
        Adv e = cat({ flags, { 0x03, 0x03, 0xaa, 0xfe, 0x17, 0x16, 0xaa, 0xfe, ft }, fill(19, 0x01) });
        CHECK(ds_fmdn(e.data(), e.size()) == 0, "Eddystone frame %02X", ft);
        CHECK(svc(e, 0xFEAA), "but a filter for FEAA itself still has it");
    }
    Adv e18 = cat({ flags, { 0x18, 0x16, 0xaa, 0xfe, 0x30 }, fill(20, 0x21) });
    CHECK(ds_fmdn(e18.data(), e18.size()) == 0, "Eddystone EID at a Find Hub frame's length");
    Adv short40 = cat({ flags, { 0x17, 0x16, 0xaa, 0xfe, 0x40 }, fill(19, 0x21) });
    CHECK(ds_fmdn(short40.data(), short40.size()) == 0, "0x40 at no frame's length");
    /* Fast Pair's Service Data beside the frame: both read */
    Adv fp = cat({ flags, { 0x06, 0x16, 0x2c, 0xfe, 0x00, 0x00, 0x00 }, { 0x18, 0x16, 0xaa, 0xfe, 0x40 }, fill(20, 0x21) });
    CHECK(ds_fmdn(fp.data(), fp.size()) == 0x40 && svc(fp, 0xFE2C), "after Fast Pair's");
}

static void meshtastic()
{
    /* nRF52 (NRF52Bluetooth.cpp startAdv): Flags, the UUID in a complete list */
    Adv nrf = cat({ { 0x02, 0x01, 0x06, 0x11, 0x07 }, k_meshAir });
    CHECK(nrf.size() == 21, "nRF52's advert, %zu", nrf.size());
    CHECK(ds_has_uuid128(nrf.data(), nrf.size(), k_mesh), "nRF52");
    /* ESP32 2.8: incomplete list once it has been connected, a 2-byte name, interval range */
    Adv esp28 = cat({ { 0x02, 0x01, 0x06, 0x11, 0x06 }, k_meshAir, { 0x03, 0x08, 0x4d, 0x65, 0x05, 0x12, 0x06, 0x00, 0x12, 0x00 } });
    CHECK(esp28.size() == 31 && ds_has_uuid128(esp28.data(), esp28.size(), k_mesh), "ESP32 2.8");
    /* ESP32 2.2-2.7: the battery service first */
    Adv esp27 = cat({ { 0x02, 0x01, 0x06, 0x03, 0x03, 0x0f, 0x18, 0x11, 0x07 }, k_meshAir });
    CHECK(ds_has_uuid128(esp27.data(), esp27.size(), k_mesh), "ESP32 2.7");
    /* ESP32 1.x: the UUID only in the scan response, which NimBLE keeps after the advert */
    Adv esp1 = cat({ { 0x02, 0x01, 0x06, 0x02, 0x0a, 0x09, 0x10, 0x09, 'M', 'e', 's', 'h', 't', 'a', 's', 't', 'i', 'c', '_', 'a', 'b', '1', '2' },
                     { 0x11, 0x07 }, k_meshAir });
    CHECK(ds_has_uuid128(esp1.data(), esp1.size(), k_mesh), "ESP32 1.x, from its scan response");
    CHECK(ds_has_uuid128(cat({ { 0x11, 0x21 }, k_meshAir }).data(), 18, k_mesh), "128-bit Service Data counts, as on the mesh's detectors");
    /* not Meshtastic: the Nordic UART service, the UUID written forwards, the UUID cut short */
    Adv nus = { 0x11, 0x07, 0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e };
    CHECK(!ds_has_uuid128(nus.data(), nus.size(), k_mesh), "Nordic UART");
    Adv fwd = cat({ { 0x11, 0x07 }, Adv(k_mesh, k_mesh + 16) });
    CHECK(!ds_has_uuid128(fwd.data(), fwd.size(), k_mesh), "the UUID's bytes in written order are another UUID");
    Adv cut = cat({ { 0x11, 0x07 }, Adv(k_meshAir.begin(), k_meshAir.begin() + 12) });
    CHECK(!ds_has_uuid128(cut.data(), cut.size(), k_mesh), "cut short");
    CHECK(!ds_has_uuid128(cat({ { 0x11, 0x15 }, k_meshAir }).data(), 18, k_mesh), "a solicitation is no advert of the service");
}

static void dult()
{
    Adv d = { 0x02, 0x01, 0x06, 0x05, 0x16, 0xb2, 0xfc, 0x02, 0x00 };
    CHECK(svc(d, 0xFCB2), "a DULT location-enabled payload, Google's network, separated");
}

static void names()
{
    CHECK(ds_name_pattern("S################C", "S1a2b3c4d5e6f7a8bC"), "a Tesla's name");
    CHECK(ds_name_pattern("s################c", "S1A2B3C4D5E6F7A8BC"), "any case");
    CHECK(!ds_name_pattern("S################C", "S1a2b3c4d5e6f7a8bX"), "wrong end");
    CHECK(!ds_name_pattern("S################C", "S1a2b3c4d5e6f7a8gC"), "not hex");
    CHECK(ds_name_pattern("Flipper *", "Flipper Zorro"), "a prefix");
    CHECK(ds_name_pattern("?eta*", "Meta glasses"), "any one character");
    CHECK(ds_name_pattern("*", "") && ds_name_pattern("a*b", "ab") && !ds_name_pattern("a*b", "a"), "runs");
    CHECK(!ds_name_pattern("x", nullptr) && !ds_name_pattern(nullptr, "x"), "nothing");
}

int main()
{
    apple();
    ids();
    samsung();
    tile();
    google();
    meshtastic();
    dult();
    names();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
