/* md_bridge.cpp - the mesh detect (meshbridge/platformio.ini, RB_MESH_BRIDGE): the OUI SPY build, every
 * mode still switchable, plus:
 *
 *   Remote ID always on   Bluetooth Remote ID from the board's own scan whenever the running mode scans no
 *                         Bluetooth of its own (rb_wardrive.cpp ownScan, md_ble_rid); Wi-Fi Remote ID on
 *                         channel 6 when switched on (`mdetect wifi on`, hl_sniff.cpp, md_wifi_rid): off by
 *                         default, it costs the mesh its share of the radio (the bench plan measures it).
 *   the Meshtastic link   the Mesh Detect PCB's Heltec V3 (serial module in TEXTMSG mode, 115200, rxd 19,
 *                         txd 20): pad D4 (GPIO5) TX -> Heltec pin 19, pad D5 (GPIO6) RX <- Heltec pin 20,
 *                         as every Mesh Detect firmware (a board wired the other way is found by itself). What this
 *                         board prints, its own and the mesh's (detections, drones, sensors' readings), goes
 *                         out over LoRa in OSM2 lines (bridge_core.h), paced; what comes in over LoRa goes into
 *                         this mesh as this board's, under the far node that saw it, and to the phone. So a
 *                         Recon, an OUI SPY or another mesh detect on the other side of the LoRa link reports
 *                         here, and this mesh's reports reach them.
 *
 * No storms, no loops (bridge_core.h): what came over LoRa is never sent back over it (its desc "LORA
 * <node>", a drone's source byte 3, a sensor's flag 0x80); two bridges on one mesh do not both put the same
 * LoRa line in (a random wait, dropped once the other's copy is heard); one LoRa message per gap at most.
 *
 * Sending over LoRa is off until `mdetect lora on`: the radio sends on its primary channel, which must be
 * the fleet's private one (never a public channel). Receiving is always on.
 *
 * USB: the same feed as Bluetooth on the USB console (the desktop apps, an Android phone on USB-C), both
 *      at once. A Recon on the USB-C instead (its display as USB host, `usblink on` there) asks with
 *      `usblink recon`; then this board's mesh frames go to it too (usb_link_core.h).
 *
 * Console: mdetect                    the state and counts (an MDETECT line)
 *          mdetect lora on|off        send over LoRa
 *          mdetect wifi on|off        Wi-Fi Remote ID on channel 6
 *          mdetect gap <seconds>      between two LoRa messages (5 or more; 15 by default)
 *          mdetect swap               the Heltec's two pins the other way round now
 */
#if defined(BOARD_OUISPY_XIAO) && defined(RB_MESH_BRIDGE)

#include <Arduino.h>
#include <Preferences.h>
#include <esp_random.h>
#include <string.h>

#include "bridge_core.h"
#include "grove_uart_core.h"
#include "mesh.h"
#include "rb_mesh.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */
#include "rid.h"
#include "sense_core.h"
#include "usb_link_core.h"

bool isSerialConnected();
void rbmesh_lora_det(const char *mac, const char *node, const char *desc, int rssi, uint8_t type, bool wifi,
                     bool update);   /* rb_mesh.cpp */

#define MD_NVS      "md-bridge"
#define MD_BAUD     115200    /* the Heltec V3's serial module (mesh-detect README: serial.baud BAUD_115200) */
#define MD_PIN_A    6         /* RX: pad D5 (GPIO6) <- Heltec pin 20 (TX), as the Mesh Detect PCB wires it */
#define MD_PIN_B    5         /* TX: pad D4 (GPIO5) -> Heltec pin 19 (RX) */
#define MD_SWAP_MS  8000u     /* nothing heard on one wiring this long: the other */

