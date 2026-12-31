/**
 * apps.h - the app registry: the one place that lists the modules.
 *
 * Adding an app: write app_<name>.cpp defining `const App k_app_<name>`,
 * then add an X(...) line to APP_LIST below. The launcher, navigation and
 * event dispatch pick it up from APP_LIST alone.
 *
 * OUI-SPY Recon Blue: the second tile is Unified Blue (app_blue.cpp). The
 * unified image lists every mode there; a single-firmware image names its
 * one mode on the tile.
 */
#pragma once

#include "shell.h"
#include "rb_config.h"

#if RB_MODE_TOTAL > 1
#define RB_TILE_T "BLUE"
#define RB_TILE_D "Unified Blue: pick a mode, it runs in the background"
#elif RB_MODE_DETECTOR
#define RB_TILE_T "DETECTOR"
#define RB_TILE_D "BLE alert tool for specific devices"
#elif RB_MODE_FOXHUNTER
#define RB_TILE_T "FOXHUNT"
#define RB_TILE_D "RSSI proximity tracker"
#elif RB_MODE_FLOCKYOU
#define RB_TILE_T "FLOCK"
#define RB_TILE_D "Flock-You: Flock camera detector"
#elif RB_MODE_PCAP
#define RB_TILE_T "PCAP"
#define RB_TILE_D "Passive WiFi capture (Wireshark-ready)"
#elif RB_MODE_SKYSPY
#define RB_TILE_T "SKY SPY"
#define RB_TILE_D "Drone Remote ID monitor"
#elif RB_MODE_BLESNIFF
#define RB_TILE_T "BLESNIFF"
#define RB_TILE_D "Passive BLE advert capture"
#elif RB_MODE_AXEOFF
#define RB_TILE_T "AXEOFF"
#define RB_TILE_D "Headless Axon detector"
#elif RB_MODE_MESHNODE
#define RB_TILE_T "NODE"
#define RB_TILE_D "Mesh relay / home node, no scanning"
#endif

/* DOOM (app_doom.cpp) only in a build that asks for it: RB_DOOM, env recon_doom (its license: lib/doom/README.md) */
#if defined(RB_DOOM) && RB_DOOM
#define APP_LIST_DOOM(X) \
    X(doom, "DOOM", "The game, off the card: tilt to turn and walk, USR1 opens, USR2 shoots, a swipe changes the weapon")
#else
#define APP_LIST_DOOM(X)
#endif

/* Wolfenstein 3D (app_doom.cpp plays it as well): RB_WOLF, which goes with RB_DOOM, env recon_games */
#if defined(RB_WOLF) && RB_WOLF
#define APP_LIST_WOLF(X) \
    X(wolf, "WOLFENSTEIN 3D", "The game, off the card: held and worked as DOOM is")
#else
#define APP_LIST_WOLF(X)
#endif

/* Quake 2's free demo (app_doom.cpp again): RB_QUAKE, with RB_DOOM, env recon_games */
#if defined(RB_QUAKE) && RB_QUAKE
#define APP_LIST_QUAKE(X) \
    X(quake, "QUAKE 2", "The free demo, off the card: held and worked as DOOM is")
#else
#define APP_LIST_QUAKE(X)
#endif

#define APP_LIST(X) \
    X(live, "LIVE", "Everything at a glance: alerts, drones, devices, nodes, capture") \
    X(video, "FPV", "C5VRX video: live picture, channel map, hop scan") \
    X(blue, RB_TILE_T, RB_TILE_D) \
    X(capture, "PCAP", "Every radio at once to one pcapng: Wi-Fi 2.4 / 5, 802.15.4, BLE") \
    X(dash, "DASH", "Mesh dashboard: alerts, devices, fleet, drones, radar") \
    X(mesh, "MESH", "OUI-SPY Mesh: status, setup, fleet key, nodes") \
    X(settings, "SETTINGS", "Display, sound, device, reset") \
    X(about, "ABOUT", "Versions and wiring") \
    X(wardrive, "WARDRIVE", "Every device found: list, sort, filter, search, map") \
    X(sensors, "SENSORS", "Grove port units: found by themselves, read live") \
    X(sdr, "SDR", "ESP-SDR on the C5: spectrum, waterfall and marks (FPV, cell, Wi-Fi, BLE), 2095-2715 and 4730-6000 MHz") \
    X(ai, "MCP", "MCP: what an AI client read and did on the Recon") \
    X(offensive, "OFFENSIVE", "Offensive modules (none yet): its tile shows once SETTINGS > CODE unlocks it") \
    X(mic, "ROTOR MIC", "The display board's microphone listening for rotors: the sound around the Recon as a waveform and a waterfall, a drone's hum marked") \
    X(siggen, "SIGGEN", "The C5 as a test signal generator for a Faraday cage: carriers and test packets on the Wi-Fi and Bluetooth channels") \
    X(talk, "TALK", "Push to talk: hold the button and speak, the Recons in range hear it on their buzzer") \
    X(presence, "PRESENCE", "The mesh's radar sensors on their own: someone there, heart rate, breathing, how far, the light, each person in its cone") \
    X(skey, "SOUND KEY", "The fleet key given to, or taken from, the board held next to this one, by its beep and the radio (MESH > SECURITY; no tile)") \
    X(flashlight, "FLASHLIGHT", "The back light as a flashlight, white or red, from its dimmest to its brightest") \
    X(freedriver, "FREEDRIVER", "Open networks around: which reach the internet, which are captive portals, which go nowhere (the C5 checks them, CHECK on)") \
    APP_LIST_DOOM(X) \
    APP_LIST_WOLF(X) \
    APP_LIST_QUAKE(X) \
    X(cell, "CELL", "Receive-only LTE FDD cell search on C5: frequency, physical cell ID and sync quality") \
    X(cardputer, "CARDPUTER", "Connected Cardputer USB and Grove devices")

#define APP_DECLARE(name, title, desc) extern const App k_app_##name;
APP_LIST(APP_DECLARE)

/* Launcher tiles in registry order. */
#define APP_INDEX(name, title, desc) APP_IDX_##name,
enum { APP_LIST(APP_INDEX) APP_COUNT };
#define APP_ENTRY(name, title, desc) { title, desc },
static const struct {
    const char *title;
    const char *desc;
} k_app_meta[APP_COUNT] = {
    APP_LIST(APP_ENTRY)
};
#define APP_REF(name, title, desc) &k_app_##name,
static const App *const k_apps[APP_COUNT] = {
    APP_LIST(APP_REF)
};
