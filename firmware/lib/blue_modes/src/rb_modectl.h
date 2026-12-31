/*
 * rb_modectl.h - each Unified Blue mode's settings and controls, for the
 * Recon's own screen (app_blue.cpp), the console verbs (mode_ctl.cpp in
 * recon_shell: USB, the Bluetooth console, the phone app) and the mesh.
 * They replace the modes' web pages: on the Recon no mode brings up an AP or
 * a web server unless `webui 1` is set.
 *
 * Every function is implemented in its mode's wrapper (mode_*.cpp, next to
 * the mode's own globals) and declared weak where it is used, so an image
 * without that mode links. Call them from the shell loop only. A mode's
 * functions answer "not running" (false / -1 / 0) when that mode is not the
 * one running.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* The modes' own web UIs (APs and web servers): off unless `webui 1`
 * (NVS recon-blue/webui). Read at mode start. */
bool rb_webui_on(void);
void rb_set_webui(bool on);

/* ------------------------------------------------------------- FOXHUNT */
struct RbFoxNear {
    char mac[18];       /* "AA:BB:CC:DD:EE:FF" */
    int8_t rssi;
    uint32_t ago_ms;    /* since last heard */
    char name[20];      /* advertised name, "" if none */
};
bool fox_running(void);
void fox_target(char out[18]);                 /* "" = no target (and in a probe hunt: it has no MAC) */
bool fox_set_target(const char *mac);          /* "" or "-" clears (a probe hunt too); false = not a MAC */
int fox_signal(uint32_t *ago_ms);              /* last RSSI of the target, 0 = never heard */
bool fox_tracking(void);                       /* heard in the last 5 s */
bool fox_feed(const char *mac, int rssi);      /* the target heard on Wi-Fi or 802.15.4 (the Recon's C5, the OUI SPY's own 2.4 GHz): as an advert; false: not the target's */
/* A probe hunt (`fox target probe`, recon_shell fox_probe.h): the device that sends Wi-Fi probe
 * requests for one network, by the name it asks for, whatever address it uses. In place of a MAC
 * target: setting either ends the other, and it is kept in NVS as the MAC target is. */
size_t fox_probe(uint8_t out[32]);             /* the name hunted (1-32 bytes, into out unless NULL); 0 none */
bool fox_set_probe(const uint8_t *ssid, size_t n);   /* a new probe hunt; false: not running, or n not 1-32 */
bool fox_probe_feed(int rssi);                 /* a probe request for it (fox_probe.cpp): as an advert; false: no probe hunt */
/* Devices heard in the last `within_ms`, strongest first. */
int fox_nearby(RbFoxNear *out, int max, uint32_t within_ms);
bool fox_buzzer(void);
void fox_set_buzzer(bool on);
bool fox_led(void);
void fox_set_led(bool on);

/* ------------------------------------------------------------ FLOCK-YOU */
/* Its OUI prefixes: each can be switched off (saved in NVS, kept across
 * reboots and mode switches); hits = matches since boot. */
int flock_oui_count(void);
bool flock_oui_get(int i, char out[9], bool *on, uint32_t *hits);
int flock_oui_set(const char *prefix, bool on);     /* "aa:bb:cc" | "aabbcc" | "all"; -1 not listed */
struct RbFlockHit {
    char mac[18];
    char method[24];
    char ssid[33];
    uint8_t tier;
    int8_t rssi;
    uint16_t count;
    uint32_t ago_ms;
};
int flock_hit_count(void);                          /* this session's catches, 0 when not running */
bool flock_hit(int i, RbFlockHit *out);

/* ------------------------------------------------------------ DETECTOR */
struct RbDetDev {
    char mac[18];
    int rssi;
    uint32_t ago_ms;
    char alias[33];
    char filter[48];    /* what matched (the filter's description) */
};
bool det_running(void);
int det_filter_count(void);
/* Presets by name (rb_hooks.h rb_det_preset applies): installed 1 / 0, -1
 * not running, -2 unknown. A preset is on while one of its own signatures
 * (one no other preset has) is in the list. A Recon's first run turns every
 * preset but vehicles on (once: NVS ouispy/rbdef); a list from older presets is
 * brought up to their revision once (NVS ouispy/rbrev). A change to the list
 * returns -4 and is not made when the scan would not stop for it (a report
 * still being handed over: try again). */