static bc_out_t s_out;
static bc_in_t s_in;
static bool s_ready;
static bool s_lora;           /* send over LoRa */
static bool s_wifi;           /* Wi-Fi Remote ID */
static bool s_swapped;        /* RX on B, TX on A (a board wired the other way; found by itself) */
static bool s_heardUart;      /* a byte came on the current wiring */
static uint32_t s_wiringAt;
static char s_line[BC_TEXT_MAX + 64];
static int s_lineLen;
static uint16_t s_senseSeq;
static ul_node_t s_ul;         /* a Recon on the USB-C (usb_link_core.h) */
static uint32_t s_rxLines, s_rxBridge, s_rxBad, s_rxText, s_txLines, s_inDet, s_inDrone, s_inSense;

/* ------------------------------------------------------------------ the switches */
bool md_ble_rid(void) { return true; }
bool md_wifi_rid(void) { return s_wifi; }

static void load(void)
{
    Preferences p;
    p.begin(MD_NVS, true);
    s_lora = p.getBool("lora", false);
    s_wifi = p.getBool("wifi", false);
    uint32_t gap = p.getUInt("gap", BC_GAP_MS);
    p.end();
    bc_init(&s_out, gap);
    bc_in_init(&s_in);
}

static void saveBool(const char *k, bool v)
{
    Preferences p;
    p.begin(MD_NVS, false);
    p.putBool(k, v);
    p.end();
}

static void wiring(bool swapped)
{
    Serial1.end();
    s_swapped = swapped;
    Serial1.begin(MD_BAUD, SERIAL_8N1, swapped ? MD_PIN_B : MD_PIN_A, swapped ? MD_PIN_A : MD_PIN_B);
    s_heardUart = false;
    s_wiringAt = millis();
    s_lineLen = 0;
}

/* Every new mesh frame, to a Recon on the USB-C while it asks (mesh.h meshSetFrameTap): on USB alone. */
static void usbFrame(const uint8_t *frame, uint8_t len, int8_t rssi, uint8_t ch)
{
    if (!s_ul.on) return;
    uint8_t pkt[LINK_PKT_MAX];
    int n = ul_frame(pkt, frame, len, rssi, ch);
    if (n > 0 && rb_out_usb_packet(pkt, (size_t)n)) s_ul.frames++;
    else s_ul.dropped++;
}

static void begin(void)
{
    if (s_ready) return;
    load();
    meshSetFrameTap(usbFrame);
    Serial1.setRxBufferSize(1024);
    wiring(false);
    s_ready = true;
}

/* ------------------------------------------------------------------ helpers */
static bool hexId(const char *s, uint8_t out[3])
{
    for (int i = 0; i < 3; i++) {
        unsigned v;
        char b[3] = { s[2 * i], s[2 * i + 1], 0 };
        if (!isxdigit((unsigned char)b[0]) || !isxdigit((unsigned char)b[1]) || sscanf(b, "%2x", &v) != 1) return false;
        out[i] = (uint8_t)v;
    }
    return true;
}

static bool macBytes(const char *s, uint8_t out[6])
{
    unsigned m[6];
    if (sscanf(s, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) != 6) return false;
    for (int i = 0; i < 6; i++) out[i] = (uint8_t)m[i];
    return true;
}

static void idHex(char out[7], const uint8_t id[3]) { snprintf(out, 7, "%02X%02X%02X", id[0], id[1], id[2]); }

/* ------------------------------------------------------------------ out: this board's prints to LoRa */
/* A detection, this board's or the mesh's (rb_mesh.cpp printDetection). One a bridge put in from LoRa
 * cancels this board's own copy of it waiting to go in, and never goes back out. */
void md_on_det(const char *mac, const char *node, const char *desc, int rssi, uint8_t type, bool wifi, bool update)
{
    if (!s_ready) return;
    bc_det_t d;
    memset(&d, 0, sizeof d);
    if (!macBytes(mac, d.mac) || !hexId(node, d.node)) return;
    if (desc && bc_desc_from_lora(desc)) {
        uint8_t far[3];
        if (strlen(desc) >= 11 && hexId(desc + 5, far)) bc_in_seen_det(&s_in, far, d.mac);
        return;
    }
    d.rssi = (int8_t)rssi;
    d.type = type;
    d.flags = (uint8_t)((wifi ? BC_F_WIFI : 0) | (update ? 0 : BC_F_NEW));
    /* the mesh's own " [mesh XXXXXX]" tag says nothing the node does not */
    size_t n = desc ? strlen(desc) : 0;
    const char *tag = desc ? strstr(desc, " [mesh ") : nullptr;
    if (tag) n = (size_t)(tag - desc);
    if (n > BC_DESC_MAX) n = BC_DESC_MAX;
    if (n) memcpy(d.desc, desc, n);
    d.desc[n] = 0;
    bc_offer_det(&s_out, &d, millis());
}

