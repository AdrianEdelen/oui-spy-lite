/*
 * rb_mesh.h - the Recon as an OUI-SPY Mesh node (rb_mesh.cpp).
 *
 * Whatever Unified Blue mode runs, the Recon joins the same ESP-NOW mesh as
 * an ouispy-detector node (wire-identical: mesh.cpp, mesh_ota.cpp and
 * rid.cpp are vendored from ~/ouispy-detector/src), and prints the same USB
 * serial feed (detection JSON, TLM, RST/ACK/CMD, RID, POS) so the home
 * dashboard or a Tab5 can sit on its USB. See ../../../MESH.md.
 */
#pragma once

#include <Arduino.h>

/* setup(), after the mode started (it may have set up WiFi its own way). */
void rbmesh_begin(const char *modeId);
/* The running mode changed in place (a live switch): the TLM's app follows. */
void rbmesh_set_mode(const char *modeId);
/* Every shell loop pass, after the mode's loop. */
void rbmesh_tick(void);
/* The MAP moves (shell_hurrying): the mesh's frames go out one a pass, with no wait for the one on the
 * air (up to 25 ms each, the map standing still meanwhile). */
void rbmesh_hurry(bool on);

/* A drone line from the C5 (sky-spy-c5, 5 GHz) for the Remote ID table. */
void rbmesh_c5_drone(const char *text, int len);
/* The DRONEX line the C5 sends just before a drone line (link_proto.h link_dronex_t): that
 * drone's own Location and System messages, used by the next rbmesh_c5_drone of the same address. */
void rbmesh_c5_dronex(const uint8_t *p, int len);
/* A Bluetooth advert with Remote ID for the Remote ID table, any mode (rb_hooks.h; rb_scan.cpp
 * hands the C5's to it on the NimBLE host task). */
int rb_rid_ble(const uint8_t *adv, int len, const uint8_t mac[6], int8_t rssi, uint8_t to[6]);

/* The map's tile download (map_tiles.cpp) borrows the radio for a few
 * seconds: the mesh goes quiet (no sends, no channel heal) while the STA
 * joins the router, whatever channel that is on, and goes back to its
 * channel on return. Refused while a mode owns the radio (a promiscuous
 * capture, PCAP) or has a phone on its AP (an AP with no one on it follows
 * the STA for the burst). Shell loop only (both act at once). */
bool rbmesh_console_line(const char *line);   /* run a console verb (as the phone would) */
/* Where the console line being run came from, for a verb that answers the asker alone
 * (`wd since`): USB, the Bluetooth console, or the Recon itself (rbmesh_console_line). */
enum : uint8_t { RBM_SRC_LOCAL = 0, RBM_SRC_USB = 1, RBM_SRC_BLE = 2 };
uint8_t rbmesh_console_src(void);
bool rbmesh_radio_borrow(void);
void rbmesh_radio_return(void);
/* The same for the sound key (skey_link.cpp). One borrower at a time: a burst is refused while the
 * sound key has the radio, the sound key while a burst has it, and each return ends its own lend
 * only. rbmesh_radio_lent: on loan to either. */
bool rbmesh_radio_borrow_key(void);
void rbmesh_radio_return_key(void);
bool rbmesh_radio_lent(void);

/* -------------------------------------------------- state for the UI */
enum RbMeshState : uint8_t {
    RBM_OFF,          /* mesh disabled in the settings */
    RBM_PAUSED,       /* enabled, but the running mode owns the radio (PCAP) */
    RBM_STARTING,     /* waiting for WiFi to come up */
    RBM_UP,
    RBM_FAILED,       /* ESP-NOW would not start */
    RBM_NOKEY,        /* enabled, but no fleet key: the mesh never runs in the clear */
};
RbMeshState rbmesh_state(void);
const char *rbmesh_state_word(void);   /* the state for a screen: "no key" for RBM_NOKEY, else rbmesh_state_text() */
const char *rbmesh_state_text(void);

/* Settings (persisted). Enable, role and channel take effect after a
 * reboot; the key and alias at once. */
