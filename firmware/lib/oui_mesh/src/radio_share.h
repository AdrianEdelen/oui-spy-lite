#pragma once
// radio_share.h - who has the S3's radio, the mesh or a capture (rb_mesh.cpp's arbiter): plain
// functions, nothing from Arduino, so the host tests check them (test/host/radio_share_test.cpp).
//
// ESP-NOW hears and sends only on the mesh's channel. A capture (a mode's own: Flock-You, AXEOFF,
// Sky Spy, PCAP; or the OUI SPY's own sniffing, hl_sniff.cpp: the wardriver, the capture,
// FOXHUNTER looking for a target) asks for its channels through rb_wifi_set_channel. While one
// holds promiscuous mode, the mesh has its channel whenever the capture's hop lands there, plus a
// visit of RS_VISIT_MS every RS_EVERY_MS, held while it has urgent work (RS_URGENT_CAP_MS at most,
// longer while TALK talks or listens), and the capture's channel comes back when the visit ends.
//
// With no capture the radio is the mesh's: on its channel for good. That is promiscuous mode off,
// and also promiscuous mode held by the mesh's own signal tap (mesh.cpp rssiTapTick: it notes how
// loud each node's ESP-NOW frames are, on the mesh's channel). Until 2026-11-29 the arbiter took
// the tap for a capture: the tap is on on every board that runs no capture (the Recon's S3 always,
// its Wi-Fi scanning is on the C5), so the radio went back, for a second at a time, to the channel
// it had before the mesh started (1, the driver's, from boot) or to the last hop of a capture long
// stopped, and heard the mesh only on its visits and while it had something of its own to send.
// The fleet's texts waited for those visits: seconds late, now and then never.
#include <stdbool.h>
#include <stdint.h>

#define RS_EVERY_MS      1000u    // a capture's board visits the mesh's channel this long after its last visit
#define RS_VISIT_MS      180u     // and stays this long
#define RS_URGENT_CAP_MS 10000u   // or while it has urgent work, this long at most (TALK: as long as it talks)

typedef struct {
    uint8_t modeCh;       // the channel the capture asked for last (the mesh's own with no capture)
    bool visiting;        // a capture runs and the radio is on the mesh's channel for a visit
    uint32_t visitAt;     // the visit began
    uint32_t nextVisit;   // the next visit begins (the capture's channel until then)
} rs_state_t;

// What a pass does with the radio.
enum { RS_KEEP = 0, RS_TO_MESH = 1, RS_TO_MODE = 2 };

// One loop pass. capture: a capture holds promiscuous mode (not the mesh's tap); parked: the radio
// is on the mesh's channel as the mesh knows it (meshParkChannel); urgent: the mesh has urgent work
// (meshUrgent); talking: TALK talks or listens. RS_TO_MESH: the radio to the mesh's channel;
// RS_TO_MODE: to s->modeCh (the mesh's channel too when the capture asked for it).
static inline int rs_tick(rs_state_t *s, bool capture, bool parked, uint8_t meshCh, bool urgent, bool talking,
                          uint32_t now)
{
    if (!capture) {
        // the mesh's radio. A capture that stopped may have left it on its last hop: back. Its
        // channel is forgotten; a capture that starts asks for one (rb_wifi_set_channel).
        s->visiting = false;
        s->modeCh = meshCh;
        return parked ? RS_KEEP : RS_TO_MESH;
    }
    if (s->visiting) {
        bool hold = urgent && (now - s->visitAt < RS_URGENT_CAP_MS || talking);
        if (now - s->visitAt < RS_VISIT_MS || hold) return RS_KEEP;
        s->visiting = false;
        s->nextVisit = now + RS_EVERY_MS;
        return RS_TO_MODE;
    }
    if (s->modeCh == meshCh) return RS_KEEP;   // the capture is on our channel
    if ((int32_t)(now - s->nextVisit) >= 0 || urgent) {
        s->visiting = true;
        s->visitAt = now;
        return RS_TO_MESH;
    }
    return RS_KEEP;
}

// A capture asks for channel ch (rb_wifi_set_channel). True: set it now; false: it is kept for
// the end of the visit under way.
static inline bool rs_mode_channel(rs_state_t *s, uint8_t ch)
{
    s->modeCh = ch;
    return !s->visiting;
}
