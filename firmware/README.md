# OUI SPY RECON BLUE

OUI-SPY Unified Blue on the OUI SPY RECON board's display (Seeed XIAO 1.47"
Touch Display, XIAO ESP32-S3 Plus). The display shell from `c5vrx/xiao147`
(launcher, touch, buttons, buzzer, the C5VRX video link) runs as before, and
the Unified Blue modes run alongside it as apps.

| Folder | Image |
|---|---|
| `unified/` | Every mode. The BLUE tile lists them; tap one twice to start it (tap the running one twice to stop it). USR1 moves, USR2 starts. |
| `detector/` | Detector only (BLE alert tool for specific devices) |
| `foxhunter/` | Foxhunter only (RSSI proximity tracker) |
| `flock-you/` | Flock-You only (promiscuous WiFi + BLE Flock camera detector) |
| `pcap/` | PCAP only (passive WiFi capture, Wireshark-ready) |
| `sky-spy/` | Sky Spy only (drone Remote ID, 2.4 GHz WiFi + BLE) |
| `ble-sniff/` | BLE Sniff only (passive BLE advertising capture) |
| `axeoff/` | AXEOFF only (headless Axon detector) |
| `mesh-node/` | Mesh Node only: an OUI-SPY Mesh relay / home node, no scanning |
| `sky-spy-c5/` | **For the C5**, not the display: 5 GHz drone Remote ID, reported to the display over the link |

All of them build from the same sources: `src/main.cpp`, `lib/recon_shell/`
(the display shell and its apps), `lib/blue_modes/` (the Unified Blue
modes) and `lib/oui_mesh/` (the OUI-SPY Mesh node). A folder's `platformio.ini` only picks the modes
(`-DRB_ALL_MODES` or one `-DRB_MODE_<NAME>=1`, see `rb_config.h`).

```
cd unified        # or any mode folder
pio run           # build
pio run -t upload # flash, USB-C into the display
```

## How it runs

- The selected mode is the shell's background service: its loop runs on
  every shell pass, whichever app is on screen. Its AP, web UI and USB
  serial output are the same as on a bare XIAO.
- FPV keeps working while a mode runs: the video comes from the C5 over
  the UART link, not from the S3's radio.
- Switching modes reboots into the new one, as on the bare XIAO: the modes'
  `stop()` hooks don't release what `setup()` acquired, so a live switch
  would leak radios and web servers. The choice is kept in NVS
  `recon-blue` / `mode`.
- Hold USR2 while powering up to boot without starting a mode.

## OUI-SPY Mesh

Every image is also an OUI-SPY Mesh node, whichever mode runs: it joins
the `ouispy-detector` fleet's ESP-NOW mesh, reports its detections and
drones there, and prints the same USB feed (detections, TLM, RST/ACK, RID),
so the home dashboard or a Tab5 works on its USB. Set it up on the MESH
tile. The DASH tile makes the Recon a dashboard for the mesh itself, like
the Tab5, with no Pi or Wi-Fi needed. The OUI-SPY phone app connects over
USB or Bluetooth: the console is also a paired, encrypted Bluetooth LE
service, and it takes the app's FPV, mode, feed and filter commands.
**[MESH.md](MESH.md)** has the contract, what each mode sends, how the radio
is shared, the phone app's link, and what doesn't fit (PCAP pauses the
mesh).

## The screens

