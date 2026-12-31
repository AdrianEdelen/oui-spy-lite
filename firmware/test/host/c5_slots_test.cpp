// c5_slots_test.cpp - the display's view of the C5's OTA slots (lib/oui_mesh/src/c5_slots.h):
// the third slot's STATUS packet merged into the first, an image's kind from its bytes, and where
// each update goes: the slot of its own kind, else an empty one; never another kind's slot, never
// the image running.
//
//   test/host/run_tests.sh
#include "c5_slots.h"

#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

static int s_checks, s_fail;
#define CHECK(c, ...) do { ++s_checks; if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); ++s_fail; } } while (0)

// The C5's answers, as link_ota.h writes them (the second packet only on a three-slot C5).
static const char *k_two =
    "{\"run\":1,\"pend\":0,\"s0\":{\"kind\":\"\",\"app\":\"c5vrx3\",\"ver\":\"a5270cb-dirty\",\"built\":\"Nov  8 2026 19:41:37\"},"
    "\"s1\":{\"kind\":\"reconrid\",\"app\":\"arduino-lib-buil\",\"ver\":\"14a0af9\",\"built\":\"Mar 31 2026 11:44:16\"}}";
static const char *k_s2_sdr = "{\"s2\":{\"kind\":\"\",\"app\":\"esp_sdr\",\"ver\":\"c0f071c\",\"built\":\"Nov 12 2026 21:31:09\"}}";
static const char *k_s2_empty = "{\"s2\":{}}";
// ...and with each slot's build (link_ota.h link_ota_slot_shas): the app tells its own from them
static const char *k_s2_sha =
    "{\"s2\":{\"kind\":\"\",\"app\":\"esp_sdr\",\"ver\":\"c0f071c\",\"built\":\"Nov 29 2026 15:55:23\"},\"sha\":\"9a0b1c2d,bd84e44d,05e2f14d\"}";

static std::vector<uint8_t> image(const char *app, const char *marker)
{
    std::vector<uint8_t> b(400000, 0x5a);
    b[0] = 0xE9;
    b[12] = 0x17;
    memset(&b[32], 0, 200);
    memcpy(&b[80], app, strlen(app));          // the app description's project name
    if (marker) memcpy(&b[250000], marker, strlen(marker));
    return b;
}