/* A drone report, this board's or the mesh's (rid.cpp printBody). */
void md_on_drone(const uint8_t *body, int len)
{
    if (!s_ready) return;
    bc_drone_t d;
    uint8_t src = 0;
    if (!bc_drone_from_body(&d, &src, body, len)) return;
    if (src == BC_RID_SRC_LORA) {
        bc_in_seen_drone(&s_in, d.mac);
        return;
    }
    bc_offer_drone(&s_out, &d, millis());
}

/* A sensor's readings from the mesh (rb_mesh.cpp meshOnSense). */
void md_on_sense(const uint8_t *body, uint8_t len)
{
    if (!s_ready || len < SENSE_HDR) return;
    if (body[6] & BC_SENSE_LORA) {
        bc_in_seen_sense(&s_in, body);
        return;
    }
    bc_sense_t s;
    memset(&s, 0, sizeof s);
    memcpy(s.node, body, 3);
    s.seq = (uint16_t)(body[4] | (body[5] << 8));
    s.ev = body[6] & SENSE_EV;
    size_t n = len - SENSE_HDR;
    if (n > BC_SENSE_MAX) n = BC_SENSE_MAX;
    memcpy(s.text, body + SENSE_HDR, n);
    s.text[n] = 0;
    bc_offer_sense(&s_out, &s, millis());
}

/* ------------------------------------------------------------------ in: LoRa into this mesh */
static void sinkDet(void *, const bc_det_t *d)
{
    uint32_t now = millis();
    bc_heard_det(&s_out, d->node, d->mac, now);
    bc_in_det(&s_in, d, now, esp_random() % BC_IN_JITTER_MS);
}

static void sinkDrone(void *, const bc_drone_t *d)
{
    uint32_t now = millis();
    bc_heard_drone(&s_out, d->mac, now);
    bc_in_drone(&s_in, d, now, esp_random() % BC_IN_JITTER_MS);
}

static void sinkSense(void *, const bc_sense_t *s)
{
    uint32_t now = millis();
    bc_heard_sense(&s_out, s->node, now);
    bc_in_sense(&s_in, s, now, esp_random() % BC_IN_JITTER_MS);
}

static const bc_sink_t s_sink = { sinkDet, sinkDrone, sinkSense, nullptr };

/* A Meshtastic text that is no bridge line: to the phone as the Recon's sensors give one. */
static void plainText(const char *from, int fromLen, const char *text, int n)
{
    s_rxText++;
    if (!isSerialConnected() || !rbmesh_feed_on()) return;
    String o = "SENSOR {\"s\":\"uart\",\"from\":\"";
    for (int i = 0; i < fromLen; i++) {
        char c = from[i];
        if (c == '"' || c == '\\') o += '\\';
        if ((uint8_t)c >= 0x20) o += c;
    }
    o += "\",\"text\":\"";
    for (int i = 0; i < n; i++) {
        char c = text[i];
        if (c == '"' || c == '\\') o += '\\';
        if ((uint8_t)c >= 0x20) o += c;
    }
    o += "\"}";
    Serial.println(o);
}