bool rbmesh_enabled(void);
bool rbmesh_home(void);
uint8_t rbmesh_channel(void);
void rbmesh_set_config(bool enabled, bool home, uint8_t channel);   /* saved, apply = reboot */
bool rbmesh_key_set(void);
bool rbmesh_set_key(const char *key);   /* 8-63 chars, no spaces; "" clears. false = refused */
/* A fleet's key and channel at once (the sound key's taker, skey_link.cpp): the mesh on, on channel
 * (1-11; else the one set), the role kept, all saved, and the mesh up on it now: no restart. false =
 * the key refused (8-63 chars, no spaces). */
bool rbmesh_join(const char *key, uint8_t channel);
void rbmesh_key_fp(char out[9]);        /* "A1B2C3D4", "00000000" without a key */
bool rbmesh_key_weak(void);             /* a key set that is easy to guess (fleet_key.h): a made one is not */
String rbmesh_alias(void);
bool rbmesh_set_alias(const String &alias);   /* 0-32 printable ASCII, no " or \ */
/* USB feed (detection / TLM lines): always, or only while the mesh is on. */
bool rbmesh_feed_always(void);
void rbmesh_set_feed_always(bool on);
bool rbmesh_feed_on(void);
/* TRACK lines (a radar's people, fast) printed for the apps since boot, and those left out while the
 * phone's link was backed up: the `tracker` line's rates. */
void rbmesh_track_lines(uint32_t *lines, uint32_t *skipped);

void rbmesh_self_id(char out[7]);

/* STATUS packet layout (the detector's STATUS_FMT 1): 52 bytes, 56 with the
 * key fingerprint, then neighbours and the alias. */
#define STATUS_FMT 1
#define STATUS_LEN_BASE 52
#define STATUS_LEN 56
const char *rbmesh_rate(void);

/* Live counters for the status pages. */
struct RbMeshStats {
    uint8_t peers;
    int8_t lrssi;
    bool enc, heal;
    uint32_t rx, tx, txFail;
    uint32_t detSent, detAcked, detLost;
    uint8_t detPending;
    uint8_t parkPct;
    uint32_t localDet, meshDet, drones;
};
void rbmesh_stats(RbMeshStats &s);

/* Roster: up to max nodes, id hex + role ("home"/"remote"/"?") + seconds. */
struct RbMeshPeer { char id[7]; char role[8]; uint16_t last; int8_t rssi; };
int rbmesh_peers(RbMeshPeer *out, int max);

/* Home actions from the UI (fleet-wide). false = mesh busy or down. */
bool rbmesh_fleet_status(void);
bool rbmesh_fleet_audio(bool buzzer, bool led);
bool rbmesh_fleet_identify(void);
/* One node (id hex): false = mesh busy or down. LOCATE mode 0 stop, 1 once,
 * 2 until stopped. ALIAS takes text, "" clears. */
enum RbNodeOp : uint8_t { RBN_STATUS, RBN_IDENTIFY, RBN_LOCATE, RBN_MUTE, RBN_UNMUTE, RBN_REBOOT, RBN_ALIAS };
bool rbmesh_node_cmd(const char *id, RbNodeOp op, int arg, const char *text);
uint16_t rbmesh_last_cmd(void);          /* cmdId of the last UI command */
uint8_t rbmesh_ack_count(uint16_t id);

/* The Recon's own audio settings. The buzzer: the BUZZER switch (rb_buzz.h, NVS "ouispy-bz"), live at once
 * for every sound of the piezo, the shell's and every mode's; set, it is saved (false: the save failed, and
 * it holds until a restart), the Detector's own beep goes with it, and the board's status line goes out. */
bool rbmesh_buzzer_on(void);
bool rbmesh_set_buzzer(bool on);
bool rbmesh_led_on(void);
bool rbmesh_set_led(bool on);   /* every light (rb_led.h); false: not saved, holds until a restart */

/* The last mesh event worth showing ("DET 1A2B3C OUI aa:bb..."), and when. */
const char *rbmesh_last_event(uint32_t &ms);