int main()
{
    char m[512];

    // merging
    c5_status_merge(m, sizeof(m), k_two, k_s2_sdr);
    CHECK(strstr(m, "\"s1\":{\"kind\":\"reconrid\"") && strstr(m, ",\"s2\":{\"kind\":\"\",\"app\":\"esp_sdr\"") &&
          m[strlen(m) - 1] == '}' && m[strlen(m) - 2] == '}', "merged: %s", m);
    CHECK(strlen(m) == strlen(k_two) + strlen(k_s2_sdr) - 1, "merged length %zu", strlen(m));
    c5_status_merge(m, sizeof(m), k_two, nullptr);
    CHECK(!strcmp(m, k_two), "no second packet: %s", m);
    c5_status_merge(m, 200, k_two, k_s2_sdr);
    CHECK(!strstr(m, "s2"), "no room for s2: the first alone (%zu)", strlen(m));
    c5_status_merge(m, sizeof(m), k_two, "garbage");
    CHECK(!strcmp(m, k_two), "a bad second packet is left out: %s", m);
    // the slots' builds come with the third slot, merged in whole (an older display does the same)
    c5_status_merge(m, sizeof(m), k_two, k_s2_sha);
    CHECK(strstr(m, ",\"s2\":{\"kind\":\"\",\"app\":\"esp_sdr\"") && strstr(m, "\"sha\":\"9a0b1c2d,bd84e44d,05e2f14d\"}") &&
              m[strlen(m) - 1] == '}',
          "merged with the builds: %s", m);
    {
        // both packets at their longest (255 each, as link_ota.h caps them) fit C5_STATUS_MAX (512)
        std::string first = "{\"run\":1,\"x\":\"" + std::string(255 - 15, 'a') + "\"}";
        std::string second = "{\"s2\":{},\"sha\":\"" + std::string(255 - 19, 'b') + "\"}";
        char big[512];
        c5_status_merge(big, sizeof(big), first.c_str(), second.c_str());
        CHECK(strstr(big, "\"sha\":") != nullptr, "two whole packets merged in 512: %zu + %zu", first.size(), second.size());
    }

    // kinds from the bytes
    auto vrx = image("c5vrx3", "OUISPY-KIND=reconvrx");
    auto vrxOld = image("c5vrx3", nullptr);     // C5VRX before its marker
    auto rid = image("arduino-lib-builder", "OUISPY-KIND=reconrid");
    auto sdr = image("esp_sdr", nullptr);
    auto other = image("something", nullptr);
    CHECK(!strcmp(c5_image_kind(vrx.data(), vrx.size()), "reconvrx"), "C5VRX kind");
    CHECK(!strcmp(c5_image_kind(vrxOld.data(), vrxOld.size()), "reconvrx"), "old C5VRX kind (app name)");
    CHECK(!strcmp(c5_image_kind(rid.data(), rid.size()), "reconrid"), "scanner kind");
    CHECK(!strcmp(c5_image_kind(sdr.data(), sdr.size()), "esp_sdr"), "ESP-SDR kind");
    CHECK(!strcmp(c5_image_kind(other.data(), other.size()), ""), "unknown image");

    // where updates go: the scanner runs (slot 1); C5VRX in 0; ESP-SDR in 2 (or 2 empty)
    char three[512], fresh[512];
    c5_status_merge(three, sizeof(three), k_two, k_s2_sdr);
    c5_status_merge(fresh, sizeof(fresh), k_two, k_s2_empty);
    CHECK(c5_slot_for(three, "esp_sdr") == 3, "ESP-SDR goes to its own slot 2: %d", c5_slot_for(three, "esp_sdr"));
    CHECK(c5_slot_for(fresh, "esp_sdr") == 3, "ESP-SDR goes to the empty slot 2: %d", c5_slot_for(fresh, "esp_sdr"));
    CHECK(c5_slot_for(three, "reconvrx") == 1, "C5VRX goes to its own slot 0: %d", c5_slot_for(three, "reconvrx"));
    CHECK(c5_slot_for(fresh, "reconvrx") == 1, "C5VRX goes to its own slot 0, not the empty one: %d", c5_slot_for(fresh, "reconvrx"));
    CHECK(c5_slot_for(three, "reconrid") == -1, "the scanner, running: refused, %d", c5_slot_for(three, "reconrid"));
    CHECK(c5_slot_for(fresh, "reconrid") == -1, "the scanner, running, a slot empty: still refused (never two scanners), %d",
          c5_slot_for(fresh, "reconrid"));
    CHECK(c5_slot_for(three, "") == -1, "an unknown image with no empty slot: refused, %d", c5_slot_for(three, ""));
    CHECK(c5_slot_for(fresh, "") == 3, "an unknown image: the empty slot, %d", c5_slot_for(fresh, ""));

    // a two-slot C5 (no second packet): ESP-SDR has nowhere to go but over another kind: refused
    CHECK(c5_slot_for(k_two, "esp_sdr") == -1, "two slots, ESP-SDR: refused (never over C5VRX), %d", c5_slot_for(k_two, "esp_sdr"));
    CHECK(c5_slot_for(k_two, "reconvrx") == 1, "two slots, C5VRX: its own slot 0, %d", c5_slot_for(k_two, "reconvrx"));

    // C5VRX running (slot 0): the scanner's update goes to slot 1
    char vrxRuns[512];
    snprintf(vrxRuns, sizeof(vrxRuns), "%s", three);
    vrxRuns[7] = '0';                          // "run":0
    CHECK(c5_slot_for(vrxRuns, "reconrid") == 2, "C5VRX running: the scanner's update to slot 1, %d", c5_slot_for(vrxRuns, "reconrid"));
    CHECK(c5_slot_for(vrxRuns, "reconvrx") == -1, "C5VRX running: its own update refused, %d", c5_slot_for(vrxRuns, "reconvrx"));

    // nothing heard from the C5: the spare, as before
    CHECK(c5_slot_for("", "esp_sdr") == 0, "unknown status: 0");

    // on trial or not (c5_ota.cpp holds BOOT for an image that says "pend":1)
    CHECK(c5_status_pend(three) == 0, "pend 0: %d", c5_status_pend(three));
    char trial[512];
    snprintf(trial, sizeof(trial), "%s", three);
    char *pd = strstr(trial, "\"pend\":0");
    CHECK(pd != nullptr, "the status has pend");
    if (pd) pd[7] = '1';
    CHECK(c5_status_pend(trial) == 1, "pend 1: %d", c5_status_pend(trial));
    CHECK(c5_status_pend("{\"run\":1,\"s0\":{},\"s1\":{}}") == -1, "no pend (an older receiver): -1");
    CHECK(c5_status_pend("") == -1 && c5_status_pend(nullptr) == -1, "nothing heard: -1");
    CHECK(c5_status_pend("{\"run\":1,\"pend\":0,\"s0\":{\"kind\":\"\",\"app\":\"pend\",\"ver\":\"1\"}}") == 0,
          "an app named pend: still the run's pend");

    printf("c5_slots_test: %d checks, %d failed\n", s_checks, s_fail);
    return s_fail ? 1 : 0;
}