static void lineIn(const char *s, int n)
{
    while (n && (s[n - 1] == '\r' || s[n - 1] == ' ')) n--;
    if (!n) return;
    s_rxLines++;
    int fl = 0, at = 0;
    const char *text = s;
    int tn = n;
    bool named = gu_mesh_split(s, n, &fl, &at);
    if (named) {
        text = s + at;
        tn = n - at;
    }
    int r = bc_parse(text, (size_t)tn, &s_sink);
    if (r > 0) s_rxBridge++;
    else if (r < 0) s_rxBad++;
    else plainText(named ? s : "", named ? fl : 0, text, tn);
}

static void injectDet(const bc_det_t *d)
{
    char mac[18], node[7], desc[BC_DESC_MAX + 16];
    snprintf(mac, sizeof mac, "%02X:%02X:%02X:%02X:%02X:%02X", d->mac[0], d->mac[1], d->mac[2], d->mac[3], d->mac[4],
             d->mac[5]);
    idHex(node, d->node);
    bc_lora_desc(desc, sizeof desc, d->node, d->desc);
    rbmesh_lora_det(mac, node, desc, d->rssi, d->type, d->flags & BC_F_WIFI, !(d->flags & BC_F_NEW));
    s_inDet++;
}

static void injectDrone(const bc_drone_t *d)
{
    uint8_t body[RID_BODY_LEN];
    static_assert(RID_BODY_LEN == BC_RID_BODY, "the drone body's layout");
    bc_drone_to_body(body, d);
    meshSendDrone(body, sizeof body);
    ridFromMesh(body, sizeof body);   /* printed here too: the phone, the dash */
    s_inDrone++;
}

static void injectSense(const bc_sense_t *s)
{
    uint8_t body[SENSE_HDR + SENSE_TEXT_MAX];
    size_t n = sense_pack(body, sizeof body, s->node, s->seq, (uint8_t)((s->ev ? SENSE_EV : 0) | BC_SENSE_LORA), s->text,
                          strlen(s->text));
    if (!n) return;
    meshSendSense(body, (uint8_t)n);
    s_inSense++;
    if (!isSerialConnected() || !rbmesh_feed_on()) return;
    char line[SENSE_LINE_MAX];
    if (sense_line(line, sizeof line, body, n) > 0) Serial.println(line);
}

/* ------------------------------------------------------------------ the loop's pass */
void md_tick(void)
{
    begin();
    uint32_t now = millis();
    /* a Recon on the USB-C: its HELLO, while it asks and the cable is in */
    if (ul_node_tick(&s_ul, rb_out.usb(), now)) {
        uint8_t id[3], pkt[LINK_PKT_MAX];
        meshSelfId(id);
        int n = ul_hello(pkt, id, s_ul.frames, "meshdetect");
        rb_out_usb_packet(pkt, (size_t)n);
    }
    /* the Grove pins: either wiring, until one gives lines */
    for (int k = 0; k < 256 && Serial1.available(); k++) {
        int c = Serial1.read();
        if (c < 0) break;
        s_heardUart = true;
        if (c == '\n') {
            s_line[s_lineLen] = 0;
            lineIn(s_line, s_lineLen);
            s_lineLen = 0;
        } else if (s_lineLen < (int)sizeof s_line - 1) {
            s_line[s_lineLen++] = (char)c;
        } else {
            s_lineLen = 0;   /* longer than any Meshtastic text: dropped */
        }
    }
    if (!s_heardUart && now - s_wiringAt > MD_SWAP_MS) wiring(!s_swapped);
    /* LoRa into this mesh: one a pass, each after its wait */
    bc_in_item_t it;
    int k = bc_in_next(&s_in, &it, now);
    if (k == 1) injectDet(&it.r.det);
    else if (k == 2) injectDrone(&it.r.drone);
    else if (k == 3) injectSense(&it.r.sense);
    /* this mesh over LoRa: one message a gap */
    if (s_lora && s_heardUart) {
        char out[BC_TEXT_MAX + 1];
        int n = bc_next(&s_out, out, sizeof out, now);
        if (n > 0) {
            Serial1.write((const uint8_t *)out, (size_t)n);
            Serial1.write('\n');
            s_txLines++;
        }
    }
}

