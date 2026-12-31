# ESP-SDR on the Recon

The Recon's C5 can run [ESP-SDR](https://github.com/ESPARGOS/esp-sdr) (ESPARGOS: Florian
Euchner, Zoltan Doczi and contributors, GPL-3.0-or-later), which reads raw I/Q from the
C5's own Wi-Fi receiver. On the Recon that is one module, **SDR**, under MODULES: a spectrum
over a waterfall, laid out like Gqrx, with marks for possible FPV video transmitters, busy
Wi-Fi channels and Bluetooth channels, two sweeps (5 GHz Wi-Fi and the 5.8 GHz FPV bands) and
a picture-in-picture of an FPV transmitter it found. The S3 keeps the phone's Bluetooth link
the whole time.

For Pluto Nano, open **Devices → SDR → Pluto USB** on Android, macOS or Linux.
Connect the radio directly to that host. The unified Recon firmware uses the C5 for SDR.
See [USB receiver setup](../../app/native/pluto_usb/README.md).

## Coverage (measured)

What the Recon's C5 really receives, measured on a Recon (XIAO ESP32-C5) on 2026-11-14:

| Path | The C5 tunes (LO) | The spectrum shows (80 MS/s, the flat middle) | Evidence |
|---|---|---|---|
| 2.4 GHz | 2091 to 2715 MHz (clean from 2095) | about 2075 to 2735 MHz | the board's clock harmonics on their own frequencies from 2112 to 2736 MHz; cell carriers from 2075 MHz up (AWS), B30 at 2350-2360, n41 to 2690 |
| 5 GHz | 4729 MHz to at least 5946 (ESP-SDR's limit is 6000) | about 4710 MHz up | clock harmonics from 4720 to 5920 MHz, the 5920 line still on its bin with the LO at 5946; Wi-Fi 6E channel 1 (5955) received |
| Nothing | below 2091 and 2716 to 4728 MHz | | the LO does not follow below 2091 (the picture is another frequency's under the wrong label), and nothing comes in between the paths: no 3.5 or 3.7 GHz towers, no harmonics |

The SDR only ever tunes inside the two paths (`sdr_bands.h`: 2095-2715, 4730-6000). A
frequency typed outside goes to the nearest edge, and scrolling goes straight across the gap:
up past 2715 MHz carries on at 4730, and back down the same way, as if the two met.

How it was measured, with no signal generator: the board's own crystals leak into the C5's
antenna at exact frequencies, the C5's 48 MHz and the S3's 40 MHz, so there are markers every
40 and 48 MHz across both bands. With ESP-SDR on the C5's own USB (`sdr usb on`), each
frequency was taken five times, the LO 1 MHz further each time. A harmonic in view that sits
on its own bin, and stays on its frequency as the LO moves, proves both that the C5 tuned where
it was told and that it receives there. Where the LO is not where it was told, the picture
moves with it instead (1100 to 2050 MHz shows strong "signals" that never move). The edges were
then walked 1 MHz at a time. ESP-SDR's own table (docs/rx-controls.md, a tone 2 MHz above the
LO on one C5 board) lists 2200, 2300-2650 and 5180-5800 MHz and nothing at 2100: its points,
not its edges. Its issue #9 measured image rejection on C5 boards at 4800 and 5900 MHz, inside
these paths.

Cellular, the bands the C5 hears (the CELL marks and the presets): the 2.1 GHz downlinks (B1
2110-2170, B4 / B66 2110-2200), B30 (WCS, 2350-2360), B40 (TDD, 2300-2400), n41 (TDD, 2496-2690,
B38 and B7's downlink inside it) and the top of n79 (TDD, 4730-5000). Not the 600 to 900 MHz,
1.9 GHz or 3.5 / 3.7 GHz bands: the C5 cannot tune there. A carrier shows as energy and a mark,
nothing is decoded.

## The pieces

| Piece | Where | Whose |
|---|---|---|
| ESP-SDR for the C5 | its own C5 app image, `firmware/esp-sdr-c5/` builds it from upstream at a pinned commit plus two patches (REBOOT; the Recon's LEDs and battery) | ESP-SDR's, GPL-3.0-or-later |
| ESP-SDR for the S3 | `firmware/esp-sdr-s3/`, the same commit and patch (not used on the Recon, see the end) | ESP-SDR's |
| The client: lines, frames, CRC | `lib/recon_shell/src/sdr_proto.h/.c`, `sdr_client.h/.c`, from ESP-SDR's `docs/protocol.md` and `docs/spectrum.md` | the Recon's |
| Bands and channels | `sdr_bands.h/.c` | the Recon's |
| Marks | `sdr_marks.h/.c` (host-tested) | the Recon's |
| The SDR service: the C5's slots, the link, the spectra, sweeps, the watch, console verbs | `sdr_link.cpp` | the Recon's |
| The screen | `app_sdr.cpp` | the Recon's |
| The phone and desktop | the app's SDR view | the app's |

No ESP-SDR code goes into the S3 firmware or the app: they send its documented commands and read
its documented replies.

## The C5's three slots

The C5's 8 MB holds three 2.625 MB app slots (`firmware/c5vrx/partitions-ota.csv`): C5VRX (FPV)
in ota_0 at 0x20000, the scanner in ota_1 at 0x2C0000, ESP-SDR in ota_2 at 0x560000. Every mode
stays on the C5; the display boots the one it needs. Updates go to the slot of their own kind
(`c5_slots.h`, host-tested): never another kind's slot, never the image running.

A C5 with the old two-slot table moves to three once, over its own USB:
`firmware/recon-package/c5_three_slots.sh <C5 serial> <reconvrx> <reconrid> <espsdr> <table>`.
It reads the whole 8 MB back first and writes nothing unless the backup is complete, then writes
the table, an otadata that boots the scanner, and the three images, each verified, and prints
the one command that puts the backup back. The Recon has no battery fitted on the bench: power
only flows from the S3's USB to the C5, so with the cable on the C5 alone the S3 and its
Bluetooth are off. Plug both in so the phone stays connected.

## In and out of ESP-SDR

The C5 runs the SDR or the FPV receiver, never both (`c5_coscan.cpp`, the contest): whichever was
switched on last has it and the other is switched off. FPV is asked for by the Recon's FPV
screen or the phone's video (`fpv stream 1`); the SDR by its screen or the phone (`sdr on`).
FPV after the SDR ends the SDR session for everyone (the SDR screen then says FPV HAS THE C5,
and a tap takes it back); the SDR after FPV turns the phone's video off (the Recon's own FPV
screen waits, and gets the C5 back when the SDR ends). A `C5USE {"use":"fpv","off":"sdr"}` or
`{"use":"sdr","off":"fpv"}` line tells the phone, which flips its switches to match. The SDR's
own WATCH is the SDR's: no contest. From the SDR to FPV the C5 goes through its scanner (ESP-SDR
rolls back to it), about 3 s, then C5VRX starts.

Opening SDR boots ESP-SDR the way `c5boot` does: the S3 sends the running image a
`LINK_OTA_BOOT` for slot 2; the C5 restarts into it as an unconfirmed image. ESP-SDR never
confirms itself, so the next restart, whatever causes it, rolls back to the image that booted
it. Leaving sends ESP-SDR's `REBOOT` (the Recon's patch: answer `OK`, then restart) and the
bootloader brings the scanner back. An ESP-SDR without the patch would need a power cycle; the
screen says so.