int det_preset_state(const char *name);
int det_preset_remove(const char *name);       /* filters removed, <0 as above */
const char *det_preset_name(int i);            /* NULL past the last */
int det_preset_all(bool on);                   /* every preset on / off at once: filters added / removed */
/* Filters that are no preset's (from the app's Filters screen, the mesh, the
 * console), and taking them out: -1 not running. */
int det_other_filters(void);
int det_clear_others(void);
/* The Detector's own beeps on a hit (its web page's buzzer setting, NVS
 * ouispy/buzzerEnabled); the Recon's BUZZER mutes them as well. */
bool det_beep(void);
void det_set_beep(bool on);
bool det_beep_pref(void);          /* the Detector's beep as saved, running or not */
void det_set_beep_pref(bool on);   /* set with the board's buzzer (rbmesh_set_buzzer) */
int det_device_count(void);
int det_device(int i, RbDetDev *out);          /* newest first; 0 past the end */
int det_alias(const char *mac, const char *alias);    /* "" clears; 1 done, 0 not running or no MAC,
                                                        -1 a new name with the list full (32) */
bool det_clear_devices(void);                  /* false: not running, or the scan would not stop */
bool det_clear_filters(void);
/* The BLE session log (the detector's CMD: protocol): live count, previous
 * session on flash. */
void det_session(int *live, bool *prev, uint32_t *prev_bytes);
void det_clear_live(void);
void det_clear_prev(void);

/* --------------------------------------------- PCAP and BLE SNIFF capture */
struct RbCapStatus {
    const char *state;     /* "idle" "recording" "paused" "stopped" */
    uint32_t total;        /* frames / adverts since start */
    uint32_t pps;
    uint32_t dropped;
    uint32_t bytes;        /* the session pcap so far */
    uint32_t bytes2;       /* PCAP: the 802.15.4 session pcap; SNIFF: 0 */
    uint32_t cap;          /* the session buffer's size */
    int chan;              /* PCAP: channel now (0 = hopping between) */
};
/* which: 0 = PCAP, 1 = BLE SNIFF */
bool cap_running(int which);
bool cap_status(int which, RbCapStatus *st);
/* "record" "pause" "resume" "stop" "clear" (the live table); false = not
 * allowed from this state (same rules as the web page). "discard" (`capdel *`,
 * no web page has it): the stopped session goes, back to idle; false unless it
 * is stopped with no download of it running. */
bool cap_session(int which, const char *op);
/* Settings as text: PCAP keys mode (lock|hop) chan hopmask dwell ftmask
 * bssids ouis; SNIFF keys window interval ftmask. "reset" = defaults.
 * set returns false for an unknown key or a bad value. */
bool cap_set(int which, const char *key, const char *value);
int cap_get(int which, char *out, size_t n);   /* the settings as one JSON object */
/* The session pcap (part 0) or PCAP's 802.15.4 pcap (part 1): its size and a
 * read; only while stopped (0 otherwise). */
uint32_t cap_size(int which, int part);
size_t cap_read(int which, int part, uint32_t off, uint8_t *buf, size_t n);

/* The same, per mode (mode_pcap.cpp, mode_blesniff.cpp); cap_* above
 * dispatches to these (mode_ctl.cpp). */
bool pcapctl_running(void);
bool pcapctl_status(RbCapStatus *st);
bool pcapctl_session(const char *op);
bool pcapctl_set(const char *key, const char *value);
int pcapctl_get(char *out, size_t n);
uint32_t pcapctl_size(int part);
size_t pcapctl_read(int part, uint32_t off, uint8_t *buf, size_t n);
bool snfctl_running(void);
bool snfctl_status(RbCapStatus *st);
bool snfctl_session(const char *op);
bool snfctl_set(const char *key, const char *value);
int snfctl_get(char *out, size_t n);
uint32_t snfctl_size(int part);
size_t snfctl_read(int part, uint32_t off, uint8_t *buf, size_t n);