| Tile | Pages |
|---|---|
| FPV | C5VRX video (unchanged) |
| BLUE | The Unified Blue modes: pick one, it runs in the background |
| DASH | The mesh dashboard: OVERVIEW, LIVE, TARGETS, FLEET, DRONES, RADAR, with device, node and drone cards |
| MESH | STATUS, LINK, SETUP, SECURITY (fleet key / alias on an on-screen keyboard), NODES, FLEET |
| SETTINGS | DISPLAY, SOUND, BLUE, PHONE (Bluetooth console, pairing PIN, forget phones), DEVICE, RESET |
| ABOUT | Versions and wiring |
| SDR | ESP-SDR on the C5 as a spectrum analyser: 2095-2715 and 4730-6000 MHz (measured, [SDR.md](SDR.md)), marks for FPV, cell, Wi-Fi and BLE; or a PlutoSDR on the display's USB-C, 70 to 6000 MHz ([not tried on a real one yet](SDR.md#the-pluto)) |
| SENSORS | [Grove compatibility](GROVE.md#grove-compatibility) covers thermal cameras, environmental sensors, presence, motion, distance, scales and other units. PaHub channels have separate readings. The [Unit C6L](MESH.md#meshtastic-through-the-grove-port-unit-c6l) handles Meshtastic text messages. |
| FREEDRIVER | The open (no password) networks around, and which of them reach the internet: see [below](#freedriver) |

Swipe left / right between pages, tap a row to change it, swipe down (or
hold a side button) for the launcher.

## FREEDRIVER

Finds the open networks that really have internet, for when there is no other way online. The C5 hears
the open networks on 2.4 and 5 GHz, and with CHECK on it tries them one at a time, the strongest first: it
connects, sees whether a web page comes back, and leaves. It never stays connected.

The first page says what it is doing as it does it: CONNECTING TO or CONNECTED TO, the network's name, and the
three steps of a check, CONNECT, ADDRESS and INTERNET, each lit once it is done. Then the result, large:

| Result | What it means |
|---|---|
| INTERNET WORKS | An ordinary web page came back as it should |
| SIGN-IN PAGE | A sign-in or terms page came instead; the host it sends to is kept |
| NO INTERNET | It gave an address, but no page comes back |
| NO ADDRESS GIVEN | It let the Recon connect, then gave it no address |
| DID NOT CONNECT | It did not let the Recon connect, in three tries at most |
| DROVE PAST IT, RAN OUT OF TIME | Out of reach before its check was over: nothing learned, tried again when it is heard |
| ASKS FOR SIGN-IN | Not checked yet: its beacon says a sign-in comes first (802.11u) |
| NOT CHECKED YET, TOO WEAK TO CHECK | Only heard so far, or under MIN SIGNAL |

A network found whose internet works is told on whatever screen is up, once for each network: three rising
notes, three green flashes of both lights, three buzzes, and its name over the bottom bar (BUZZER, LED and
VIBRATE mute theirs).

Two views of them on the Recon, MAP in the list's header and LIST on the map going from one to the other:

- **LIST**: those whose internet works first, the strongest, or the nearest once out of earshot, at the top.
  The access points of one name near each other are one row. A tap opens a network's page: what was found and
  when, how far the check got and why it failed, where a sign-in page is, its channel and signal, how far off
  it is, and CHECK NOW. A later try that does not get on leaves what was found before, and the page says so.
- **MAP**: the Recon's own map, following the Recon, with each network where it was checked, or where it was
  heard loudest. A lit pin with a tick has internet, its name beside it; a pin with a ! has a sign-in page; a
  dim pin with a cross goes nowhere; a dot is not checked yet. A tap opens its page, and the bottom button goes
  from one to the next, the best first. A network heard with no GPS fix is in the list only.

The phone app has the same list (Board, or Wardrive settings), with each network on its map too.

**CHECK is off at every start, and only a person turns it on:** the button here, the switch in the app, or
`net on` on the console. It goes on with the screen closed, and the car's tile says ON, until it is turned off
or the Recon restarts. **CHECK NOW** on a network's page checks that one alone, at once, CHECK on or off and
whatever its signal.

SETUP, in the header: MIN SIGNAL, how loud a network must be to be tried; RETRY AFTER, how long before it is
tried again (one that led nowhere, five minutes at most); CHECK ALL AGAIN and FORGET ALL.

What a check sends, and nothing else: it joins, takes an address, asks for the front page of `example.com`
(only if that told nothing, for `connectivitycheck.gstatic.com/generate_204`, then
`captive.apple.com/hotspot-detect.html`), gives the address back and leaves. Every join uses a fresh random MAC
address (the maker's part of it too) and a random device name of the kind phones and laptops have, both new each
time and gone after, with no join if one cannot be set. It never signs in, accepts terms or sends a form, and
keeps nothing of a sign-in page but the host it sends to.

It runs beside a wardrive, the Detector and Sky Spy: they go on as they do without it, and the open networks
passed are checked on the way. The C5 has one radio, so its hop stays on the network's channel for a check, but it
keeps listening there for access points, and Bluetooth keeps being scanned: that stops only while it connects, under
two seconds at a time. After a check the scan has three times as long to itself before the next, 8 seconds at least,
so at most a quarter of the time goes into checks. With no wardrive on and FREEDRIVER itself open, here or in the
app, they go faster, and the scan has as long as each took. None of it goes into the wardrive, so the WiGLE export is
unchanged.

A check begins by listening for the network: no longer heard, nothing is sent and the hop goes on within half a
second. Standing or on foot it then has the time a slow network needs. On the move it gets one try to connect and
about 60 m of the way, 3.5 to 9 seconds, or it would still be at a network a street back; one that runs out of it says
DROVE PAST IT and stays NOT CHECKED YET.

No check runs while a module has the C5 for itself. The screen, the app and CHECK NOW's button then say which, for
instance **C5: TALK** (its screen is open, here or in the app, or somebody is talking): TALK, PCAP, FOXHUNTER with a
target, SKY SPY as it follows a drone, SIGGEN, FPV, THE SDR or AN UPDATE. With CHECK on, the checks go on by
themselves when it is done.

INTERNET WORKS means an ordinary page came through, not only the pages phones test a network with, which some
sign-in networks let through on purpose. When a step of the C5's own fails, the screen says C5 FAULT and which:
it is never told as the network's.

With CHECK off, the C5 only listens, and only while FREEDRIVER is open here or in the app.

It needs a C5 scanner that has it (its STAT line says `"net":1`). With an older one the screen says UPDATE THE
C5, the app says the same, and CHECK stays off.

On the console: `net` (the state), `net on|off`, `net one <bssid>` (CHECK NOW), `net rssi <dBm>`,
`net retry <min>`, `net list`, `net look <s>` (listen that long, as the app's page does), `net again <bssid>`,
`net forget`, `net log` (the last twelve checks, how long each took and why it failed, then the signal of what is
heard now, with no names).

## Drone Remote ID on both chips (2.4 + 5 GHz)

The Recon board has two radios, so Remote ID uses both of them:

| Chip | Image | Listens on |
|---|---|---|
| Display S3 | `sky-spy/` (or `unified/`, Sky Spy mode) | 2.4 GHz WiFi (channel 6: NAN + beacons) and BLE |
| C5 | `sky-spy-c5/` | 5 GHz WiFi, channels 149, 153, 157, 161, 165 (NAN + beacons) |

Each chip stays on its own band full time, instead of one radio hopping
between bands, so nothing is reported twice. The C5 sends each drone to the
display as a `LINK_T_LINE` packet (a link protocol extension, see
`lib/recon_shell/src/link_proto.h`; C5VRX never sends it). The display
prints it on its USB serial next to its own 2.4 GHz / BLE reports, beeps
and shows a toast for a new drone, and the BLUE app shows the 5 GHz count.
Each line is also printed on the C5's own USB serial. Both chips use the
Sky Spy JSON line the dashboard already reads (`"drone_lat"`); the C5's
lines add `"band":"5GHz"`, `"src":"c5"`, the ID's type (`"idt"`, 1 a serial)
and what it came in (`"via"`: `"wifi"` a beacon's Remote ID, `"nan"` a NAN
frame, `"ssid"` a network named RID-<serial> with no Remote ID in it: the
drone's serial alone, matched to the same serial on its other radio). Both
chips read RID-<serial> network names, only with a well-formed CTA-2063-A
serial (`lib/recon_shell/src/rid_serial.h`).

A BlueMark DroneScout ds110 bridge is not a drone. Its own Remote ID (a
Basic ID naming it, "DroneScout Bridge", sent every few seconds to show it
is on) becomes a detection (`FFFA`, "DroneScout Bridge") under the
bridge's address: never a drone line, a DASH drone or a mesh drone. Sky
Spy never beeps or prints a line for it, and the Detector's Remote ID
filter (the Drones preset) names it "DroneScout Bridge" and never beeps
for it. The bridge relays every drone it hears from that same one address, so each
other Basic ID from it starts that drone's own entry, under an address
made from its ID (`ridRelayAddr` in `lib/oui_mesh/src/rid.cpp`; the app
makes the same one), and the messages after it go to that drone.

The C5 runs one image at a time: `sky-spy-c5` for 5 GHz Remote ID, or
C5VRX (`../c5vrx`) for FPV video only. The display images work with
either. The FPV app just shows no link while sky-spy-c5 runs. With the
flash package (`../recon-package`) both sit on the C5, one per OTA slot,
and `c5boot <0|1>` on the display's console switches between them; the
display also updates either one over its link.

```
cd sky-spy-c5
pio run -t upload   # USB-C into the C5 (the port on the board's edge)
```

## Differences from the bare XIAO build

| | Bare XIAO ESP32-S3 | Recon display |
|---|---|---|
| Buzzer | GPIO3 | GPIO40 (carrier BZ1). GPIO3 is the LCD's CS |
| LED | GPIO21 | GPIO21 (the S3 Plus user LED) |
| Detector NeoPixel | GPIO4 | none: GPIO4 is the LCD's D/C (the board's NeoPixels are on the C5) |
| Flock-You UART mirror | GPIO43 | off: GPIO43 is the display's microSD CS |
| Mode selector | web AP "oui-spy" | the BLUE app on the touchscreen (or `blue <mode>` over USB) |
| Flash | 8 MB, one 6 MB app | 16 MB, two 6 MB app slots (OTA-ready) + 3.9 MB file system |

The shell's frame buffer and big draw buffers live in PSRAM and reach the
panel through a 10 KB internal strip, so the modes' radios keep about the
internal RAM they have on a bare XIAO (static RAM: 156 KB unified vs 141 KB
bare Unified Blue; 193 KB with the mesh node, whose frame queues and
transfer buffers are static).

## Not tested on hardware

Everything here builds clean (`pio run` in every folder); none of it has
been flashed yet. To check first on hardware: the C5 link at 4 Mbaud with
sky-spy-c5, each mode's AP + web UI next to the shell, and BLE modes'
heap with the shell running.

Not yet done: the Recon GPS (on the C5, GPIO24) is not passed to the
display's modes, and the board's NeoPixels (also on the C5) don't mirror
detections from the display.