The open is quick where it can be (measured before these: 2.2 s to the stream, 2.3 s to the first line):

- The slots from the C5's last status: `c5_ota.cpp` asks the running image every 30 s, so a
  status at most 40 s old that names ESP-SDR's slot sends `BOOT` at once. The C5 is asked first
  (and waited for) only without one. A `BOOT` that slot refuses, or an ESP-SDR that never answers
  after it (the C5 reflashed meanwhile), asks the C5 afresh once and tries again. "ESP-SDR is not
  on the C5" only ever comes from a fresh answer, and `BOOT` is still confirmed and repeated.
- `SYNC` every 50 ms for the first 3 s of a session's search, then every 300 ms: ESP-SDR is
  answered within 50 ms of being up. Each `SYNC` has a new nonce and only the newest echo counts,
  so the faster ones cannot be mistaken for each other.
- Once a session the console says where the open went, one line (the console goes to the phone
  too, so never more), for example:

  ```text
  [SDR] open 1441 ms: slots 12 s old, boot 152, C5 up 1062 (12 SYNC), hello 31, setup 118, spec 14, frame 29, line 12, shown 23; ESP-SDR main 295 nvs 9 wifi 42 phy 309 radio 5 rx 52 usb 3 board 6 serve 3 line 36
  ```

  Each step's ms from the one before it: the slots' age (or `look`, asking the C5), `boot` (to
  its answer), `C5 up` (from that answer to ESP-SDR's echo, the `SYNC`s sent), `hello` (`INFO`,
  `CAPS`, `LIMITS?`, `SPECINFO?`, `START?`), `setup` (`FREQ`, `BANDWIDTH`, `GAIN`), `spec` (to the
  stream's header), `frame` (to the first frame), `line` (the first line made of them), `shown`
  (on the screen; a session without the screen ends at `line`). After the `;`, ESP-SDR's own
  start (`START?`, patch 0002): from the chip's reset to `app_main`, then each step to its first
  command.

## The board link

The link is the C5's GPIO11 (TX) to the S3's GPIO38 and the S3's GPIO39 to the C5's GPIO12. The
scanner and C5VRX run it at 4 Mbaud with `link_proto.h`'s packets; ESP-SDR's UART0 uses the same
pins at 2 Mbaud. While ESP-SDR runs, the S3 sets its UART to 2 Mbaud and hands every byte to the
SDR service (`shell_link_divert`). ESP-SDR's spectra come at about 200 KB a second.

While ESP-SDR has the link, a task of the SDR's own (`sdr_io`, `sdr_link.cpp` "the two sides")
reads it and drives the client: every turn of the protocol (a step's four frames, the stop,
FREQ, SPEC) happens as soon as its answer is in. Through the shell's loop each turn waited for
the panel's redraw (30 to 45 ms a pass at 40 MHz SPI), so a 5 GHz sweep took 2.5 s a pass and a
scroll's retunes stuck; measured on the board after the change, the same pass is 0.9 s, close to
what the C5 allows (its retune is 30 ms at 5 GHz, 7 ms at 2.4). The task adds the frames up at
the tuning they came at; the loop makes the picture (the lines, the waterfall, the marks, the
phone's lines) and is the only one that touches it, so the screen always reads it whole. A
recursive mutex is held around each side's work and never while waiting.

## The lights and the battery

The Recon's ESP-SDR (`firmware/esp-sdr-c5`, patch 0002; `FX BAT START` in its `CAPS`) drives the C5's two
NeoPixels and reads its battery as the scanner and C5VRX do. The display sends the screen's look,
each touch's and detection's light and the LED level (`feedback.cpp`, `neo_led.cpp`) as FX lines
between the session's own (`sdr_link.cpp` "the lights"): `FX S <hex>`, `FX E <hex>` (fx_core.h's
payloads, the same bytes LINK_T_FX carries to the other images) and `FX L <0-3>`, the look again
every 5 s. ESP-SDR takes them in quietly: no reply, no lease, the port that answers unchanged, and
a running stream goes on through them (any other byte still stops it, the S3's bare newline too).
It plays them with the same look engine. The SDR screen's look: the front is the receiver's own
light, the strongest signal in the spectrum over its mean (blue breathing over noise; red through
yellow to green from 15 to 45 dB over it; off with no stream for 1.5 s), the back sparkles in the
theme's two colours. With no look for 30 s ESP-SDR shows that light on both sides; before `REBOOT`
it darkens them.

The FPV scan finding a transmitter on a channel (an FPV mark with a channel name, the one the
`FPV R3 5732 WATCH` chip offers) flashes the back light red twice, each flash with a fast pulse of
the motor at SETTINGS > VIBRATE (`fb_fpv_find`; the front keeps the receiver's light). It plays
once a channel, not on every pass that marks it: a find is held while its carrier stays marked
(named or not) and for 3 passes after, then let go, so a transmitter that went away and came back
is found again (`sdr_fpv_found`, `sdr_marks.c`). Another band starts the finds over, and so does a
new session, unless a watch just ended (back from watching R3, R3 is no new find). Finds that come
in one pass play once. Each one prints `[SDR] FPV found: R3 5732 MHz, ...`, and the state line counts
them (`"finds"`). `led test fpv` plays it without a transmitter.

Once it has had an FX line, ESP-SDR sends `BAT {"mv","min","max","usb","src":"sdr"}` every 2 s on
the UART, between replies or between a stream's records: the client keeps it (never a reply; a
stream still expected after one), and the battery meter takes it as the C5's reading and USB host
(`c5_coscan.cpp`), holding nothing while they come. An ESP-SDR without FX (the upstream build) gets
no FX lines and sends no BAT: its LEDs stay dark and the meter holds its last reading, as before.

## The data

ESP-SDR's snapshot spectra (`SPEC`, 4 to 80 MS/s, 256 to 2048 bins, about 128 a second at 80
MS/s) are checked, put in RF order (`f_RF = f_LO - f_bb`, so bin k shows `f_LO - k fs / N`) and
folded into a display line about 15 times a second, a waterfall row 10 times a second (the
setting) and, while the phone asks, a phone line 4 times a second. A retune that only moves the
centre (a scroll) slides the waterfall, the peak hold and the last line over instead of starting
again. While the screen scrolls, lines come every 20 ms and rows every 40 ms (`sdr_fast`), so the
side the scroll uncovers fills quickly; a retune costs the C5 about 20 ms of its stream.

## The screen

| Gesture | What it does |
|---|---|
| Drag sideways | scroll up and down the spectrum: the picture follows the finger, the C5 is retuned every 40 ms as it goes, a flick carries on and eases out |
| Hold the top / bottom button | scroll up / down, faster the longer it is held (half a span a second, up to two) |
| Press the top / bottom button | the band's next / previous channel |
| Two fingers | narrow or widen the span (80, 40, 20, 10, 8, 4 MHz) |
| Swipe down | the shortcuts: BLUETOOTH, WI-FI, 5G WI-FI, FPV, a 2 x 2 grid of tiles |
| Swipe up | the options (span, gain, detector, hold, FFT size, waterfall speed, the bands, the C5's images) |
| BAND, MENU in the header | the band and channel lists; the options |
| Hold the screen, or press the bottom button twice | back one level (a submenu to the options, the options, the picture on a channel or the shortcuts closed), then out; as everywhere |

The pane: a strip (C5, the centre frequency, the span, gain, detector, HOLD, the frames a second
or a sweep's pass time), the spectrum (the newest line filled in the theme's accent, the peak
hold in its title colour, a 10 dB grid, the edges' frequencies, the band's channel names, the
drone channels, the marks) and the waterfall under it, newest on top, from 4 dB under the floor
(a dark blue, as in Gqrx) to 50 dB over it. During a scroll only the strip and the spectrum are
redrawn every time and the waterfall every other time, and only the plot's columns are sent: the
SPI to the panel is most of a redraw. The state line reports the last redraw (`dus` drawing,
`pus` sending).

Drone channels: the 5.8 GHz analog FPV bands' channels (R, F, A, B, E, L) as ticks along the
top of the spectrum whenever 5300-5960 MHz is in view, Raceband's longer and named first, the
others named too at 120 MHz span or narrower.

## Marks

`sdr_ident.c` decides what a signal is; `sdr_marks.c` keeps what it named on the screen. A mark
is given only when all of a system's signature holds; anything else stays unmarked (the user's
rule: never misclassified).

ESP-SDR's frames are single FFTs: 1024 samples, 12.8 us of signal at 80 MS/s, a few hundred a
second. A snapshot shows what is on the air at that instant, so the frames together show how each
signal behaves: whether it ever stops, how much of its width it lights at once, how steady its
power is. That, not the shape of an averaged line, tells the systems apart: in a single snapshot
Wi-Fi's OFDM is ragged rather than flat, an FM carrier is a narrow peak where the picture has it,
and a lightly loaded LTE carrier is there only during its reference symbols.

- **Where**: the C5's flat middle (+-22 MHz at 80 MS/s; a sweep's step, its middle 40 MHz), the
  LO's own +-0.5 MHz left out. The noise is the quietest half of the bins, measured over the
  window before.