/* ------------------------------------------------------------------ console */
static void status(void)
{
    Serial.printf("MDETECT {\"lora\":%d,\"wifi\":%d,\"ble\":1,\"gap\":%lu,\"uart\":%d,\"swapped\":%d,"
                  "\"rx\":%lu,\"rxb\":%lu,\"rxbad\":%lu,\"rxtext\":%lu,\"tx\":%lu,\"wait\":%d,"
                  "\"offered\":%lu,\"echo\":%lu,\"again\":%lu,\"dropped\":%lu,\"records\":%lu,"
                  "\"in\":%lu,\"indet\":%lu,\"indrone\":%lu,\"insense\":%lu,\"cancelled\":%lu,\"stale\":%lu,\"full\":%lu,\"inwait\":%d}\n",
                  s_lora ? 1 : 0, s_wifi ? 1 : 0, (unsigned long)s_out.gap, s_heardUart ? 1 : 0, s_swapped ? 1 : 0,
                  (unsigned long)s_rxLines, (unsigned long)s_rxBridge, (unsigned long)s_rxBad, (unsigned long)s_rxText,
                  (unsigned long)s_txLines, bc_waiting(&s_out), (unsigned long)s_out.nOffered, (unsigned long)s_out.nEcho,
                  (unsigned long)s_out.nAgain, (unsigned long)s_out.nDropped, (unsigned long)s_out.nRecords,
                  (unsigned long)s_in.nIn, (unsigned long)s_inDet, (unsigned long)s_inDrone, (unsigned long)s_inSense,
                  (unsigned long)s_in.nCancelled, (unsigned long)s_in.nStale, (unsigned long)s_in.nFull, bc_in_waiting(&s_in));
}

bool md_console(const String &verb, const String &rest)
{
    if (verb == "usblink") {          /* the Recon's ask (no answer: it comes every 3 s), or the state */
        String r = rest;
        r.trim();
        if (r == "recon") {
            ul_node_ask(&s_ul, millis());
        } else {
            Serial.printf("USBLINK {\"role\":\"node\",\"on\":%d,\"usb\":%d,\"frames\":%lu,\"dropped\":%lu,\"asks\":%lu}\n",
                          s_ul.on ? 1 : 0, rb_out.usb() ? 1 : 0, (unsigned long)s_ul.frames, (unsigned long)s_ul.dropped,
                          (unsigned long)s_ul.asks);
        }
        return true;
    }
    if (verb != "mdetect") return false;
    begin();
    String a = rest, b;
    a.trim();
    int sp = a.indexOf(' ');
    if (sp > 0) {
        b = a.substring(sp + 1);
        a = a.substring(0, sp);
        b.trim();
    }
    if (!a.length()) {
        status();
        return true;
    }
    if ((a == "lora" || a == "wifi") && (b == "on" || b == "off")) {
        bool on = b == "on";
        (a == "lora" ? s_lora : s_wifi) = on;
        saveBool(a.c_str(), on);
        Serial.printf("OK mdetect %s %s\n", a.c_str(), on ? "on" : "off");
        return true;
    }
    if (a == "gap" && b.length()) {
        long s = b.toInt();
        if (s < (long)(BC_GAP_MIN_MS / 1000) || s > 3600) {
            Serial.println("ERR mdetect gap: 5 to 3600 seconds");
            return true;
        }
        bc_set_gap(&s_out, (uint32_t)s * 1000u);
        Preferences p;
        p.begin(MD_NVS, false);
        p.putUInt("gap", s_out.gap);
        p.end();
        Serial.printf("OK mdetect gap %ld\n", s);
        return true;
    }
    if (a == "swap") {
        wiring(!s_swapped);
        Serial.printf("OK mdetect swap (RX on GPIO%d)\n", s_swapped ? MD_PIN_B : MD_PIN_A);
        return true;
    }
    Serial.println("ERR usage: mdetect [lora on|off] [wifi on|off] [gap <s>] [swap]");
    return true;
}

#endif  // BOARD_OUISPY_XIAO && RB_MESH_BRIDGE
