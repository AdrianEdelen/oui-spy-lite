# OUI-SPY Mesh on Recon Blue

Every Recon Blue image is a full OUI-SPY Mesh node, whichever Unified Blue mode
it runs. It joins the same ESP-NOW mesh as the `ouispy-detector` nodes and
prints the same USB serial feed, so the home dashboard (`com.ouispy.mesh`,
port 5077) or a Tab5 can sit on its USB as they would on a detector node.

The mesh itself is vendored unchanged on the wire from `~/ouispy-detector/src`
(dev, November 2026) into `lib/oui_mesh/src`:

- `mesh.cpp/.h`: frames, flood/relay, fleet-key sealing, commands
- `mesh_ota.cpp/.h`: firmware over the mesh
- `rid.cpp/.h`: drone Remote ID

`rb_mesh.cpp` plays the part the detector's `main.cpp` plays for them.

## The contract a node meets

**Radio.** ESP-NOW on the STA interface, 802.11 LR protocol bit on, sent at
LR 250 kbit/s (`-DMESH_ESPNOW_LR_RATE=WIFI_PHY_RATE_LORA_250K` in
`common.ini`, the same as the detector fleet's builds). Fleet channel 1-11,
6 by default.

**Frames (v3).**

- Header: `'O' 'S' 3 type ttl seq origin[6]`, then the body. The body always
  starts with the node ID.
- Node ID: the 3-byte eFuse MAC tail, the same ID the dashboard shows.
- Types:
  - announce, with role and channel
  - detection, with detId; acked by the home, retried until acked
  - command, chunked with a CRC32 and signed with the fleet key; plus acks.
    A Recon with no fleet key set takes only STATUS, IDENTIFY, LOCATE,
    GETFILTERS and FILTERS_REPORT (TARGET counts as the command it carries)
    and refuses the rest (ack status 2): REBOOT, SETCHAN, WIPE and every
    command that changes it need the key.
    A signed command carries its sender's counter. A node takes it only above
    the highest it took from that sender, and refuses it otherwise (ack status
    3, "replayed"); typing the same key again on the node clears nothing. The
    Recon's counter never stands below the seconds since 2026-01-01 UTC: this
    build's time at start, the clock's at every send once the phone or a GPS
    fix has set it (`mesh_txctr.h`). A RESET ALL used to put it back at 0, and
    an NVS too full to save it (the Detector's filters and devices fill it)
    back at its last save on every restart; every node refused the Recon
    until it climbed past that node's number. While NVS is full a restart
    still starts from the build's time, so commands before the clock is set
    can be refused.
  - bye
  - STATUS
  - OTA
  - NACK
  - DRONE (`RID_BODY_LEN` 109)
  - POS: the sender's position, then the nodes riding with it (`ride`, ride_core.h): a count and
    3-byte ids, up to 8. Every board that reads it places them there too (`POS {...,"by"}`); older
    firmware reads the first 18 bytes and nothing after. The frame stays the sender's, so a rider
    switched off is never taken for alive.
  - SENSE (16): a mesh sensor's readings (`sense_core.h`, `sensor-node/README.md`).
    - Body: id, version 1, a u16 count, flags (bit 0: a change, sent at once), then text: the
      readings as JSON members, the sensor's own keys, at most 200 characters.
    - Best effort, carried on like a drone report. Every board that reads it prints one line:
      `SENSE {"node","seq","ev",<the text>}`.
    - A board prints the text only when it is safe on one line: printable ASCII, no backslash,
      quotes paired, brackets balanced, none of the line's own keys. Anything else is still
      carried on.
    - So a new kind of sensor needs nothing new on the boards that carry it.
    - Older firmware neither prints nor relays the type.
    - A sensor's detection is type 12, SENSE (match: the sensor's kind; MAC `02:53:4E` + its
      id); older firmware prints it as OUI.
    - A radar kit's someone there (its `pres`, the TRACK flag, its detection) is someone its radar's
      frames agree on: a person walking, or close and still with a person's heart and breathing;
      never its word alone, never in its first seconds (`sensor-node/README.md`).
    - A board takes a sensor's SENSE frames in order (`sense_store.h`; the app the same): one no
      newer than the last taken (a relay's copy, the same frame put in again from LoRa, seconds late)
      is let go, never shown, printed or sent on over LoRa, so nobody shows again after they went. A
      sensor started again (its count from 1) is taken once far behind, or after a minute.
  - TRACK (17): a radar's people, fast, for the motion trackers (`sense_core.h sense_track_*`,
    `sensor-node/README.md`).
    - Body: id, version 1, a u16 count, flags (bit 0: someone there; bit 1: the distance known;
      bits 2-3: people placed, 0 to 3), people it tracks (u8), the distance in cm (u16), then each
      person placed: x and y in cm (i16 each) and their speed in 0.1728 m/s steps (i8). 10 to 25
      bytes, sealed in the 64-byte class.
    - At most ten a second while someone moves (3 cm or more), every half second while they stand
      still, nothing while nobody is there; two copies (40 and 120 ms on) when someone comes or goes.
    - TTL 1, never relayed, kept out of the duplicate cache: a board takes only a newer count than the
      last it took (any once 1.5 s pass without one: the radar started again).
    - Every board that reads it prints `TRACK {"node","seq","pres","n","dist","tg"}` ("dist" only when
      known, "tg" only with people). The Recon's PRESENCE and its tracker follow it; while TRACK frames
      come, a SENSE frame (up to a second behind) leaves who is there and where to them, and if it
      agrees that someone is there it says them again.
    - A radar's people (the blobs, their distance, the contact tone) hold 2 s after a frame last said
      them (`sense_store.h SENSE_PEOPLE_MS`, the app's `sensePeopleS`): with no frame by then the
      trackers show nobody and say RADAR SILENT, never its old people.
    - Older firmware neither prints nor relays the type. Its header's sequence is always 0xFF (the
      body has its own), so an older board's duplicate cache keeps one entry a radar for them rather
      than ten new ones a second.
  - Radar arrays (`lib/recon_shell/src/radar_array_core.h`, the app's `radar_array.dart`): the radars
    of one printed mount grouped by the app with each one's facing (degrees clockwise from the array's
    front), kept on the Recon in NVS ("rarray") and drawn by PRESENCE as one round view. Each radar's
    placings are turned by its facing into the array's frame; one person two radars place within 0.7 m
    and 1 s of each other is one dot. Only placings count (the people a kit's own gate agreed on),
    never a radar's word alone. Console (SENSORS; changes also CONTROL):
    - `rarray` / `rarray list`: `OK rarray {"rev":N,"arrays":[{"name","r":[["6BF500",0],...]}]}`. `rev`
      counts the arrays made, changed or deleted on the Recon's own screen (kept in NVS); when it has
      moved on since the app last saw it and the app changed nothing since, the app takes the Recon's.
    - `rarray set <slot> <ID:deg,ID:deg,...> <name>` (up to 4 arrays of 8 radars, a name of 1-23
      characters), `rarray del <slot>`, `rarray clear`. The app sends only what differs; a slot set to
      what it holds already is not written again.
    - On the Recon (PRESENCE): a grid of big buttons, one an array, NEW ARRAY and SENSORS (shown with an
      array kept or two radars heard). An array's round view has RADARS (each of its radars, opening in
      its own cone and tracker; back returns to the list), LOOK ALIEN (the motion tracker drawn round,
      `array_tracker_core.h`: the tracker's beat and sound switch, a tap anywhere for the plain view;
      kept in NVS "rarray"/"look") and EDIT (radars tapped in, each facing on the number pad, none takes
      it out; SPREAD EVENLY; NAME on the keyboard; SAVE; DELETE, tapped twice).
- With a fleet key, every frame is sealed: AES-256-GCM, padded to 64, 128,
  192 or 250 bytes, with a per-origin replay window. The key's fingerprint is
  `SHA-256("OUISPY-KEY-FP" | key)[0:4]`.

**Commands obeyed.**

| Command | On a Recon |
|---|---|
| AUDIO | Sets the BUZZER switch (NVS `ouispy-bz`) and the LED switch (NVS `ouispy-mesh`/`led`). The BUZZER switch is live at once for every sound of the piezo, the shell's and a running mode's: they all go through one gate (`lib/oui_mesh/src/rb_buzz.h`). The Detector's own beep (NVS `ouispy`/`buzzerEnabled`) is set with it, so one switch turns every detection beep on or off. The LED switch is live at once for every light the board has, through its own gate (`lib/oui_mesh/src/rb_led.h`): the board's LED, and on a Recon both NeoPixels and FLASHLIGHT too (not the screen); a Recon's top button twice, SETTINGS > LED OFF and `led on`/`led off` set the same switch. Status bits 0 and 1 are the two switches, exactly what AUDIO sets, sent at once whenever either changes: the apps send them back as they heard them when they change the other one or the boot sound. Acks 0. |
| REBOOT | Acks 0, then restarts. |
| SETCHAN | Saves the channel and restarts. |
| TARGET | The addressed wrapper (000000 = all), unwrapped as on a detector. |
| STATUS | Replies with a STATUS packet, three times with jitter. |
| IDENTIFY | Beeps and flashes the LED, and shows a toast. |
| LOCATE | Triple beeps, once or until stopped. |
| ALIAS | Saves the node alias. |
| DENY | Saves the lost-node list. |
| WIPE | Erases NVS, the file system and both app headers, as on a detector. |
| OTA_OFFER | Accepted. The image goes to the spare OTA slot (two 6 MB slots), is checked against the signed SHA-256, and is marked good once the home is heard. |
| GETFILTERS | Replies with an empty filter report. |
| FILTERS, FILTER_ADD, FILTER_DEL, PRESET, WARDRIVE | Refused (status 1). A Recon runs Unified Blue modes, not the detector's filter engine. |

**USB serial, at 115200.** These line formats are unchanged:

- The detection line:
  `{"mac","alias","rssi","type","match","desc","node","dom"[,"upd":1]}`.
  `type` is one of OUI, MAC, CID, SVC, NAME, META, PROBE, BEACON.
- `TLM {...}` every 5 s. Same fields as a detector, plus `"kind":"reconblue"`,
  `"app"` (the running mode), `"mstate"` (off, paused, starting, up,
  failed) and `"ktx"` (the fleet key's send counter: the next signed
  command carries a higher one). `"txf"` counts every frame the ESP-NOW
  driver refused at send time (each is tried 3 times); why: `"txfu"` the
  refusals of a firmware update's frames, `"txfm"` of the others those
  refused for want of buffer room (ESP_ERR_ESPNOW_NO_MEM), `"txe"` the
  last refusal's esp_err_t, `"txd"` the frames given up after their 3
  tries, and `"csince"` the seconds counted (since the start, or
  `meshcount clear`). The app's Fleet card explains them.
- `RST`, `ACK`, `CMD`, `RFL` (management), `RID {...}` (drones), `POS`,
  `DENIED`, `OTA`, and the `[MESH] ...` logs.
- The console verbs the dashboard and web flasher send:
  - Provisioning: `mesh <0|1> <home|remote> <ch>`, `meshkey <k|->`,
    `provisiondone` and `burnin` (both save and reboot; a Recon has no lock),
    `nodealias`, `audio`.
  - Local: `status`, `filters`, `ident`, `locate`, `reboot`, `wipe NOW`,
    `meshcount` (the link counters and why frames were refused) and
    `meshcount clear` (every one back to 0 from now, no restart, and a TLM
    at once).
  - Fleet (home): `rstatus`, `raudio`, `rident`, `ralias`, `rreboot`,
    `rfilters`, `rpreset`, `rwd`, `rlocate`, `rwipe`, `rdeny`, `meshrechan`,
    `meshmute`, `meshunmute`.
  - Firmware: `fwbegin`, `fwdata`, `fwend`, `fwsend`, `fwabort`, `fwstatus`,
    `fwself`. For the board's C5: `fwc5` (also `fwself` with a C5 image
    staged), `c5`, `c5boot <0|1>`, `c5abort`; a C5 image the Recon gets
    over the mesh goes on to its C5. See `../recon-package/README.md`.
    An image for the board itself waits in PSRAM until `fwend`; with no
    PSRAM block its size (on a Recon: the PCAP or BLE SNIFF mode's capture
    ring, once either has run, holds up to 6 MB until a restart) it goes
    straight into the spare slot as it comes. `fwstatus`'s idle line gives
    `psram_free` and `psram_largest` (bytes). `fwbegin` is refused while
    the staged image is being sent, or while the board takes an update.
    An image for another chip (a mesh sensor node's ESP32-C6) is staged in
    PSRAM like a C5 image and goes only out with `fwsend <id>`: never into
    the board's own spare slot, never `fwself`. A node that took an update
    over the mesh answers the home's polls for it with DONE again for a
    minute after its restart, so `fwsend` ends "done" even when every DONE
    before the restart was lost (that node's old firmware must have this too:
    it leaves the mark the new one reads).
  - Filter pushes: `mfbegin`, `mfadd`, `mfdel`, `mfdata`, `mfend`. A node ID
    or `all` forwards them to the detector nodes; `self` sets the Recon's own
    Detector (below).
  - Also `blue <mode|->`, which picks the Unified Blue mode and reboots. A
    bare `blue` is refused.
  - The phone app's verbs: `mode`, `feed`, `ble`, `fpv ...`, `preset`
    (see "The phone app" below).

  Any other line goes to the running mode, whose own commands (`CMD:...`,
  JSON) work as before.
- The detection, TLM and RID lines appear while the mesh is on, or always
  when Settings or MESH, USB FEED is set to ALWAYS.

**Build stamp and kind.** STATUS carries a build stamp ending in `R`
(`Nov04 21:21:25R`), and the image carries `OUISPY-KIND=reconblue`. The
dashboard's firmware library won't mistake a Recon image for a detector
build. It doesn't list Recon images yet (see below).

## Sharing one radio

ESP-NOW needs the STA interface on the fleet channel. Each wrapper compiles
its mode with `esp_wifi_set_channel` routed through the radio arbiter
(`rb_wifi_set_channel`), and with `Serial` routed through the console's line
router (`rb_serial`). The modes' own logic is unchanged.

| Mode | Radio use | With the mesh |
|---|---|---|
| Detector | AP portal, then BLE scanning (WiFi off) | Parked on the fleet channel; the AP moves there. When the mode turns WiFi off, the mesh brings STA back and rejoins within about 2 s. |
| Foxhunter | AP + BLE; on the OUI SPY also promiscuous 2.4 GHz while it hunts a target its BLE scan does not hear, or a network's probe requests | Parked; the AP moves to the fleet channel. On the OUI SPY while it listens for a Wi-Fi target or a probe hunt's network, visits as Flock-You's. |
| BLE Sniff | AP + BLE | Parked; the AP moves to the fleet channel. |
| Mesh Node | STA only | Parked, with channel heal allowed (the only mode where it is). |
| Flock-You | Promiscuous, hopping channels 1-13 | Gets the fleet channel when the hop lands there, a 180 ms visit every second, and holds it while the mesh has urgent work (capped at 10 s, as on the detector's sweep). |
| AXEOFF | Promiscuous sweep + BLE phases | Same as Flock-You. |
| Sky Spy | Promiscuous, fixed on channel 6, + BLE | No sharing needed if the fleet is on channel 6 (recommended). On another channel, visits as above, so about 15 % of channel 6 time is lost. |
| PCAP | Promiscuous on the capture channel | **Mesh paused.** The capture owns the channel, and mesh visits would cut holes in it. PCAP runs as before; MESH shows PAUSED: PCAP. Pick another mode to rejoin. |

The mesh's own signal reading (its tap on ESP-NOW frames, in promiscuous mode on
the fleet channel, on every board with nothing else sniffing: the Recon's S3
always) is no capture, so such a board stays parked. Until 2026-11-29 the
arbiter took the tap for a capture and sent the radio, for a second at a time,
to the channel it had before the mesh started (or a stopped capture's last
hop): the "Parked" rows above heard the fleet only on visits and while they
had something of their own to send (`lib/oui_mesh/src/radio_share.h`).

A chat text or a conversation's info goes out in copies 120 ms apart for
1.2 s, so one lands in a sharing board's next visit, and stops as soon as
everyone it is for has sent a receipt (a board on the fleet channel all the
time answers the first copy). While a board's text waits for its receipts, a
BLE scan on its own radio looks for 40 ms in every 400 ms (the OUI SPY's
FOXHUNTER scan takes 13 ms of every 16, and a frame at the Long Range rate,
about 4 ms, met one of its windows most of the time: 2 receipts of 9 came back
on the bench, against 10 of 10 now). A board's chat key and a group's key go
out the same way, all eleven copies (nothing answers them).

A direct message's own key is made post-quantum by its two boards (ML-KEM-768
on top of their X25519 key, `lib/recon_shell/src/chat_pq.h`). Each board also
has an ML-KEM-768 identity key of its own: its hash goes in the board's chat
key (the safety code covers it), and the boards hand each other the key itself
(1184 bytes, 7 frames) once after a restart. An exchange is an offer of 13
frames (a throwaway ML-KEM key and a secret sealed to the other's identity
key), a reply of 13 (a secret sealed to that throwaway key and one to the
first board's identity key), 176 bytes each, 40 ms apart, each sent twice a
round, the round again every 1.5 s until answered, then three short confirms. The key needs X25519 and all three ML-KEM secrets,
so someone who could break X25519 and stood between the boards still lacks
one. A board that has part of an offer, a reply or an identity key and hears
no more of it for 150 ms says which frames it has, and the other sends just
the missing ones at once. While an exchange runs, BLE scans on the boards' own
radios are held. On the bench (two boards centimetres apart, about half of the
frames lost at the radio) a key took 3.1-3.8 s after a board restarted and
4-5 s after `chat forget`. The boards make it ahead of time, as soon as
they hear each other (the lower id begins; one exchange at a time, 3 s apart
at least, only while the radio has nothing of its own to do), so a message,
a picture or an over goes at once. A board heard restarting (its boot count,
inside the fleet key's seal) loses its keys, so the other drops its own at
once and a new one is made before anything is sealed again. Nothing of a DM,
a group's box, a group message or an over is ever sealed under X25519 alone,
and nothing sealed so is taken. A board without the identity keys (its chat
key comes without the hash) is never asked for a key: what is for it is given
up (the app is told why: `CHATNOTE`), and what it sends is not taken (the app
is told, once in 10 minutes). A group key from before post-quantum keys is
replaced, under post-quantum keys, before anything is sealed in that group
again. The keys live in RAM only, made new every 6
hours or 256 uses. The fleet's room is sealed under the fleet key alone
(AES-256: a fleet key made at random is already out of a quantum computer's
reach; a typed one only as far as it is hard to guess).

Channel heal (sweeping 1-11 for a lost fleet) is off whenever a mode has an AP
or a capture running, because it would drag both across channels. Following
the home's announced channel still works.

## What each mode sends over the mesh

All local detections are rate-limited per device: a detection when first
seen (or again after 5 minutes unseen), then a signal update at most every
10 s while the device stays in view.

| Mode | Sends | Type, match |
|---|---|---|
| Detector | Every filter hit | OUI, MAC, CID, SVC, NAME or META, from its filter match; match = OUI, CID or SVC hex, or the name |
| Flock-You | Every Flock hit, WiFi and BLE | PROBE or BEACON for WiFi OUI and SSID hits; NAME, CID (09C8) or SVC (FLOCK) for BLE; desc `FLOCK <method>` |
| AXEOFF | Every Axon hit | CID, SVC, OUI, PROBE or BEACON, as AXEOFF classifies it; desc `AXON (AXEOFF)` |
| Foxhunter | The hunted target | MAC, desc `FOXHUNT TARGET` |
| Sky Spy | Drones, as MESH_T_DRONE plus `RID {...}` lines | Every frame and advert also goes through the mesh's Remote ID decoder |
| Sky Spy, with `sky-spy-c5` on the C5 | 5 GHz drones too | The C5's lines feed the same Remote ID table |
| BLE Sniff | Nothing | It captures everything, with no matching, so there's nothing to alert on |
| PCAP | Nothing | The mesh is paused |
| Mesh Node | Nothing of its own | It relays the fleet, and is the home when set so |

Detections arriving from other nodes are printed on USB (home and remotes
alike, as on a detector) and shown as a toast. The home also beeps for them.

## Setting it up on the screen

The MESH tile has these pages (swipe left or right):

| Page | What's on it |
|---|---|
| STATUS | State, node ID and alias, role and channel, key fingerprint, peers |
| LINK | Rate and sealing, frames, delivery, detections seen, last event |
| SETUP | Mesh on or off, home or remote, channel 1-11, APPLY (saves and reboots) |
| SECURITY | Fleet key (on-screen keyboard; case shown by colour), clear key, alias, USB feed, SOUND KEY |
| NODES | Who this node hears |
| FLEET | Home only: status, mute, unmute, identify all, and the ack count |

The fleet key and alias apply at once. Mesh on or off, role and channel need
APPLY.

### The sound key

A Recon takes the fleet key from the board held next to it, by sound and
radio: MESH > SECURITY > SOUND KEY, TAKE A KEY (or the phone app's Board >
Mesh > Fleet key, "Take one by sound"). The giver is a Recon (GIVE THIS KEY)
or an OUI SPY (its button held 2 s, or the app's "Give it by sound"). The
giver plays a short code on its buzzer (1.64 s, 3.5 to 4.4 kHz), which the
taker hears on its microphone; the code ties the radio exchange that follows
(ESP-NOW on the giver's channel, new X25519 and ML-KEM-768 keys every
session) to the board that played it. Nothing secret is ever played, and the
fleet key goes on the radio only sealed for that one taker
(`lib/recon_shell/src/skey_proto.h`).

Both screens show the key's fingerprint large. The taker asks before it
takes it (TAKE KEY or NOT THIS ONE; what it replaces, if it has a key), and
then joins the giver's channel at once, no restart. A giver that cannot hear
the taker (an OUI SPY) sends the key on one more short press of its button,
when the taker's screen says to press it. A Recon listens only while its
SOUND KEY screen (or the app's sheet) is up; the radio is the session's
alone meanwhile (the map's downloads wait).

Console: `skey` (one SKEY line), `skey give|take|stop`, `skey go` (the
giver's button), `skey accept|decline` (the taker's answer), `skey stats`.
On a Recon, `skey give|take` opens its SOUND KEY screen. Every change of
step prints `SKEY {"role","st","end","fp","have","heard","gbtn","hears","ch","mch","left","joined"}`
(fingerprints only, never the key).

The web flasher's "Mesh node" step works over USB too: `mesh`, `meshkey`,
`audio`, `status`, then `burnin` or `provisiondone`.

## The Recon as the mesh's dashboard (DASH)

The Tab5 wall display shows the fleet as the home dashboard (the Pi) sees it,
over Wi-Fi. The Recon doesn't need the Pi: it is a mesh node, so everything
the dashboard learns reaches it on the air too. Flooded detections, STATUS
replies, drone reports and GPS positions all arrive at every node, home or
remote. `rb_dash.cpp` keeps that picture and the DASH tile shows it. It works
with the mesh on as home or remote. With the mesh off it still shows the
Recon's own detections and drones.

| View | What's on it |
|---|---|
| OVERVIEW | Nodes up, detections in 24 h, devices live, drones live, detections per hour, the last alert. Tap a tile to jump to its view. |
| LIVE | The detection feed, newest first: name (alias, else what it is, else MAC), type, MAC, the node that heard it (in its colour), signal, age |
| TARGETS | Devices heard in the last minute, with every node hearing them, strongest first |
| FLEET | Every node: alias, kind (from the build stamp: DETECTOR, SKY SPY, WARDRIVE, GPS, RECON), role, channel, peers, link, uptime, when last heard |
| DRONES | Remote ID: ID, altitude, speed, pilot distance, who heard it |
| RADAR | GPS nodes, drones, their tracks and pilots, to scale. Fits everything, or centres on one drone. |

Tap a row (or a dot on the radar) for its card:

- **Device:** name, MAC, what it is, match, first and last seen, hits, who
  heard it. MUTE, ALIAS, PROXIMITY (beeps faster and higher as its signal
  gets stronger; best on the Recon's own hits, which come in every scan,
  where mesh updates come at most every 10 s). An address a drone's Remote
  ID came from (the Detector's drones preset catching the drone itself) is
  named DRONE with its ID, in the lists and on its card.
- **Node:** kind and build, role, channel, key fingerprint, uptime, memory,
  link, buzzer and LED, GPS fix, acks. STATUS, IDENTIFY, LOCATE (until
  STOP), MUTE, UNMUTE, ALIAS, REBOOT (tap twice). Opening a card asks that
  node for STATUS when it's more than 30 s old.
- **Drone:** ID, MAC and aircraft type, operator, position, altitude,
  speed, climb, heading, pilot position and distance, the other addresses it
  is heard on (ALSO AS), who heard it. ON RADAR, ALIAS.

**One drone on several radios.** A drone can send Remote ID on Bluetooth and
on Wi-Fi at once, and name a Wi-Fi network RID-<serial>, each from its own
address. The mesh carries each as a drone; DASH keeps them as one, under the
address heard first, matched by the ID they all send (`dash_link.h`): a
well-formed CTA-2063-A serial, a UTM UUID or a session ID, never a CAA
registration (on many registries the operator's, shared by all their
drones) or a made-up number. The card lists the other addresses with their
radio (ALSO AS), a report from one of them lands on the drone, and its path
is kept whole. The card's flights (`flights.csv`) follow the same rule.

While DASH is open, the Recon asks the fleet for STATUS when FLEET opens (at
most every 30 s) and every 2 minutes, so the fleet list stays current.
Fleet commands need the fleet key, as on any node.

**Fitting 320x172.** One view at a time, swiped left and right, in place of
the Tab5's panels side by side. Lists are 6 rows of 23 px with UP / DN
paging on the right (USR2 pages too, USR1 changes view), since the shell
keeps vertical swipes for home. Cards take the whole screen, with buttons
20 px or taller. Long values fall back to the small font.

**What the Recon keeps.** In PSRAM: 16 nodes, the last 300 detections, 64
devices, 12 drones with their whole flight paths (`dash_track.h`) and up to 4
other addresses each, and 24 hours of hourly counts
(by uptime: the Recon has no clock). In NVS (`recon-dash`): 32 device
aliases and 32 muted devices. The rest starts over at each boot.

**Not from the Tab5.** The 1H/6H/7D metric ranges and vendor breakdowns,
triangulation, the wardriving views, FAA lookups, the Meshtastic link,
groups and map tiles all need the Pi's database or more screen. RADAR
stands in for the map. Device aliases are the Recon's own; they aren't
the dashboard's.

## The phone app

The OUI-SPY phone app (`oui-spy-recon-development` branch `phone-app`,
`app/docs/FIRMWARE-NEEDS.md`) drives a Recon the way the dashboard does: the
same console lines, over USB or Bluetooth.

**Bluetooth console** (`lib/recon_link/rb_ble.*`). It's a Nordic UART
service (`6E400001-B5A3-F393-E0A9-E50E24DCCA9E`) that carries the USB lines
both ways: RX `...0002` for writes, TX `...0003` for notifies.
- It advertises as `OUI-SPY Recon <id>`, one phone at a time.
- Pairing is bonded and passkey-protected (LE Secure Connections). The Recon
  shows `BLE PIN nnnnnn` on its screen for 60 s and the phone asks for it.
  An OUI SPY has no screen: its PIN is 123456.
- **The owner's own PIN** (`lib/recon_link/src/ble_pin_core.h`), on either
  board: `blepin <6 digits>` sets it, `blepin -` goes back to the board's,
  `blepin` alone says which (`OK blepin 246810 own`, `... own held`,
  `OK blepin 123456 default`, `OK blepin screen`). The app has it under
  Settings > Pairing PIN, the Recon under SETTINGS, PHONE, PAIRING PIN. The
  Recon's screen then asks for it and never shows it. It is kept in NVS
  (`recon-ble`, `pin`); phones already paired are not asked.
- A PIN that stays the same can be learned a bit a try (LE Secure
  Connections checks it bit by bit), so three wrong ones put the owner's on
  hold: a Recon makes a new one on its screen again, an OUI SPY takes no new
  phone. A phone that pairs, setting it again or a restart ends the hold.
- Nothing is sent before the link is encrypted and authenticated, and writes
  need the same. A connection that doesn't pair is dropped after 45 s.
- `ble` shows the state, `ble 0|1` switches it (after a reboot), and
  `ble forget` deletes every bond. SETTINGS, PHONE has the same.
- It shares NimBLE with the running mode's BLE scan.
- Every line the console prints reaches both links (`rb_out.h`). When the
  BLE queue is full, the rest of that line is dropped, so the phone only
  sees whole lines.

**Verbs:**
- `mode` replies `OK mode <id|none> <mstate>`. It's read-only; `blue <id>`
  switches the mode.
- `feed always|mesh` sets when the detection, TLM, RID and FPV lines
  print. `feed` alone shows the setting.
- `preset <name>`, and `mfbegin|mfadd|mfdel self` ... `mfend`, set the
  running Detector's own list. The same commands over the mesh (FILTERS,
  FILTER_ADD, FILTER_DEL, PRESET) do too, and `filters` / `rfilters`
  report it.
  - The Unified Blue Detector matches types 0-5 (OUI, MAC, CID, SVC, NAME,
    META) and 8-11 (128-bit UUID, company data, name prefix and pattern), on
    the advert's bytes (det_sig.h): a 16-bit service UUID in a service list or
    naming Service Data. The WiFi types 6 and 7 are skipped and counted in the
    reply.
  - The presets are axon and meta (this firmware's own tables), plus the BLE
    entries of ouispy-detector's ipro, flipper, police, drones, wearables and
    vehicles; trackers by the signatures sources tie to trackers (Find My away
    from its owner by its status byte & 0x30, SmartTag, Tile, Chipolo,
    Pebblebee, DULT; Google's Find Hub frame is checked by the Detector itself
    while trackers is on); meshtastic (Meshtastic's BLE service UUID).
    det_presets.h has the sources. verkada is WiFi-only and is refused.
  - In any other mode these commands are refused.
- `fpv` controls the C5 receiver: `chan R6|<0-47>`, `step <n>`, `scan`,
  `survey`, `hop`, `stop`, `mode auto|fine|raw`, `smooth 0|1`. `fpv` alone
  shows the status.

**GPS from the phone** (`lib/oui_mesh/src/rb_gps.*`). The Recon's position
is its onboard GPS (on the C5) or the phone's, whichever the source setting
picks; everything that wants a position takes it from there: WD lines and
mesh batches, the Recon's own detection lines (`lat`, `lon`, `acc`, `gsrc`),
its place on the mesh (MESH_T_POS every 10 s, sooner once it moves 10 m, so
the dashboard and DASH map show it), the launcher's GPS badge (`GPS` green,
`PHONE GPS` cyan, `NO GPS` dim) and the DASH node page.
- `gps src auto|phone|onboard` (NVS; default `auto`). `auto` uses the
  onboard fix while there is one, else the phone's, so a Recon with no GPS
  module fitted uses the phone at once. `phone` prefers the phone and falls
  back to the onboard fix only while the phone sends none. `onboard` ignores
  the phone, as before.
- `gps phone <lat> <lon> <acc_m> [<unix_s>]`, about once a second, no reply
  (ERR on a bad one). A phone fix is good for 10 s. The time sets the clock
  (PCAP and BLE Sniff stamps) when it is off by over 2 s. `gps phone off`
  drops it at once.
- `gps` replies `GPSST {"src","use","fix","lat","lon","acc","sats",
  "onboard":{"present","fix","sats","age"},"phone":{"fix","age"}}`.
- With a fix it prints `GPS {"fix":1,"lat","lon","acc","sats","src":"phone|onboard"}`
  every 2 s, and TLM carries `"gps":"phone|onboard|none","gsrc":"auto|phone|onboard"`.
  WDST adds `"gsrc"`; its `gps` is the onboard receiver, `fix` any fix in use.
- The app's setting is Settings, Recon GPS (Phone GPS, Onboard GPS, Automatic).
- `ride [add <node id>|del <node id>|clear]`: the nodes riding with this board (up to 8, kept in NVS
  and SPIFFS, the newer copy wins). Replies `RIDE {"by","n","max","kept","riders":[...]}`; `kept` is
  false when neither store took the list. While it has a fix the board puts them on its DASH map every
  second, names them in its MESH_T_POS, and prints `POS {"node","lat","lon","acc","sats","by"}` for
  each, for the app on its link. The app's node page offers Ride with the Recon once RIDE has come.

**Heading** (`lib/recon_shell/src/hdg.*`, the line in `hdg_core.h`). Which way the Recon points,
for the app's map, in every mode.
- `hdg` replies
  `HDG {"deg":<0-359.9|null>,"rel":<0-359.9>,"north":"walk|set|none","age":<s|-1>,"still":true|false}`,
  and the Recon prints the same line by itself about once a second while a console listens (USB
  open, or a paired phone on the Bluetooth console).
  - `rel` is the IMU's own heading (gyro yaw about the vertical, clockwise; there is no compass,
    so 0 is wherever the count started). `deg` is the true heading, where the Recon's back
    points: null until north is known.
  - `north` is how north was learnt: `walk`, by itself after a few steps of steady walking with
    the Recon pointing ahead, whatever mode runs (below), or `set`, by `fox sweep north <deg>` (the
    Recon faces <deg> true now; `-` forgets it), which works whatever runs; `none` before either,
    and again 15 min after (the gyro drifts). `age` is the seconds since the last learn, -1 with
    none. `still`: the Recon rests.
  - Walking: about 5 s at 0.8 m/s or more, with the GPS's course and the Recon's heading each
    steady within +-10 deg, sets north so that the heading reads the course
    (`lib/recon_shell/src/north_core.h`). The course is the GPS's own, from whichever GPS is in use:
    the Recon's onboard receiver alone counts, with no phone linked, and so does the phone's.
    Walking on sets it again every 5 s or so, the newer replacing the older. Standing, a slow walk,
    a wandering course, turning or a spin never set it.
  - A GPS that gives no course (an older C5 image) has the old way instead: a straight walk of 20 m
    or more by its track.
  - Angles have one decimal, within one turn (never 360.0 or -0.0). No position, ever.
  - A board with no IMU (the OUI SPY) prints no HDG line, and `hdg` answers
    `ERR hdg: no IMU on this board`.

**Vibration** (`lib/recon_shell/src/haptic.*`). The production Recon's motor (M1, an LD-SM-430 on
GPIO41), never over 80 % PWM duty for anything that runs on (a level, a hum); a notice's buzz (a
detection, SDR's FPV find, the sound key's end, the boot chime) is full on, 97 % (3.2 V, the top of
its operating range), in whole pulses of 100 to 300 ms, 600 ms on at most in all. SETTINGS > VIBRATE
or `vib [off|low|med|high|test]` sets its level (NVS `recon-ui`/`vib`); OFF silences every buzz.
- It buzzes for a new alert, and with FOXHUNTER's signal while the hunt's VIBE is on (the default
  on the Recon, whatever screen is up: 1.5 s apart at -95 dBm down to 0.15 s at -35). The hunt's
  beeps (BEEP) start off on the Recon; with them off, one chime says the hunt has its target
  (first heard, or heard again after 5 s without it; one every 30 s at most; none with SETTINGS >
  BUZZER muted). The OUI SPY, with no motor, keeps its beeps.
- USR1 (the top button as the screen faces) held 5 s restarts the Recon from any screen: from 2 s
  the screen counts down (let go and nothing happens), at 5 s the motor buzzes and the board
  restarts as the button is let go. Never while TALK's push to talk keys on it, and never for a
  button held since power-on (`reboot_hold_core.h`, tested by `reboot_hold_test`).
- At power-on, nothing from the motor or the piezo while the boot clip plays. The shell drives the
  motor's pin low first thing; from reset until then the S3 leaves GPIO41 floating with no pull,
  and R6 holds the motor off.
- The boot chime plays once, at once, as the first screen (the main menu) is all on the panel,
  before the radios start: three notes rising, a major arpeggio up to the piezo's 4 kHz (2667, 3333
  and 4000 Hz; 100 ms, 60 ms apart, 100 ms, 60 ms apart, 180 ms held: half a second), the motor
  full on with each note and off between. A mode that starts at power-up starts once it is over,
  so its own start-up beeps follow it whole. Never on a return to the menu. A skipped clip brings
  the menu, and the chime with it, as the skipping press is let go. SETTINGS > BUZZER muted
  silences its notes, not the motor; VIBRATE OFF silences the motor, not the notes.
  - The chime's notes and steps are in `boot_chime_core.h`, tested by `boot_chime_test`.
  - The boot's timeline is said once as a `[BOOT]` line as the shell's loop starts, and again by
    `boot` (it only reads). It gives when the clip played, how long after its end the menu was all
    drawn, the chime's first note and pulse after that, and whether the piezo or the motor did
    anything before the chime (and when: before, during or after the clip). It also gives GPIO41
    as the shell first found it, e.g. `OK boot clip 0.61 s to 4.31 s; menu drawn 25.1 ms after
    the clip (began 1.2 ms after it); chime's first note 0.1 ms after the menu, first pulse 0.1 ms
    after it; nothing from the piezo or the motor before the chime; GPIO41 at the shell's first
    look: low, no pull`.
- A board without the motor has only a test point on GPIO41 and feels nothing. The OUI SPY has
  no motor.

**Wardrive catch-up** (`lib/oui_mesh/src/rb_wardrive.*`). The Recon keeps every
WD line it makes, so the app's wardrive has no gaps when its link was down (a
drop, the app killed, out of range).
- Each WD line ends with `"boot"` (8 hex digits, drawn at random each boot) and
  `"seq"` (1, 2, 3 ... each boot). Lines relayed from other nodes (`"node"`)
  have neither. TLM carries `"wdboot"` and `"wdseq"` (the newest line's number,
  0 before the first), so the app sees what it is missing even when nothing new
  is heard.
- The lines are kept packed in a 2 MB PSRAM ring, about 40 bytes each with a
  position: some 50,000 lines, over an hour of the busiest driving. The oldest
  go when it is full. A C5 firmware image (or one for another chip) staged on
  the Recon that finds no PSRAM for itself takes the ring's memory; the lines it
  held are then reported lost. An image for the Recon itself never does: it goes
  straight into the spare slot instead.
- `wd since <boot|-> <seq> [<to>]` sends the kept lines after `seq` (up to `to`)
  when `boot` is this boot's id, and every kept line of this boot when it isn't
  (the Recon restarted since). The answer goes to the asking link alone, and
  only while less than 8 KB wait for the phone (16 KB free on USB), 4 KB a pass
  at most, so live lines and FPV go first:
  - `WDSINCE {"boot","from","to","n","lost","same"}` at once. `lost` counts the
    lines asked for that are older than the ring's oldest.
  - `WDR {...}` for each line: the WD line's own fields, then `"age"`, the ms
    since the Recon heard it.
  - `WDDONE {"boot","from","to","sent","lost"}` after the last. Its `lost` also
    counts lines the ring let go while the catch-up ran. A link that drops ends
    the catch-up without it.
- `wd` (WDST) adds `"boot"`, `"seq"`, `"kept"` (lines in the ring), `"span_s"`
  (the oldest one's age), `"log_kb"` and `"replay"` (lines a catch-up has left).
- `test/host/run_tests.sh` runs the ring and the catch-up on a computer.

**Catch catch-up** (`lib/oui_mesh/src/rb_detlog.*`). The Recon keeps every catch
it makes, so a phone that links after a while away, with or without a card in
the Recon, gets all of them.
- A catch is a detection the first time it is caught, this Recon's or one the
  mesh relayed. A signal update (`"upd":1`, the same device heard again) is not a
  catch. A drone is one too: its first Remote ID report, then one every 5 s while
  it reports, and any report that says more than the last kept one.
- Catches are kept whether or not a phone or USB is linked, whatever `feed`
  says. Each is numbered 1, 2, 3 ... per boot, under the wardrive's boot id (one
  id a boot).
- The live line of a kept catch is the line it always was, ending with `"boot"`
  and `"seq"`. That is the detection JSON line, or `RID {...}` for a drone. A
  signal update, and a drone report between the kept ones, have neither. TLM
  carries `"detboot"` and `"detseq"` (the newest catch's number).
- They are kept packed in a 512 KB PSRAM ring: some 7,000 detections or 4,000
  drone reports. The oldest go when it is full. A C5 firmware image that finds
  no PSRAM for itself takes the ring's memory after the wardrive's.
- `det since <boot|-> <seq> [<to>]` answers as `wd since` does: to the asking
  link alone, paced, with live lines first.
  - `DETSINCE {"boot","from","to","n","lost","same"}` comes first.
  - `DETR {"t":"det",...}` or `DETR {"t":"rid",...}` comes for each catch: the
    live line's fields, then `"age"`, the ms since it was caught.
  - `DETDONE {"boot","from","to","sent","lost"}` comes last.
  - The Detector's own `det` verbs are unchanged.
- `det log` replies `DETST {"boot","seq","kept","oldest","span_s","log_kb","max_kb","replay"}`.
- The phone app asks at every link-up (`app/lib/data/recon_sync.dart`). It
  prefers this to the card's `detections.csv`, and still takes earlier boots'
  sessions from the card.

**Lists** (`lib/oui_mesh/src/rb_pace.*`). Things the Recon keeps that had no
verb to list them. Each answer is paced as a catch-up is, to the link that
asked; the Recon's own screen and MCP get it whole at once:
- `alias list`: `ALIASL {"mac","name"}` for every name (32 at most), then
  `OK alias list <n>`. `ALIAS` lines still go out when a name changes, and now
  escape their text.
- `faa list`: `FAA {"serial","state","make","model","status","mac"}` for every
  record kept (64), answered or not, then `OK faa list <n>`. A record is now
  marked told only when a phone or USB heard its FAA line.
- `dash list`: the DASH screen's ring of the newest 300 catches, newest first:
  `DASHDET {"mac","node","type","desc","rssi","dom","kind","muted","age"}`, then
  `OK dash list <n>`.

**FPV for the app** (`lib/recon_shell/fpv_service.cpp`). These work
whichever app is on screen:
- When the receiver locks onto video, it prints
  `FPV {"mhz","ch","idx","lock","power","gain","clip","video","level","locks","node"}`,
  again once a second while locked, and once with `"lock":0` when it lets
  go. These print with the USB feed.
- `fpv stream 1` passes the link's ROW and INFO packets (`A5 5A ...`,
  link_proto.h) through between the text lines. The app splits them out
  by their length.
  - USB is full rate, with a 12 KB CDC buffer. A packet that doesn't fit is
    dropped.
  - Bluetooth gets every INFO packet and whole frames only, at `fpv ble <fps>`
    (0 means INFO only; the default is 6). A frame is skipped when the queue
    can't take all of it.
  - `fpv` reports the USB drops and the BLE frames sent.

## Mode control verbs (no AP)

On the Recon no mode brings up a Wi-Fi AP or a web server: each firmware is
set up and run from its screen (the SETUP tile on its page, `blue_setup.cpp`),
from these verbs on USB and the Bluetooth console (the phone app), and from
the mesh (`rblue`, below). `webui 1` brings the modes' own APs and web pages
back at the next mode start (`webui 0` is the default, `webui` shows it). The
verbs are in `lib/recon_shell/src/mode_ctl.cpp`; each mode's side is in its
wrapper (`lib/blue_modes/src/mode_*.cpp`, declared in `rb_modectl.h`).

Every verb answers with `OK ...` or `ERR ...`, plus a JSON line for programs.
A verb for a mode that is not running answers
`ERR <verb> is not the running mode (blue <id> starts it)`.

**FOXHUNT** (`fox`). The hunt scans from the start, with or without a target.
- `fox` -> `FOX {"target":"AA:BB:CC:DD:EE:FF","rssi":-61,"ago":800,"tracking":true,"buzzer":true,"led":true,"sweep":"continuous"}`
  (`target` "" = none, `rssi` 0 = never heard, `ago` ms since heard); in a
  probe hunt (below) three keys after these.
- `fox target <mac>` sets it (any of `aa:bb..`, `AABB..`, `aa-bb-..`; saved),
  `fox target -` clears it (a probe hunt too). Replies `OK fox target <mac|none>`
  and a FOX line.
- A Wi-Fi target (a phone heard probing, an access point) is heard as well as
  a BLE one: every management or data frame it sends (its address 2) counts
  as an advert of the BLE scan would. On the Recon the C5 listens for it on
  every band (`fox_hunt.cpp`). The OUI SPY has no C5, so its own radio listens,
  2.4 GHz only (`hl_sniff.cpp`, `hl_sniff_core.h`): while the target is not
  one its BLE scan hears, it looks on every channel, 1-13, until the target
  is heard, then holds that channel (an access point's beacon names it; for
  a phone, the channel it was loudest on over a sweep) and looks again after
  20 s with nothing there. Its channel wins over the wardriver's hop; a
  capture that takes Wi-Fi keeps its own plan, and its frames are the hunt's.
  A target the BLE scan hears is left to the BLE scan for the rest of the
  hunt. With a mode's access point up (`webui 1`) it does not take the radio.
  `wifisniff` (USB) shows it: `fox off|ble|ap|look|<channel> heard <n> fed <n>
  dropped <n>`.
- `fox target probe <ssid>`: a probe hunt, the device that sends Wi-Fi probe
  requests for that network. Phones change their address but keep asking for
  the networks they know, so the name follows the device through its address
  changes. The rest of the line after `probe ` is the name, 1 to 32 bytes,
  spaces kept, matched exactly (case-sensitive). `fox target probehex <hex>`
  is the same with the name as 2 to 64 hex digits, for a name a console line
  can't carry (one that ends in a space, or holds a newline or a NUL). It takes
  the MAC target's place (a MAC target or `fox target -` ends it), is saved as
  it is, and starts a new hunt (a new id in `fox track`; the same name again
  after STOP goes on as the same hunt). Replies `OK fox target probe <ssid>` (a
  byte a line can't carry, or one that is not UTF-8, as `?`) and a FOX line, or
  `ERR usage: fox target <mac> | probe <ssid> | probehex <hex> (- clears)`.
  - The FOX line then has `target` "" and, after `sweep`,
    `"probe":"<ssid>","pmac":"<sender of the last matching request>","pago":<ms since it>`
    (`pmac` "" and `pago` -1 before the first). The name is JSON-escaped:
    UTF-8 kept, a control byte, 0x7F or a byte that is not UTF-8 as `\u00XX`.
    `rssi`, `ago` and `tracking` are the hunt's, as for a MAC target.
  - Each matching request prints, once a request (a device's repeats held back
    2 s, by the C5 or by the board), only while a probe hunt runs:
    `FOXPROBE {"ssid":"<ssid>","mac":"AA:BB:CC:DD:EE:FF","rssi":<dBm>,"ch":<channel>}`
    (always on USB; over Bluetooth while less than 8 KB wait for the phone, as
    the probe gate's first asks, so a crowd asking for one name never holds up
    the live lines). It is a reading of the hunt as an advert is of a MAC
    target's (the beeps, the sweep, `DEBUG: Target detected, RSSI:`) and on the
    fox track (`"src":"probe"`), but no FOXHUNT TARGET on the mesh (its sender
    is no fixed device).
  - The Recon hears them with its C5 scanner, which sends every probe request
    in every role: while a probe hunt runs it listens for Wi-Fi alone (2.4 and
    5 GHz, no 802.15.4), and for a minute after the name is heard it sits on
    that channel (the PCAP role locked with no frame types). A scanner image
    that sends none (`probes` says `survey-only`) is left as it was: the hunt
    has its survey's probe lines alone, a device once a minute with the first
    network it was heard asking for. The bare OUI SPY hears them on its own
    radio (2.4 GHz, shared with the BLE scan, the phone's link and the mesh)
    as it hears a Wi-Fi target (above), probe requests alone: it looks on
    every channel until the name is heard, holds the channel it was loudest
    on over a sweep (only requests heard there count), and looks again after
    60 s with none there (20 s for a MAC target: a phone's scans come further
    apart than an access point's frames). With a mode's access point up
    (`webui 1`) it does not take the radio. `wifisniff` shows it as for a MAC
    target (the requests for the name as `heard` and `fed`), and `probe hunt
    on` in its list. While a capture takes Wi-Fi (`cap on`), its frames are
    where the hunt hears them.
- `fox near [secs]` lists what was heard in the last secs (default 30),
  strongest first: `FOXNEAR {"mac","rssi","ago","name"}` per device, then
  `OK fox near <n>`.
- `fox buzzer 0|1`, `fox led 0|1`.
- `fox sweep [start|stop|clear]`: the spin sweep for a bearing with a
  directional antenna (the yagi-24). Turn once in place after `start`; it ends
  by itself after a full turn (or 2 minutes, or `stop`). Every advert of the
  target lands in a 5 deg bin of the IMU's heading (LSM6DS3, relative: 0 is
  the way the Recon faced at the start, clockwise; there is no compass). Each
  form replies (after `OK fox sweep <op>`) with
  `FOXSWEEP {"state":"idle|sweeping|done","imu","fix","bearing","peak_deg",
  "peak","floor","width","contrast","quality":"GOOD|FAIR|WEAK","cover",
  "turned","n","rel","turn","rate","ms","bin_deg","bins":[72],"smooth":[72]}`:
  bins are mean dBm per bin (0 = not heard), smooth the same over +-20 deg,
  bearing the power-weighted centre of the lobe within 3 dB of the smoothed
  peak, rel the live heading, turn how far to turn (+ right) to face the
  bearing. On the Recon: SETUP, SWEEP page. Each form also prints
  `FOXGEO {"pos","lat","lon","acc","north","how":"walk|set","north_age",
  "true_bearing","est":{"lat","lon","err","n","dist","brg"}|null,
  "lines":[{"lat","lon","brg","width","q","ago"}]}`: the position comes from
  the GPS source the settings pick (wdGpsFix(): phone or onboard).
  True north is learnt by itself after a few steps of steady walking with the
  Recon pointing ahead (about 5 s, by the course of whichever GPS is in use,
  onboard alone or the phone's, each newer learn replacing the last; a straight
  20 m by the track from a GPS that gives no course; kept 15 min), whatever
  mode runs, or set by
  `fox sweep north <deg>` (the Recon faces <deg> true now; `-` forgets), which
  works whatever runs too (the heading, `hdg`, uses the same north). Each sweep with a position and a
  FAIR or GOOD lobe is a line (the last 8 of this target, 30 min); `est` is
  where they cross (least squares, 1-sigma err in m, dist/brg from here).
  `fox sweep lines` forgets the lines.
- `fox track [since <i>]`: the hunt's track, a point for each second that had
  a reading of the target and a GPS fix. The hunt is Foxhunter's target (a MAC,
  or a probe hunt's network), or on the Recon an FPV or SDR hunt in FOXHUNTER's
  views, so this works whichever runs, not only while Foxhunter does. It prints
  the points with an index over i, oldest first, 120 at most (from the first
  with no `since`):
  `FOXPT {"h":<hunt>,"i":<index>,"ago":<ms since that second>,"src":"ble|wifi|zigbee|fpv|sdr|probe","rssi":<mean dBm>,"max":<dBm>,"n":<readings>,"lat":<%.7f>,"lon":<%.7f>,"acc":<m>,"gsrc":"phone|onboard"}`
  then `OK fox track <h> <count printed> <last i> <more: 0|1> <nofix seconds>`.
  - `h` is the hunt's id. It goes up by one with each new hunt (a new target
    or source, or `fox track clear`); a boot's first is picked at random, so a
    hunt after a restart has another id. STOP and the same target again is the
    same hunt, its points kept.
  - `i` goes up by one a point and is never used twice in a boot (it goes on
    through hunts). `ago` counts from the start of that second.
  - `rssi` is the second's readings averaged in mW, back in dBm and rounded;
    `max` the strongest, `n` how many, `src` the radio most came by (`probe`:
    a probe hunt's requests, whoever sent them; that hunt takes no other). For
    `fpv` and `sdr` both are the receiver's dB over its floor less 100, the
    scale their hunts share (WALK shows them 100 up, in DB).
  - The position is where the board was half way through that second
    (gpsFixNow: the phone's fix or the onboard one, run on by its speed and
    course): `lat`/`lon` with 7 places, `acc` in m with one, `gsrc` which.
    A second with readings and no fix is not kept; `<nofix seconds>` counts
    this hunt's.
  - The board keeps the last 3600 points (an hour of hunting); older ones go.
  - `<last i>` is the last point's index printed, or with none printed the
    newest the board has (0 with none). `<more>` 1: ask again with
    `since <last i>`.
  - With no hunt running: `OK fox track 0 0 0 0 0`.
  - The pages go to the link that asked as it has room, as `dash list` does
    (at once on the Recon itself and over MCP, where the positions need the
    LOCATION grant). Not over the mesh.
- `fox track clear` empties the track and takes a new hunt id:
  `OK fox track clear`.
- `fox est` -> `FOXEST {"h","n","src","hot":{"lat","lon","rssi","i"}|null,"cen":{"lat","lon","rssi","n"}|null,"fit":{"lat","lon","err","p0","pts","ago"}|null}`,
  what the board works out from the track (`h` 0 and the rest null with no
  hunt running; `n` points, `src` the newest's radio):
  - `hot`, the hot spot: the point where the power, each second taken with the
    seconds within 2 s either side, is greatest (one lucky second is not a
    place). `rssi` is that power in dBm, `i` its point.
  - `cen`, the centroid of the points within 6 dB of the hot spot, each
    weighed by its power: `n` of them, `rssi` their mean.
  - `fit`, the grid fit: RSSI = P0 - 10 n log10 r with n 2.7, over a fine
    grid round the walk and a wide one past it, the better of the two (P0's
    prior -59 dBm at 1 m for BLE and Zigbee, -40 for Wi-Fi and probe requests,
    free for FPV and the SDR). `err` is the radius in m holding 68 % of the
    posterior, `p0` the dBm at 1 m there, `pts` the places of the track it
    used, `ago` ms since it was worked out. It is worked out only while
    something shows it (the Recon's MAP, or `fox est` in the last minute), a
    slice a loop pass, so the first `fox est` may say null; null too with too
    little to fit (under 8 points, a track under 5 m across) or a fox too far
    out to tell.
  - FOXGEO's `est` (above) is the sweeps' crossing, the fourth estimate.
- `imu`: `IMU {"addr","who","heading","rate","still"}`, the heading the sweep
  uses (cumulative degrees, clockwise).
- The mode's own lines stay: `Target MAC: ..`, `TARGET ACQUIRED!`,
  `RSSI: -61 dBm` every 2 s while tracking, `TARGET LOST - Searching...` once
  per loss.

**DETECTOR** (`det`). Scans from the start; filters as before (`preset`,
`mfbegin`..`mfend`, the mesh's FILTERS / PRESET).
- `det` -> `DET {"filters":12,"devices":3,"live":5,"prev":true,"prev_bytes":2048,"presets":{"axon":true,"meta":false,...}}`
  (the presets: axon meta ipro trackers flipper police drones wearables vehicles meshtastic;
  true = some of its signatures are installed).
- `det preset <name>` / `det unpreset <name>`: add or remove one preset's
  signatures (`OK det preset axon 6 filters added`), then a DET line.
- `det devices` -> `DETDEV {"mac","rssi","ago","alias","filter"}` per device
  (newest first, up to 64), then `OK det devices <n>`.
- `det alias <mac> <name>` (up to 32 characters; `-` clears).
- `det cleardevices`, `det clearfilters`, `det clearlive`, `det clearprev`.
- The session log keeps its `CMD:DUMP_LIVE|DUMP_PREV|STATUS|...` protocol.

**PCAP** (`pcap`) and **BLE SNIFF** (`sniff`). Same verbs for both.
- `pcap` -> `CAP {"m":"pcap","state":"idle|recording|paused|stopped","total","pps","dropped","bytes","bytes154","cap","chan","sd":"SD 3 FILES","saved":"pcap-0003.pcap","cfg":{...}}`.
  PCAP's cfg: `mode` lock|hop, `chan`, `hopmask`, `dwell`, `ftmask`, `bssids`,
  `ouis`. SNIFF's: `window`, `interval`, `ftmask`.
- `pcap record|pause|resume|stop|clear`: the session, the web page's rules
  (record from idle or stopped wipes the last session; download only when
  stopped). `ERR pcap pause: not from idle` when not allowed.
- `pcap set <key> <value>`: PCAP `mode lock|hop`, `chan 1-14`, `hopmask
  0x1-0x3fff`, `dwell 100-2000`, `ftmask 1-7` (1 mgmt, 2 ctrl, 4 data),
  `bssids <a,b|->`, `ouis <a,b|->`; SNIFF `window 10-2000`, `interval
  20-4000`, `ftmask 1-255`. `pcap reset` = defaults.
- A session that stops is saved to the microSD card a piece at a time:
  `/sd/pcap/pcap-NNNN.pcap` (PCAP's 802.15.4 frames in `pcap-NNNN-154.pcap`),
  `/sd/pcap/sniff-NNNN.pcap`, then `CAPFILE {"name","size","saved":true}`.
  `pcap save` saves the stopped session again.

**Capture files.**
- `capfiles` -> `CAPFILE {"name","size"}` per file on the card, plus the
  stopped session itself as `ring:pcap`, `ring:pcap154`, `ring:sniff` and the
  all-radio capture's copy in memory as `ring:cap` (all an OUI SPY keeps: it has
  no card) (`"ring":true`), then `OK capfiles <n> (card|no card)`.
- `capget <name> [offset] [length]` sends a file as base64:
  `CAPGET {"name","size","off","len"}`, then `CAPD <offset> <base64 of 240 bytes>`
  lines, then `CAPEND {"name","off","len","crc"}` (crc = CRC-32, zlib's, of
  the bytes sent). It is paced to what USB and Bluetooth take; a console that
  takes nothing for 20 s ends it with `CAPERR {"name","off","error"}`.
  Ask for ranges (e.g. 64 KB) and resume from the last offset received.
- `capstop` ends a transfer, `capdel <name>` deletes a card file (not the one
  a running capture writes: `ERR capdel <name>: being written (stop it first)`).
- `capdel *` deletes every capture the board keeps, in one command: the card's
  capture files (`cap-`, `pcap-`, `sniff-`), the all-radio capture's copy in
  memory (`ring:cap`) and the modes' stopped sessions (`ring:pcap`,
  `ring:pcap154`, `ring:sniff`). A transfer of a capture ends and a save under
  way stops; what is being written stays (the running capture's file and its
  copy in memory). The card's files go a few a loop pass: `CAPDEL
  {"deleted","left"}` once a second while some are left, then `CAPDEL
  {"deleted","left":0,"failed","kept":[{"name","why"}],"done":true}` and `OK
  capdel * <n> deleted[, <k> kept (<name> <why>, ...)][, <f> failed]`. Over MCP
  it needs IRREVERSIBLE, as `capdel <name>` does.

**The card log** (`lib/recon_shell/sd_log.*`, the logic in `sd_log_core.*`).
Everything the Recon finds goes onto the microSD card, on by default, each kind
switchable (SETTINGS > LOGS, `log <kind> on|off`, NVS `sdlog`). A session a boot
(`log new` starts another), in `/sd/log/NNNN/`:
- `wigle.csv`: WiGLE CSV 1.4 (`WigleWifi-1.4` line, then `MAC,SSID,AuthMode,
  FirstSeen,Channel,RSSI,CurrentLatitude,CurrentLongitude,AltitudeMeters,
  AccuracyMeters,Type`), every Wi-Fi access point and BLE device the wardriver
  saw with a fix while the clock was set. It uploads to wigle.net as it is.
  The clock comes from the phone's `gps phone ... <unix_s>`, or from the
  onboard GPS when the C5's GPS line carries `"utc"` (sky-spy-c5 sends it from
  its RMC sentence). Sightings with no fix or no clock are counted in LOGST
  (`wigle_nofix`, `wigle_noclock`) and are still in `wardrive.jsonl`.
- `wardrive.jsonl`: every WD line, fix or not (Wi-Fi, BLE, 802.15.4, and the
  mesh's relayed ones with `"node"`), the WD line's JSON with `"utc"` and
  `"up"` (ms since boot) put first.
- `drones.csv`: every Remote ID report, one track point each, in
  drone-mesh-mapper's columns first (`timestamp,alias,mac,rssi,drone_lat,
  drone_long,drone_altitude,pilot_lat,pilot_long,basic_id,faa_data`) and then
  `flight,up_ms,node,src,id_type,ua_type,height_agl,alt_baro,speed,vspeed,
  heading,status,pilot_alt,operator_id,self_id,recon_lat,recon_lon`.
- `flights.csv`: a row a flight when it ends (no report for 60 s, as
  drone-mesh-mapper's stale threshold): start and end, serial, MAC and the
  other addresses with the same serial, type, operator, self ID, reports,
  start and end positions, highest, fastest, distance flown, the pilot and
  how far the drone went from them, RSSI, the nodes that heard it, the FAA
  record when the lookup has one.
- `flights.kml`: each flight as a folder (its path, start and end, the
  pilot's path and place, the summary as ExtendedData). Every point of a path
  is kept (each 3 m from the last). The file is a whole KML after every
  folder; a folder goes in pieces, its footer after it.
- `detections.csv`: every detection and alert (`event` new or update), this
  Recon's (with its own position) and the mesh's (with that node's last one).
- `nodes.csv`: every position report: this Recon's own track (once a second
  with a fix) and each mesh node's.
- `fpv.csv` (video found and lost), `probes.csv` (Wi-Fi probe requests from
  the C5's survey), `sensors.jsonl` (every Grove reading, and what is plugged
  in when that changes), `events.csv` (session start, clock set, card full or
  lost, lines lost).
A file past 32 MB goes on in `<name>-2.<ext>`. Times are UTC; before the clock
is set they are empty and `up_ms` with `events.csv`'s clock row places them.

Writes: each line is queued in PSRAM (about 140 KB for every file, the rows
built there too, the flights' paths growing in PSRAM) and the shell loop
writes one piece at a time: at most 2 KB, one write or fsync every 20 ms, a
file once 1 KB waits or its oldest line is 2 s old, each file made safe
(fsync) every 5 s. A write slower than 25 ms rests the card 250 ms. Every
card call holds the SPI bus lock the LCD shares. A full queue drops lines and
counts them. No card: nothing is written (lines found before the card was
looked at wait in the queues). A full card (or under 8 MB free) stops with a
notice; a pulled card pauses with a notice, keeps what waits, and is mounted
again after 5 s, 30 s, 2 min, then every 5 min (never while a capture or a
download has the card).

- `log` -> `LOGST {"on","card":"ok|none|full|error|ejected|waiting|ejecting",
  "session","clock","free_mb","total_mb","kinds":{...},"written","lines",
  "waiting","dropped","open","max_ms","slow","wigle_rows","wigle_nofix",
  "wigle_noclock","flights_up","flights_done","kml_waiting","kml_dropped",
  "error"}`.
- `log on|off`, `log <kind> on|off` (wigle, wardrive, drones, detections,
  nodes, fpv, probes, sensors), `log new`, `log mount`, `log sync`,
  `log eject` (everything written and closed, then `OK log eject: the card
  can come out`).
- `logfiles` -> `LOGSESS {"name":"log/0007","now":1}` per session, then this
  session's `LOGFILE {"name":"log/0007/wigle.csv","size","mtime"}`, then
  `OK logfiles <n>`; `logfiles log/0007` lists that session's files.
- `logget log/NNNN/<file> [offset] [length]` sends a file as `capget` does
  (CAPGET, CAPD, CAPEND; `capget log/...` works too), the log's open files
  synced first. Over MCP it is refused unless a person shares LOCATION.
- `logdel log/NNNN` or `logdel log/NNNN/<file>` (not the session being
  written; MCP needs IRREVERSIBLE allowed).
- `LOGERR {"error","errno","session"}` when the card fails.
- `test/host/run_tests.sh` runs the log's logic, the card failing on purpose,
  and checks the files it writes.

**Formatting the card** (`lib/recon_shell/sd_fmt.*`, the layout and the words in
`sd_fmt_core.h`, the page in `sd_fmt_page.cpp`). MAP, the captures and the log
read FAT32 on an MBR; a new card of 64 GB or more is exFAT, one from a Mac has a
GUID map. SETTINGS > MAPS > FORMAT CARD (SETTINGS > LOGS > CARD has it too, and
the MAP a button when the card in the slot is not FAT32) makes any card of 64 MB
to 2 TB that: one partition 4 MB in, 32 KB clusters where the card has room for
enough of them, the files on a 4 MB line, its name RECON. Everything on the card
goes; it says the card's size and asks once more.
A task of its own writes, 8 KB at a time with the bus the LCD shares free
between two, so the screens, the radios and the phone go on. (On core 1, as
everything that uses that bus: its interrupt is there.)
Every file on the card is closed first and it is mounted again after: the log
goes on in its session, what it found meanwhile waited in its queues (full ones
drop lines and count them, as ever). While a capture runs, or one is being saved,
sent or deleted, it does not start. A card that takes no writes is found out at
the first sector, with nothing touched; one pulled out half way, or a format cut
off by a flat battery, leaves a card with nothing on it, to be formatted again.
- `sdfmt` -> `SDFMT {"state":"none|card|formatting|unknown","card":"64 GB",
  "bytes","on":"EXFAT|FAT32|...","mounted","used","busy","last","last_s"}`, then
  `OK sdfmt: ...`, or `ERR sdfmt: no card in the slot` (`unknown`: no memory free
  to look).
- `sdfmt yes` formats it: `SDFMT {"state":"formatting","pct","left_s"}` at once
  and every second, then `SDFMT {"state":"done","card","s"}` and `OK sdfmt: ...`,
  or `SDFMT {"state":"failed","why"}` and `ERR sdfmt: <why>`. It is the card seen
  last that is formatted: with another one in by now it stops and says so. Over
  MCP it needs IRREVERSIBLE.

**Over the mesh.** `rblue <node|all> <verb line>` sends a mode verb that
changes something (MESH_CMD_BLUECTL 19, payload the ASCII line, up to 120
characters; wrapped in TARGET for one node like the other `r` verbs). A Recon
runs it and ACKs status 0 (done) or 1 with count 1 (refused or failed: the
ERR is on its own console) or count 2 (not a mesh verb: reads like `fox near`,
`det devices`, status, and file transfers stay on USB / Bluetooth). Nodes
that don't know command 19 ignore it. Example:
`rblue 49709C fox target aa:bb:cc:dd:ee:ff`.

## Meshtastic through the Grove port (Unit C6L)

An M5Stack Unit C6L (a Meshtastic node) on the Grove port passes its mesh's
text messages to the Recon and sends what the Recon gives it to its mesh. The
C5 finds it by itself: before it tries I2C on the port it checks whether
something drives the yellow line, as a serial unit's TX does when idle. It then
listens at 38400 baud (another rate is found from what it hears), and the port
stays a serial port until the unit is unplugged.

Set the C6L up once, over its own USB, with Meshtastic's CLI:

    meshtastic --set position.gps_mode NOT_PRESENT --set serial.enabled true --set serial.mode TEXTMSG --set serial.rxd 4 --set serial.txd 5 --set serial.baud BAUD_38400

Three wires: GND, yellow (the C6L's TX, to the C5's GPIO8) and white (the
C6L's RX, from the C5's GPIO9). Leave the red wire out: the Recon's red pin is
3.3 V, and the C6L runs on its own USB.

- SENSORS on the screen shows its messages, each one whole, newest at the
  bottom (a tap steps back to older ones), and SEND: the keyboard, 200 bytes at
  most. The top button opens it too.
- The phone app's Sensors > Grove shows them live, with a field and Send.
- On the console, `grove` says what is on the port, and `grove send <text>`
  sends a message (`OK grove send N bytes`, or `ERR grove send: no serial
  unit`). Each line the unit sends comes out as
  `SENSOR {"s":"uart","from":"ABCD","text":"..."}`, each message sent from the
  Recon as `SENSOR {"s":"uart","mine":1,"id":3,"text":"..."}`, then the C5's
  answer, `SENSOR {"s":"uart","sent":12,"id":3}` or
  `SENSOR {"s":"uart","err":"...","id":3}`.
- The messages are not written to the card: they are other people's.

## What doesn't fit, or isn't done

- **The dashboard's firmware library** (`home-dashboard/firmware.py LIBRARY`)
  lists the detector builds only. A Recon image identifies itself
  (`reconblue`, the `R` stamp). Adding it to the library, plus a kind check so
  a Recon image never goes to a bare XIAO and a detector image never goes to
  a Recon, is a dashboard change, not made here.
- **Filter lists.** Only the Detector mode takes the fleet's filter pushes
  and presets (types 0-5). The other modes keep their own signature sets and
  refuse them.
- **FPV over the mesh.** `FPV` lines stay on the Recon's own USB and
  Bluetooth. Flooding them like RID needs a new packet type that every
  detector relays, which is a fleet firmware change.
- **The phone app's other wants** (`FIRMWARE-NEEDS.md`) aren't here yet:
  - Flock-You sessions (its JSON config verbs stay as they are);
  - wardriving on both chips.
- **Link RSSI per peer is 0.** The detector sniffs mesh RSSI in its own
  promiscuous callback; the Recon's modes own theirs.
- **BLE pausing.** The detector pauses BLE while the mesh needs air
  (`meshNeedsAir`). Recon modes run their own BLE scans, so the mesh relies on
  the visit and urgent-hold time instead.
- **GPS position (POS).** The Recon's GPS is on the C5, and nothing sends it
  yet, so RADAR centres on the fleet, not on the Recon.
- **Not tested on hardware.** Everything builds; nothing has been flashed.