- **When**: the live view decides every 2 s (0.5 s after it is tuned somewhere new, to measure
  the noise); a sweep's step every 8 passes (32 frames). A mark stays 5 s after it was last named
  (a sweep: 20 passes, at least 8 s).
- **FPV** (analog FM video, 5.3 to 6 GHz). Over its channel's +-12 MHz:
  - energy over the noise in 97 % of the frames, unbroken for 0.4 s (in a sweep, in every one of
    its frames);
  - each frame's energy concentrated in a narrow peak: its participation over the band's 0.5 MHz
    sub-bands at most 0.30 of them (a real VTX: 0.05, Wi-Fi bursts 0.3 to 0.6);
  - its long-run centre within 4 MHz of the channel, 12 dB over the noise;
  - the frame-to-frame swing of its energy at most 6 dB (a real VTX measured 2.5 to 3.4: the
    C5's own receiver moves it).
  It is named by the nearest channel, with any other within 1.5 MHz ("A1/B8"). Red, a line down
  through the spectrum and the waterfall.
- **Wi-Fi**: bursts of energy spread 13 MHz or wider at the same instant (OFDM lights its whole
  channel at once), in a Wi-Fi band (2.4, 5.15 to 5.895, 5.925 to 6 GHz), out of silence (its
  channel empty in at least 3 % of the frames: an FM carrier is never quiet, and a wide FM snapshot
  of a picture's black-to-white swing is not Wi-Fi). Its channel is named only from a burst 14 to
  19.5 MHz wide within 1.5 MHz of a 20 MHz channel and bounded by quiet spectrum on both sides (10
  dB down over 3 MHz), two in a window; otherwise it is just WIFI where the bursts are (a 40 or
  80 MHz network's bursts fill the view, and the 20 MHz channel in the middle of it is not the
  network's). No Wi-Fi mark within 22 MHz of an FPV carrier. Cellular data on Wi-Fi's own 5 GHz
  channels (LTE-LAA, NR-U) looks the same at this resolution and would read WIFI.
- **Bluetooth** (advertising, 37, 38, 39): narrow bursts. In a frame, the energy within 0.8 MHz of
  the channel is 15 dB denser than 1.5 to 6 MHz either side at that instant (a piece of a wider
  signal is about as dense beside it), and the burst's centre is within 0.3 MHz of the channel.
  Five or more in a window, nearly all one or two frames long, and their averaged spectrum 0.6 to
  2.0 MHz wide at -20 dB (802.15.4, Zigbee and Thread, is about 3 MHz there: a Zigbee network on
  2440 MHz is not BLE). Needs bins of 160 kHz or finer. A tick.
- **Cell**: 3 MHz or wider over the noise in a cellular downlink band (B1/66, B30, B40, n41, n79,
  `sdr_bands.h`), present in a fifth of the frames (a lightly loaded LTE carrier sends only its
  reference symbols: present in a third to three quarters of the snapshots). The theme's accent,
  a bracket over its measured width; the bands are also bars along the top of the spectrum, with
  4.9 GHz public safety.
- **Mirror images**: the C5's image of a signal 20 dB stronger on the far side of its LO (its IQ
  imbalance leaves images 30 to 45 dB down) is never named.
- **Showing**: at most 8, FPV first, then cell, then the strongest; the labels never overlap.

Measured on 2026-11-14, from a Recon's own frames: an analog VTX on A1 (5865 MHz) a few metres
away is FPV A1 at every tuning and with either detector, and never Wi-Fi (the marks before this
called it Wi-Fi 173); with it off, the same frequency is Wi-Fi. The neighbourhood's Wi-Fi is
named where its 20 MHz bursts were clean (2.4 GHz 4, 8, 11; 5 GHz 36, 40, 48, 149, matching a
laptop's own scan), BLE on 37, 38 and 39, an 802.15.4 network on 2440 MHz left unnamed, LTE in
B1/66. Those recordings are the host test's fixtures (`test/host/fixtures/sdr`, written from raw
ESP-SDR frames), so `test/host/sdr_ident_test.cpp` checks these answers on every run.

## Sweeps

The sweep bands step the C5 across a range 40 MHz at a time at 80 MS/s, four frames a step, and
each step's middle 40 MHz (the LO's spike left out) goes into one stitched line of 1024 bins, the
strongest per bin and its share of frames over the floor. Each step goes into the line on screen
as soon as it is in (the trace runs across as the C5 steps); a pass makes the whole line, a
waterfall row, the marks and a phone line. A sweep's FFT is the smallest that still gives every
stitched bin one of its own (256 bins for the wide sweeps, 512 for the 5.8 scan and n41, 1024
for the narrow cell sweeps), so each step's frames cross the link quickly. A sweep holds one
gain across its steps (the user's, or 50 with the AGC chosen) and the band's detector (the max
for Wi-Fi, the mean for the FPV scan and ALL 5 GHZ). A step that brings nothing in 600 ms is
skipped. A bar under the spectrum shows the step being taken and a scan line runs top to bottom at
its LO (the theme's second colour, over the trace); the strip shows the pass time. Tuning by hand
(a drag) ends a sweep.

The 5.8 FPV scan steps 20 MHz (its steps overlap, so every FPV channel is within 10 MHz of a
step's LO and is identified there) and marks FPV only: no Wi-Fi, BLE or cell clutter on it. Its
hop is the user's (`sdr hop fast|normal|slow`: 4, 8 or 16 frames a step, saved): a slower hop
stays longer on each channel and names a transmitter in fewer passes. Measured on the board
2026-11-14: a pass 1.37 s at normal, about 2 s at slow.

An SDR session starts on 2.4 GHz Wi-Fi (2437 MHz, 80 MHz wide): never on a sweep saved from last
time. One started again within a minute carries on where the last was, and a place picked while
the SDR was off (`sdr band`, `freq`, `ch`) is where the next session starts.

| Sweep | Range, MHz | Steps | A pass, measured on the board |
|---|---|---|---|
| 5G WI-FI | 5150-5850 | 18 | 0.92 s |
| 5.8 FPV SCAN | 5640-5950 | 15 | 1.37 s (hop normal) |
| ALL 5 GHZ | 4730-6000 | 32 | 1.61 s |
| ALL 2.4 GHZ | 2095-2715 | 16 | 0.46 s |
| CELL 2.1 B1/66 | 2110-2200 | 3 | 0.1 s |
| CELL 2.3 B40 | 2300-2400 | 3 | 0.1 s |
| CELL 2.5 N41 | 2496-2690 | 5 | 0.22 s |

The other new presets: UNII-4 V2X (169, 173, 177 and C-V2X), 6E LOW (6E1, 6E5, 6E9) and 4.9 PUBLIC
SAFETY.

## Watching FPV

A red chip over the waterfall names the strongest FPV mark on a channel: `FPV R3 5732 WATCH`. A
tap (or `sdr watch R3`) lets the C5 go: ESP-SDR restarts into the scanner, the co-scan
(`c5_coscan.cpp`) boots C5VRX for the watch, and once it reports it is set to that channel and
held there (no hunting back to a scan). Its picture shows at half size (112 x 84) in the
bottom-right quarter over the paused spectrum. A tap on the picture opens FPV full screen; a tap
anywhere else, or a button, ends the watch and the SDR boots ESP-SDR again. The switch goes
through the scanner: a few seconds each way.

## Pluto Nano

Direct USB reception runs in the app. Earlier firmware builds had an experimental
Recon-hosted receiver. That route is disabled in the unified build. The legacy protocol
remains readable for compatibility. No Pluto power or data passes through Recon.

## The phone and desktop

The app's SDR view shows the same thing, fed over the Bluetooth console (and the desktop's link),
except that it flags one FPV mark a transmitter: of the FPV marks in `fx` closer together than 15
MHz (a transmitter's spill onto the channels round its own) only the strongest (`db`) is flagged
and alerts; marks further apart are flagged each:

- `SDR {...}`: the state: `r` (the receiver, `c5` or `pluto`), `st` (`run`, `watch`, ...), `wch` (the watched
  channel), band, channel, frequency, rate, bins, gain, detector, hold, `span` (MHz), `sw` (a
  sweep), `fx` (marks now), `pass` (a sweep's pass, ms), `hop` (the FPV scan's frames a step),
  `fpvscan` (1 while it runs), frames a second, bad frames, `dus` /
  `pus`, err. Every console line goes to the phone over Bluetooth too, so state lines are
  rationed: on a change (at most 4 a second), a new frequency at most once a second, and every
  5 s while a session is on. The Recon's own screen drives the SDR without console lines.
- `SDRS {...}`: 128 bins of the latest spectrum (power codes, half a dB a step, base64), only while
  the phone asks (`sdr stream <hz>`) and the Bluetooth queue has room; `fx` the marks
  (`{"k":"fpv","f":5732,"l":"R3","db":24,"w":16}`, kinds fpv, cell, wifi, ble; a cell mark's `l`
  is its band, `{"k":"cell","f":2145,"l":"B1/66","db":24,"w":10}`), `sw` for a sweep's line, with
  `part` while its pass fills in (the trace, not a waterfall row), `at` (the LO of the step being
  taken: the scan line) and `pms` (a pass, ms).
- `C5USE {...}`: the C5 went to the SDR or to FPV (the contest above).
- `SDRBAND {...}` per band (`sdr bands`), with `sw`, `lo`, `hi` for a sweep.
- Verbs (`sdr_link.h`): `on`, `off`, `source`, `pluto`, `band`, `bands`, `ch`, `freq`, `goto`, `step`, `rate`, `bins`, `hop`, `gain`,
  `det`, `hold`, `bw`, `stream`, `usb`, `install`, `fpv`, `retry`, `reboot`, `watch <ch>|off`. `freq`
  outside the two paths goes to the nearest edge and `step` crosses the gap; both answer with
  where they went (`OK sdr freq 2715`).

## The S3's own radio

The S3 stays the phone's Bluetooth radio. Its receiver could be a second SDR only by restarting
the S3 into ESP-SDR (from its spare slot, app1): ESP-SDR cannot be built into the Recon firmware
(it needs a radio library the Arduino 2.0.17 SDK lacks, runs its capture on a core with
interrupts off, and reserves 192 KB of SRAM where the Recon's own data sits). While it ran the S3
would not be a Recon (no screen, no Bluetooth), and the C5 would have to hold the phone's link
with the Recon's identity. The C5 covers 2.4 GHz itself, so this is not built.

Proved on a board on 2026-11-13 and kept for later (a USB SDR for Gqrx on a computer):
`firmware/esp-sdr-s3/build.sh` builds ESP-SDR for the S3 (675 KB, UART0 on the link's pins,
16 MB QIO, the Recon's partition table); written to app1 as a trial image, the S3's Arduino
2.0.17 bootloader (ESP-IDF 4.4.7) started it (ESP-IDF 6.2-dev, `INFO` `S3SDR 6 burst 16380`) and
on `REBOOT` rolled back to the Recon, the phone reconnecting with its pairing. app1 was erased
again afterwards.

## Licensing

- ESP-SDR stays a separate C5 image under GPL-3.0-or-later; the Recon's patches (REBOOT; the
  LEDs and battery) are GPL too. Before an ESP-SDR binary goes to
  anyone else, the patched source must be public (a public fork of ESPARGOS/esp-sdr with the
  patches, or the patches merged upstream). That includes the C5 factory package and any app
  that bundles `espsdr-c5.bin`.
- The S3 client, the screen and the app's view are new code from ESP-SDR's protocol documents.
- ABOUT on the Recon credits ESP-SDR (ESPARGOS, GPL-3.0) and C5VRX (Twotoz, then Konrad
  Iturbe's fork with link mode; GPL-3.0-only).

## Checked on a board (2026-11-13)

- The C5 moved to three slots with its backup first; C5VRX boots from slot 0, the scanner from 1,
  ESP-SDR from 2; leaving ESP-SDR rolls back to the scanner. The phone's Bluetooth stayed
  connected throughout (two cables), 0 drops, its pairing kept.
- ESP-SDR at 128 spectra a second on the link at 2 Mbaud; retuning every 110 ms costs it 20 %.
- Marks on real signals: Wi-Fi, Bluetooth advertising and data channels, and an analog FPV
  transmitter.
- The scroll and the shortcuts on the panel; the link starved by 40 ms redraws (fixed by
  draining it).

## Checked on a board (2026-11-14)

- The coverage above, with the board's clock harmonics, edge by edge to the MHz.
- The link's own task: the sweeps' pass times in the table above (a 5 GHz pass 2.5 s before it,
  0.92 s after), 113 spectra a second on a fixed view, bad frames near none; the state lines down
  from 4 to 8 a second to one every 5 s on a steady view.
- The marks on a neighbourhood's real signals: cell carriers (B1/66, B30, n41), Wi-Fi including
  6E1, Bluetooth; the Wi-Fi on Boscam A's frequencies marked Wi-Fi; no FPV mark anywhere (no
  transmitter on).
- The contest: `fpv stream 1` with the SDR on ends the session at once (C5USE), the SDR screen
  says FPV HAS THE C5, C5VRX starts; `sdr on` again turns the phone's video off and the SDR is back.
- Flashed three times by the routine in the flash notes (both cables, Bluetooth read before and
  after): the phone's pairing kept, no drops.

Still for a board: the panel at 80 MHz SPI (`-DLCD_SPI_HZ=80000000`; it runs at 40).
