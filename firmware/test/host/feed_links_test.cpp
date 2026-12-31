/* feed_links_test.cpp - the phone's and the desktop's feed, built from the real lib/recon_link/src/rb_out.cpp (what every
 * Serial print of the modes, the mesh and the mesh detect goes through) with a USB port and a Bluetooth console of
 * the host's:
 *
 *   both       USB and Bluetooth linked at once: every line on both, byte for byte
 *   one        Bluetooth alone, USB alone: the line on that one, and the board says a console listens (isSerialConnected)
 *   none       neither: it says none listens (the feed is not built)
 *   stalled    a desktop that stopped reading USB: whole lines or none there, Bluetooth gets them all
 *   packets    a mesh detect's frames for a Recon on its USB-C (usb_link_core.h): on USB alone, never Bluetooth; the
 *              USB stream (lines and packets) gives the Recon every frame and the lines stay whole for a desktop
 */
#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include "Arduino.h"
#include "rb_out.h"
#include "../../lib/recon_shell/src/usb_link_core.h"

static int g_pass, g_fail;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        if (c) {                                                                                                       \
            g_pass++;                                                                                                  \
        } else {                                                                                                       \
            g_fail++;                                                                                                  \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

/* ------------------------------------------------------------------ the host's USB port and Bluetooth console */
static bool g_usb, g_ble;
static int g_room = 4096;
static std::string g_usbOut, g_bleOut;
static uint32_t g_ms, g_us;

uint32_t millis() { return g_ms; }
uint32_t micros() { return g_us += 1; }
void delay(uint32_t ms) { g_ms += ms; }

HostSerial Serial;
int HostSerial::availableForWrite() { return g_room; }
size_t HostSerial::write(const uint8_t *b, size_t n)
{
    if (!g_usb) return 0;
    g_usbOut.append((const char *)b, n);
    return n;
}
HostSerial::operator bool() const { return g_usb; }

bool rb_ble_ready(void) { return g_ble; }
void rb_ble_text(const uint8_t *b, size_t n)
{
    if (g_ble) g_bleOut.append((const char *)b, n);
}
void rb_crash_tail(const uint8_t *, size_t) {}

static void reset(bool usb, bool ble)
{
    g_usb = usb;
    g_ble = ble;
    g_room = 4096;
    g_usbOut.clear();
    g_bleOut.clear();
}

static const char *k_lines[] = {
    "DET {\"mac\":\"AA:BB:CC:DD:EE:FF\",\"node\":\"A1B2C3\",\"rssi\":-71,\"type\":\"BLE\",\"desc\":\"LORA 0C0D0E Axon\"}",
    "RID {\"mac\":\"60:60:1F:00:00:01\",\"node\":\"0C0D0E\",\"rssi\":-80,\"src\":\"lora\",\"id\":\"1581F5BK\"}",
    "SENSE {\"node\":\"0C0D0E\",\"seq\":7,\"ev\":1,\"pres\":1}",
    "SENSOR {\"s\":\"uart\",\"from\":\"RCN1\",\"text\":\"hello\"}",
    "MDETECT {\"lora\":1,\"wifi\":0,\"ble\":1}",
};

static std::string printAll()
{
    std::string want;
    for (const char *l : k_lines) {
        rb_out.println(l);
        want += l;
        want += "\r\n";
    }
    return want;
}

static void t_links()
{
    reset(true, true);
    CHECK((bool)rb_out, "both: a console listens");
    std::string want = printAll();
    CHECK(g_usbOut == want && g_bleOut == want, "both: every line on USB and Bluetooth, byte for byte");
    reset(false, true);
    want = printAll();
    CHECK((bool)rb_out && g_usbOut.empty() && g_bleOut == want, "Bluetooth alone");
    reset(true, false);
    want = printAll();
    CHECK((bool)rb_out && g_usbOut == want && g_bleOut.empty(), "USB alone (a desktop app, an Android phone on USB-C)");
    reset(false, false);
    CHECK(!(bool)rb_out, "neither: none listens");
}

static void t_stalled()
{
    reset(true, true);
    g_room = 40;   /* a desktop that stopped reading: its buffer nearly full */
    std::string want = printAll();
    CHECK(g_bleOut == want, "Bluetooth gets every line while USB is stalled");
    /* USB: whole writes or none, never a cut line (println writes the text, then CR LF) */
    bool whole = true;
    for (const char *l : k_lines) {
        size_t at = g_usbOut.find(l);
        if (strlen(l) > 40) whole = whole && at == std::string::npos;
    }
    CHECK(whole, "USB: a line longer than its room never goes in part");
}

static void t_packets()
{
    reset(true, true);
    std::vector<std::vector<uint8_t>> sent;
    std::string lines;
    for (int i = 0; i < 50; i++) {
        rb_out.println(k_lines[i % 5]);
        lines += k_lines[i % 5];
        lines += "\r\n";
        std::vector<uint8_t> f(i % 2 ? 250 : 64);
        for (size_t k = 0; k < f.size(); k++) f[k] = (uint8_t)(i * 31 + k * 7);
        uint8_t pkt[LINK_PKT_MAX];
        int n = ul_frame(pkt, f.data(), (int)f.size(), -60, 1);
        CHECK(rb_out_usb_packet(pkt, (size_t)n), "packet %d sent", i);
        sent.push_back(f);
    }
    CHECK(g_bleOut == lines, "Bluetooth: the lines alone, never a packet");
    /* the Recon on the other end: every frame */
    struct G { std::vector<std::vector<uint8_t>> f; } g;
    ul_sink_t sk = { [](void *c, const uint8_t *f, int len, int8_t, uint8_t) { ((G *)c)->f.emplace_back(f, f + len); }, nullptr, &g };
    ul_rx_t r;
    ul_rx_init(&r, &sk);
    ul_rx_feed(&r, (const uint8_t *)g_usbOut.data(), (int)g_usbOut.size());
    CHECK(g.f == sent, "the Recon gets all %zu frames from the USB stream (%zu)", sent.size(), g.f.size());
    /* the lines stay whole between the packets: a desktop app reading lines still finds each one */
    bool found = true;
    for (const char *l : k_lines) found = found && g_usbOut.find(std::string(l) + "\r\n") != std::string::npos;
    CHECK(found, "every line whole on USB between the packets");
    /* a packet with no room goes not at all */
    g_room = 10;
    uint8_t pkt[LINK_PKT_MAX];
    uint8_t f[64] = {};
    size_t before = g_usbOut.size();
    int n = ul_frame(pkt, f, 64, 0, 1);
    CHECK(!rb_out_usb_packet(pkt, (size_t)n) && g_usbOut.size() == before, "no room: no part of a packet");
    reset(false, true);
    CHECK(!rb_out_usb_packet(pkt, (size_t)n) && g_bleOut.empty(), "no USB: the packet goes nowhere, not to Bluetooth");
}

int main()
{
    t_links();
    t_stalled();
    t_packets();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
