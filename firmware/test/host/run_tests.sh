#!/usr/bin/env bash
# Host tests of the S3 firmware's own code, no hardware needed:
#   wd_log_test  the wardrive log and `wd since` (lib/oui_mesh/src/rb_wardrive.cpp), built
#                against the stand-ins in stubs/ for the Arduino core, NimBLE and ESP-IDF;
#                then every WD, WDR, WDSINCE, WDDONE and WDST line it printed is checked to
#                be JSON, and each replayed line to say exactly what its live line said.
#   det_log_test  the catch log and `det since` (lib/oui_mesh/src/rb_detlog.cpp) and the paced list
#                answers (lib/oui_mesh/src/rb_pace.cpp: alias list, faa list, dash list), against the
#                same stand-ins; then every live catch, DETR, DETSINCE, DETDONE, DETST and list line it
#                printed is checked to be JSON, and each replayed catch to say exactly what its live
#                line said.
#   sd_log_test  the card log's logic (lib/recon_shell/src/sd_log_core.cpp) against a directory
#                standing in for the card (build-host/sdcard), the card failing on purpose;
#                then its files are checked: WiGLE's header and columns, every CSV row against
#                its header, every JSONL line and every KML file.
#   sd_wake_test  the first words to the card after a start (lib/recon_shell/src/sd_wake_core.h), against a
#                card in C: just powered up with the panel's traffic heard, idle, cut off at any byte of a
#                block it sends or is given, one or a run of them, busy, or not there.
#   sd_zeros_test  runs of zero sectors written to the card at once (lib/recon_shell/src/sd_zeros_core.h):
#                a disk written through it against one written straight, read in between, the same after
#                every sync; a card that fails.
#   c5_slots_test  the C5's OTA slots as the display sees them (lib/oui_mesh/src/c5_slots.h): the
#                third slot's STATUS merged in, an image's kind, which slot each update goes to,
#                whether the image running is on trial (c5_ota.cpp holds BOOT for one).
#   c5_boot_test the C5 switching between C5VRX, the scanner and ESP-SDR (lib/recon_shell/src/
#                link_ota.h, which both share: BOOT, an update's END, the confirmation, the 3-minute
#                rollback) on a model of the two otadata entries as ESP-IDF 5.5.4 (the scanner),
#                6.0.1 (C5VRX) and the bootloader's rollback keep them, the power lost in any
#                otadata write: ESP-SDR always on trial, so every restart of it (its REBOOT, the
#                power) comes back to the image that started it; BOOT 2 among the first packets of
#                an image on trial (the C5 that came back in ESP-SDR after every restart), BOOT 2
#                again before the restart, BOOT of the running slot or another over a switch on its
#                way; random walks checked after every step. Then the display's own c5_ota.cpp
#                (test/host/c5_boot_s3.cpp) driving the C5: ESP-SDR asked for 0-2500 ms after a
#                switch, after ESP-SDR's REBOOT, after an update, each run from power-on in a process
#                of its own. The header before the fix fails it; with the C5's receiver from before
#                the fix, the display's runs pass (BOOT only to an image that answered, not on trial).
#   gps_test     the onboard GPS receiver as the C5 reads it (lib/recon_shell/src/gps_core.h) and which
#                of its fixes the display takes (lib/oui_mesh/src/gps_gate.h), on a SAM-M10Q's own
#                sentences at 9600 baud: a cold start then a fix, a line a second, each fix once and
#                aged right; a GGA, an RMC or a bit lost; lines run together or overlong; a guessed
#                fix; silence (no "no receiver" for 3 s, the rate kept); the wrong rate (found by its
#                garbage); the loop stalled 3.5 s (the newest fix, aged by what came after) and past
#                the port's buffer (never a wrong fix); a receiver that starts again; one that sends
#                GGA first; the gate's run of three, its gaps, an older C5's lines; the widest line.
#   grove_uart_test  a serial unit on the Grove port as the C5's RMT sends to it and hears it
#                (lib/recon_shell/src/grove_uart_core.h): every byte at every rate, sent and heard back
#                with the sender's clock off by up to 3 %, resting between bytes or not, a capture ending
#                on the RMT's idle; a break; the rate found from what is heard; lines as Meshtastic's
#                serial module (TEXTMSG) writes them, the sender's name and text, and a UnitV2's longer
#                ones; a long line cut into link-sized pieces between characters; text checked as UTF-8;
#                whether the unit is still there (pulled out, restarting, quiet, swapped for an I2C unit);
#                whether a line is a serial unit's TX at all, on the port's lines modelled by the
#                nanosecond: an empty port under drift, spikes, mains hum and crosstalk (never a unit,
#                the C5's output its own or left with the I2C controller as before this fix, which the
#                look as it was took for one every time), units sending text, JSON, radar frames and
#                zeros on either line (found; their RX never pulled down, low 2 us a look at most), I2C
#                pull-ups of 1 to 10 kOhm, dead looks, a slow drain, a quiet unit never flapping; MIDI's
#                rate told from one note, whatever rate it was heard at, and no other rate's text taken
#                for it; M5Stack's Unit Synth told by its wiring on leads of 10 cm to 2 m, and never on an
#                empty port, an I2C unit's or a serial unit's lines, or a weak pull-up of another board.
#   midi_core_test  MIDI on the Grove port (lib/recon_shell/src/midi_core.h): the bytes heard as whole
#                messages (running status, real-time bytes in the middle of one, system exclusive, noise),
#                what is sent, a message in words, the tempo of a clock, and the names of notes,
#                instruments and their families, drums and reverbs; and the Recon's touch keyboard and
#                drum pads (lib/recon_shell/src/midi_keys_core.h): each key and pad under a finger where
#                it is drawn, one finger and two landing, sliding and lifting at random, at any pace of
#                the loop: a key struck once, in the pass that sees it, let go once, nothing left sounding.
#   unitv2_test  M5Stack's UnitV2 camera on the Grove port (lib/recon_shell/src/unitv2_core.h): each
#                built-in function's line as its firmware prints it read for what it found, its replies
#                to a switch, the lines that are not its own (deep nesting, other units' JSON); the compact
#                line the C5 sends on, whole JSON in a link packet however much it found, a code's text
#                cut at a character and said so; 20000 lines of noise; the switch's line; the labels.
#   probe_gate_test  which Wi-Fi probe requests go to the phone at once (lib/recon_shell/src/
#                probe_gate.h): a device's first ask for each network straight away, the same ask
#                once a minute, nothing while the Bluetooth link has a backlog, a set's ways full;
#                a crowd's every pair at its first probe, each at most once a minute. The Recon's
#                C5 side: its PROBE packet, its 2 s hold on a burst's repeats, a crowd through both.
#   netcheck_test  FREEDRIVER's pure parts (lib/recon_shell/src/netcheck_core.h): beacons read for an open
#                network, its channel (on 5 GHz too) and its Interworking element (WEP, WPA, WPA2, OWE and
#                hidden ones not taken); the open networks heard and the checks done; the next to check
#                (strongest first; one whose beacon does not vouch for the internet after those, then a
#                portal its beacon names, another access point of a name just checked last); which failed
#                joins are tried again, what one does not undo; the random name each join gives; how long
#                each step may take standing and at every speed, and what a check cut short on the move says
#                and is worth; the listen before a join; the scan's turn between checks, longer beside a
#                wardrive, short after a network no longer heard; DNS questions and answers (compression,
#                CNAMEs, no such name, loops); HTTP heads; the hosts redirects and portal pages name; each
#                page's verdicts, half a page telling nothing, and what the three come to for every answer;
#                why a join failed, in words; the C5's lines, whole JSON under 255 bytes at their longest
#                (read back as JSON here); the screen's order; which access points are one network.
#   freedriver_ask_test  FREEDRIVER on the display (the real freedriver.cpp), the C5's lines made by its own
#                code. What it asks: the check's flag only after `net on` or its button, never at a start,
#                from the screen, the app's page or a setting, and not while the C5 has another job; off told
#                at once; CHECK NOW asks for that one network alone, until its result, 20 s at most, CHECK
#                left as it is; the screen and the app's page only listen, for as long as they are open;
#                with neither open, or a wardrive on, the checks run beside the rest (it keeps most of the
#                time); how fast we move, in every ask; which module has the C5 while no check can run, on the
#                screen and to the phone, and why a press came to nothing;
#                nobody looking, nothing is asked; a C5 from before FREEDRIVER is asked nothing, its check
#                never on, and the header says UPDATE THE C5. What it makes of the answers: each step and
#                result as it is, the access points of one name one network and one find, what was found
#                left by a later try that did not get on, one cut short on the move no answer of the
#                network's, the C5's own failures said as its own, the one
#                being tried kept in a full table, no name in `net log`; every line for the phone read back
#                as JSON here.
#   fd_pins_test  FREEDRIVER's networks on the map (lib/recon_shell/src/fd_pins_core.c): the pins of one
#                place round it side by side, the best nearest, no two touching nor over this Recon's own
#                mark; the same marks wherever the map is and however the networks come in; what a tap is
#                on; the names whole, clear of every pin and each other; the buttons' walk once a lap.
#   ms_time_test the waits on a unit left running (lib/recon_shell/src/ms_time.h): a time set a bounded
#                while ahead is ahead until then and over from then on, past 24.8 days (where a signed
#                difference reads it as ahead again) and across the clock's wrap at 49.7; how long ago.
#                And no `now | 1` in the display's code or the C5's: such a time is a millisecond ahead of every even
#                now, so what it holds is over as it begins (ms_stamp instead).
#   link_frame_test  the C5's FPV video as the display takes it in (lib/recon_shell/src/
#                link_frame_core.h), the link read whole each pass: several frames in one pass (the
#                newest whole frame shown, never part of the next), an INFO lost, rows lost or not
#                decoding (the row shown before stays), one buffer only, no picture; every INFO in
#                turn for the FPV screen, a full queue, ones a second stale behind a newer one; and a
#                lossy link against a model of the screen, the picture still between frames.
#   hl_sniff_core_test  the OUI SPY board's own 2.4 GHz sniffing (lib/recon_shell/src/hl_sniff_core.h,
#                hl_sniff.cpp) and FOXHUNTER on its Wi-Fi: the hop and whose plan keeps the radio (the
#                same as before for every plan without FOXHUNTER); a frame the target sent (address 2:
#                beacons, probes, data; never control frames or frames sent to it); the channel a beacon
#                names, cut at every length; looked for on every channel, an access point's channel at
#                once, a station's loudest after a sweep, nothing counted off its channel, looked for
#                again after 20 s, a BLE target left to the BLE scan; a probe hunt (a network's requests,
#                whoever sent them) on the same channel state: Wi-Fi's from the start, its loudest channel
#                held 60 s with none there, each hunt's time set when it starts; then the board's loop with
#                the mesh's visits against an access point that moves, a streaming phone, a probing phone,
#                and a phone asking for a network with a new address each scan, hunted by the network (held
#                on one channel through its scans, looked for again 60 s after it went quiet).
#   radio_share_test  who has the S3's radio, the mesh or a capture (lib/oui_mesh/src/radio_share.h,
#                rb_mesh.cpp's arbiter), a board's loop: with no capture (the mesh's own signal tap
#                holding promiscuous mode) on the mesh's channel all the time, where taking the tap for
#                a capture left it there 15 %; a capture hopping 13 channels visited every second, never
#                away longer; a capture that stops: back the next pass, its channel forgotten; urgent
#                work holds a visit 10 s at most, TALK while it talks; a hop during a visit waits.
#   flood_core_test  the ESP-NOW mesh's flood rules (lib/oui_mesh/src/flood_core.h, which mesh.cpp runs): the
#                duplicate cache (copies counted, its window, a full table, millis()'s wrap), the hop limit,
#                the managed flood's waits and drops; then meshes on the host: a chain (the hop limit, each
#                node and a mesh detect's phone feed taking each frame once), 30 nodes in range of each
#                other (every frame everywhere, no storm), a lossy 6 x 6 grid, and what a Remote ID scan's share
#                of the radio costs one-shot frames (drones, readings) on a 4 x 4 grid.
#   usb_link_test  a mesh detect on a Recon's USB-C (lib/recon_shell/src/usb_link_core.h): frames and hellos there and
#                back, between console lines cut at every byte, damaged bytes (no wrong frame ever out), the Recon's
#                asks and lost link, the node's hold and unplug, each frame taken once from the air and the cable.
#   pluto_core_test  a PlutoSDR on a Recon's USB-C (lib/recon_shell/src/pluto_core.h) against a made-up one
#                (fake_pluto.h: iiod's protocol over USB packets, its radio, carriers on the air): its interface found,
#                the spectrum against a plain transform, its transmitter off first and never on, each burst of the
#                tuning asked for, unplugged at every transfer, hung or talking garbage at every command.
#   usb_host_test  the display's USB-C itself (lib/recon_shell/src/usb_host_link.cpp and pluto_link.cpp) on a made-up
#                port (usb_sim/: ESP-IDF's host library with its own order of events, FreeRTOS tasks drawn from a seed,
#                a clock): a Pluto, a mesh detect and other things plugged in and pulled in any order and at every
#                transfer, a Pluto swapped for another unseen, hung, starting; no task, no RAM, no library; the port
#                taken only with no computer on it and given back to the console, never with a device half set up.
#   sdr_link_test  the SDR's service (lib/recon_shell/src/sdr_link.cpp) with both its receivers: the C5 with the
#                simulated ESP-SDR (fake_espsdr.h) at the end of the board's link, a Pluto on the made-up USB-C: the
#                carrier in its column of the picture and of the phone's lines, the scroll, the sweeps, a unit that
#                hears less, one receiver for the other at any moment, the C5 never asked for anything for the Pluto
#                and back on its scanner, what is kept in NVS, and all of it at random.
#   feed_links_test  the feed through the real lib/recon_link/src/rb_out.cpp: USB and Bluetooth at once byte for byte,
#                either alone, a stalled desktop, a Recon's frames on USB alone with the lines whole between them.
#   mesh_txctr_test  the fleet key's send counter (lib/oui_mesh/src/mesh_txctr.h) against the nodes'
#                replay check: after a RESET ALL, or a restart with NVS too full to save it, the old
#                counter is refused (back porch solar, 2026-11-19), the new one is taken; months of
#                commands, restarts, rebuilds, resets and wrong clocks: never refused without a reset,
#                nor after one once the clock is set; with NVS full, only before the clock is set.
#   fleet_key_test  a fleet key made at random and a typed one's strength (lib/oui_mesh/src/
#                fleet_key.h): a made key's shape, every one of its 250 bits used, what counts as
#                made; typed keys weak (words, runs, short) and strong.
#   dash_track_test  a drone's path on the Recon's own map (lib/oui_mesh/src/dash_track.h): the whole
#                flight (the map kept the last 24 points), 3 m between points, a new flight after
#                5 min with no fix, another node's late report of an older fix held back, unseen
#                stretches marked, thinned past its room from the old end, never cut.
#   map_fx_test  the MAP's places in world pixels, 8 bits of fraction (lib/recon_shell/src/map_fx.h):
#                a wardriven device's packed place lands on the pixel the full arithmetic puts it on,
#                at every zoom.
#   map_proj_test  the MAP's quick projection for a frame (lib/recon_shell/src/map_proj.h) against the
#                full one: places about the view at zooms 2 to 22 on the same pixel (or the next),
#                off the screen on the same side, past its band through the full one.
#   map_dots_test  the MAP's wardriven devices as dots (lib/recon_shell/src/map_dots.h), newest first,
#                each pixel once: the same canvas as the discs it replaced, pixel for pixel.
#   lcd_rows_test  what of a canvas goes to the panel (lib/recon_shell/src/lcd_rows.h), as the MAP's
#                frames go: the bands sent make the panel the canvas, pixel for pixel, for a map that
#                moved, dots, single pixels, a new screen and nothing changed; only what changed goes.
#   dash_link_test  one drone heard on several radios (lib/oui_mesh/src/dash_link.h,
#                lib/recon_shell/src/rid_serial.h): the IDs that make two drones one (a CTA-2063-A
#                serial, never a CAA registration or a made-up number), the linked addresses, the
#                RID-<serial> network names the C5 reads as a drone.
#   dash_drone_test  the DASH app's drones (lib/oui_mesh/src/rb_dash.cpp) fed the mesh's wire bodies:
#                a drone on its Bluetooth Remote ID and a RID-<serial> network is one drone, an
#                address heard before its ID folds in with its path, reports from a linked address
#                land on it, a CAA registration or two serials stay two, one that is none (a
#                DroneScout bridge) forgotten with its path; the sanitizer watches every path
#                through the folds.
#   sdr_marks_test  the SDR's marks (lib/recon_shell/src/sdr_marks.c): kept between the identifier's
#                windows, one a carrier, their order; the channel names.
#   sdr_ident_test  the SDR's signal identification (lib/recon_shell/src/sdr_ident.c) on real signals
#                recorded from a Recon's C5 (test/host/fixtures/sdr): an analog FPV transmitter is
#                FPV and never Wi-Fi, Wi-Fi, BLE advertising, an 802.15.4 network (never BLE), LTE.
#   sdr_proto_test  the ESP-SDR client (lib/recon_shell/src/sdr_proto.c, sdr_client.c,
#                sdr_bands.c) against a simulated ESP-SDR: replies, SPEC streams, DATA
#                payloads, CRC failures, lost bytes, the lease, REBOOT; and the Recon's own
#                build (FX BAT): the lights' FX lines at every turn of a session and through a
#                stream, BAT lines between records and before replies; with the address and
#                undefined-behaviour sanitizers where the compiler has them.
#   rid_test     the Recon's drone reports (lib/oui_mesh/src/rid.cpp) on real Remote ID encodings: a line
#                for each fix of a drone sending once a second within a loop pass, none for the adverts
#                between; one sending ten a second a line every 400 ms with its newest fix; a hovering one
#                every 2 s; a node's report, its copy and its repeats one line; the fleet's extension in
#                every line and report; the hold-back under a louder node; the C5's drones; a DroneScout
#                bridge's own Remote ID a detection, never a drone, the drones it relays drones. Every RID
#                line it printed is checked to be JSON.
#   code_seq_test  SETTINGS > CODE's presses in order (lib/recon_shell/src/code_seq.c): each key
#                of the code in turn is right (it lights red), a wrong one starts it again.
#   numpad_test  the number pad a frequency is typed on (lib/recon_shell/src/numpad_core.h): a phone's
#                order on the right above the bottom bar, every pixel of a key its own, CANCEL on the left,
#                nothing on the bar; the number it opens with picked (a digit replaces it, DEL keeps the
#                rest), full takes no more; random runs against a model.
#   ble_pin_test  the PIN a phone types to pair (lib/recon_link/src/ble_pin_core.h): six digits, not
#                starting with 0; the owner's own asked for while one is set, held after three wrong
#                tries (a PIN that stays the same is learned a bit a try), asked for again once a phone
#                pairs or it is set again.
#   map_text_test  the map's outlined text (lib/recon_shell/src/map_text_core.c), each pixel worked out once:
#                pixel for pixel the nine draws of shell.cpp's shell_text_to (cut from it) it stands for, every
#                character, on any background and over each edge of the map, nothing outside it touched.
#   drone_pick_test  SKY SPY's drones on the map (lib/recon_shell/src/drone_pick_core.c): live as SKY
#                SPY's header counts it (60 s), its list's order across the clock's wrap, the drone the
#                map opens on, next and previous round the ends from a drone gone quiet or gone; the
#                band's lines for every case, whole at its width and never cut.
#   mcp_grants_test  what MCP may run (lib/recon_shell/src/mcp_grants.c): every console command's
#                grants against test/host/fixtures/mcp_needs.tsv, the same file the phone app's
#                reconCommandNeeds is checked against (app/test/mcp_needs_test.dart); the tools'
#                needs, the missing grants' labels and the `MCP {...}` line's JSON. mcp_bridge_needs:
#                the same rows against the desktop bridge's copy (tools/ouispy_mcp_bridge.py).
#   cap_del_test  `capdel *`'s card part (lib/recon_shell/src/cap_del.c) on a folder standing in
#                for the card: every capture capfiles lists removed a few a pass and nothing else,
#                the file being written kept and named, one gone already, one refused, the card
#                pulled half way; its CAPDEL lines JSON at every buffer size, never past the end.
#   sd_fmt_test  FORMAT CARD's pure part (lib/recon_shell/src/sd_fmt_core.h): the layout of a card of
#                any size from 64 MB to 2 TB by FatFs's own rules and on 4 MB lines, what is cleared, the
#                ten sectors in their order over a card that was exFAT, a Mac's or full of files, cut off
#                after every step; what is on a card before; every word whole in the lines of its button.
#   sd_fmt_card_test  FORMAT CARD as it runs (lib/recon_shell/src/sd_fmt.cpp, the mount's hooks cut from
#                map_tiles.cpp) on a card that is only here, in simulated time: pulled out at every
#                command and put back or not, another card put in, locked, worn out, slow, silent, a capture
#                running, no memory; the bus never used without its lock, the loop and the display never
#                kept waiting long; then every SDFMT line it printed is checked to be JSON.
#   app_stick_test  the Recon as a USB stick with the phone app on it (lib/recon_shell/src/app_stick_core.h):
#                the made-up stick read by the rules of FAT32 for files of 1 byte to 512 MB, then by this
#                computer's own check of a disk, which finds nothing to mend (a radio would not open it
#                otherwise); the file's pieces on a card, a broken table, a card that does not read; reading
#                ahead against a radio that jumps about; how much has gone out, and the screen's words; which
#                file on the card is the app; when the stick is over by itself.
#   car_mode_test  CAR MODE's plugging in again for a car's radio (lib/recon_shell/src/car_mode_core.h): its
#                three times, once more when the app that was open is gone, never while it is open, nothing while the
#                switch is off; how the Recon knows that somebody reads its port.
#   det_preset_test  the Detector's presets (lib/blue_modes/src/det_presets.h): a first run's
#                defaults, a preset on by its own signatures (AXON and POLICE share two), one turned
#                off keeping what another still on needs, ALL ON / ALL OFF, the other filters, old
#                OUIs saved without colons, no change while the scan refuses to stop.
#   det_alias_test  the Detector's device names (lib/blue_modes/src/raw/detector.cpp, its own code
#                taken out of the file as it is): 32 at most, a new one past them refused with
#                nothing written, a rename or a clear always taken (the MAC written either way), a
#                cleared name's NVS keys given back, an older list past the cap kept whole.
#   det_kind_test  what a detection is (lib/oui_mesh/src/det_kind.c), for the lists of one kind:
#                Axon devices by Axon's registered identifiers (never a FOXHUNTER target, a
#                Flock-You hit, or a maker's 128-bit UUID that holds FE6C), Flock-You's, the fox's,
#                trackers and Meshtastic nodes by the signatures that caught them.
#   det_sig_test  the Detector's signatures read from an advert's bytes (lib/blue_modes/src/det_sig.c):
#                service UUIDs in lists and Service Data, 128-bit UUIDs as sent, company data under
#                a mask, Google's Find Hub frame (never Eddystone's, never a phone's), name patterns;
#                on Find My, SmartTag, Tile, Find Hub, Eddystone, Meshtastic and DULT adverts.
#   scan_pend_test  the scan responses an active BLE scan waits for (lib/recon_link/src/scan_pend.c):
#                waits begun, answered, ended oldest first or for room, a wrapping clock; then a
#                model of NimBLE-Arduino's scan results fed rotating addresses that answer sometimes
#                or never: alone it keeps more and more of them, with the table never over SP_N.
#   mic_dsp_test  the MIC module's signal processing (lib/recon_shell/src/mic_dsp.c): the FFT
#                against a plain DFT, a sine's level and bin, a rotor-like harmonic comb, the
#                silence floor, the DC blocker, the scope's trigger, bins folded to columns.
#   mic_rotor_test  the MIC module's rotor mark (lib/recon_shell/src/mic_rotor.c), fed as the Recon
#                feeds it: quads near and far and a fan marked at their blade-pass; mains hum,
#                an engine, ten made-up talkers, a melody, beeps and a quiet room never; the hold.
#   pkt_line_test  the capture's PKT lines (lib/recon_shell/src/pkt_line.h): a Bluetooth packet's line
#                with its kind, address, name (its own, or the one its sender gave before) and bytes,
#                JSON whatever the name holds, torn structures, 255-byte extended adverts, every
#                buffer size from 1 to 420 without a byte past the end; pkt_add's clamp.
#   pkt_share_test  the capture's lines shared out between the radios (lib/recon_shell/src/pkt_share.h):
#                a busy Bluetooth leaves Wi-Fi and a rare Zigbee frame theirs, never more than the
#                rate; the names its Bluetooth senders gave, by address.
#   btle_ll_test  a Bluetooth packet in a capture file (lib/oui_mesh/src/btle_ll.h): its bytes, its
#                kinds and its checksum as Wireshark has them, a directed advert cut short.
#   siggen_test  SIGGEN's rules (lib/recon_shell/src/siggen_core.h): the Wi-Fi and BLE channel
#                grids and nothing off them, the check the C5 runs on every wish, the RF test
#                API's power numbers held inside the range the C5's library handles without
#                wrapping to more power, the console's words, the least power on open and on a
#                kind change, random taps never making a refused wish, the wish over the link.
#   map_pack_test  a tile's place in a map pack's index (lib/recon_shell/src/map_pack_core.h), each block's
#                first key read off the card only when a search asks for it: every tile of packs made at
#                random found in its own block, the same one as a search over all of them read beforehand,
#                in 8 reads at most and none for the tile beside it; a failed read said and asked again.
#   boot_art_test  the boot clip (lib/recon_shell/src/boot_art_data.h): every frame a whole baseline JPEG
#                of the panel's size, 4:2:0, no restart interval; and its decoder (clip_jpg.h), every
#                pixel of every frame within 2.5 of 255 of an exact one, frames cut short or wrong.
#   boot_chime_test  the power-up chime (lib/recon_shell/src/boot_chime_core.c): three notes rising,
#                a major triad ending held on the piezo's resonance, about half a second, the motor's
#                pulses whole and its gaps felt; the boot's timeline in words (the clip, the menu's
#                draw after it, the chime's first note and pulse, anything heard or felt before the
#                chime caught and placed, GPIO41 as found), cut short safely in any room.
#   reboot_hold_test  USR1 held 5 s restarts the Recon (lib/recon_shell/src/reboot_hold_core.c),
#                looked at every 50 ms as shell.cpp's timer does, now and then late: a press of 5 s
#                restarts as it is let go (or 3 s on if still held), never sooner, once; a shorter
#                one does nothing; the countdown 3, 2, 1 from 2 s; a button down since power-on
#                never restarts; a press that keyed TALK never counts; millis() wrapping mid-press.
#   button_core_test  the two buttons (lib/recon_shell/src/button_core.c), looked at every 5 ms and in
#                slow 40 ms passes: a press held back BTN_DOUBLE_MS, then once; uibtn's double and a
#                finger's a double only, its first never a press; presses further apart two, none
#                lost to a late look; a hold, a press then a hold (the press first); spent presses;
#                the other button letting a held-back press go; bounces; millis() wrapping. As the
#                shell reads them: a sampler every 5 ms (btn_log_put) and the looks a pass takes
#                (btn_looks) give the same in passes of 1 ms to 1 s (a running mode's delay(100) lost
#                the double before), a pass stalled 2 s keeps its double, the log overrun recovers.
#   chat_test    CHAT's message (lib/recon_shell/src/chat_core.c): built and read back, the longest
#                within a sealed mesh frame, the copies kept once, JSON escaping with UTF-8 kept.
#   chat_svc_test  chat.cpp itself as board B (test/host/chat_stub stands in for the Arduino core, NVS,
#                SPIFFS and the mesh; the other boards played with chat_core): DMs and groups sealed, the
#                keys kept and read back (a copy cut short), and every way a fleet board outside a
#                conversation was found to get in, cut it off or wear it out, each refused (see its head).
#   mlkem_test   ML-KEM-768 (lib/recon_shell/src/mlkem768.c, FIPS 203) against OpenSSL's: SHA3 and SHAKE at
#                every length, the NTT against schoolbook multiplication, every compression against exact
#                rounding, keys, ciphertexts and secrets byte for byte, broken ciphertexts' rejection
#                secrets, FIPS 203's modulus and hash checks, the board's fixed vector still OpenSSL's.
#   chat_pq_test a DM's post-quantum key (lib/recon_shell/src/chat_pq.c: ML-KEM-768 over the X25519 key),
#                boards against each other on a simulated mesh: one key at both ends at up to 40% of frames
#                lost (copies, changed bytes too), both beginning at once, a board restarting, away, from
#                before ML-KEM (asked once, K0 alone a while, never a stream of offers), keys made new by
#                time and by use, confirms lost, forged and played-back frames taken for nothing, seven
#                boards every pair at once, places for exchanges run out; nothing secret left in RAM after.
#   fox_track_test  the fox track (lib/recon_shell/src/fox_track_core.c, fox_track.cpp, with the paced
#                lists of lib/oui_mesh/src/rb_pace.cpp): a second's readings averaged in mW, the strongest,
#                how many; an hour's ring wrapping, the index going on through hunts; a second with no fix
#                counted, not kept; the hot spot over 2 s either side (a broad peak, not one lucky second),
#                the centroid within 6 dB; the grid fit landing on made-up targets in a walk, past it and too
#                far to tell, a slice at a time; FOXPT, the OK line and positions exactly as %.7f prints
#                them; `fox track` with no hunt, its pages, clear, new targets, FPV's and the SDR's hunts,
#                usage, paced over Bluetooth; a probe hunt on the board (lib/recon_shell/src/fox_probe.cpp):
#                a hunt of its own, its requests the track's "probe" points alone, each counted a FOXPROBE
#                line and a reading of Foxhunter's signal, the board's 2 s hold a device, another name or
#                a wildcard nothing, its channel for a minute (the Recon's C5's); then every FOXPT, FOXEST and FOXPROBE line
#                it printed is checked to be JSON with its keys in order, its numbers of their kind.
#   fox_probe_test  a probe hunt's plain C (lib/recon_shell/src/fox_probe_core.c): the name from text
#                (1 to 32 bytes, spaces kept) and from hex, matched exactly (case, length; never a
#                wildcard), in JSON (UTF-8 kept, control bytes and bytes that are not UTF-8 escaped)
#                read back by a strict reader at every buffer size, on the panel and the OK line, the
#                hunt's key (one a name, never a MAC); FOXPROBE and the FOX line exactly, with and without
#                a probe hunt, cut short at every size; a probe request's reading in the track as
#                "probe"; then every line it wrote is read back with Python's json, keys in order.
#   ride_test    the nodes riding with a board (lib/oui_mesh/src/ride_core.c): a POS body with its riders
#                built and read back, an older board's body, padding and a cut one read as none, node ids,
#                the list's add and del (no doubles, never itself, RIDE_MAX at most), the kept copy.
#   sense_test   a mesh sensor's readings (lib/oui_mesh/src/sense_core.c, MESH_T_SENSE) and the Seeed
#                MR60BHA2 radar's UART frames (sensor-node/src/mr60_core.c): the text a board prints as it
#                is (printable, no backslash, quotes paired, brackets balanced, none of the line's own
#                keys, within its size), a body packed and printed back, cut short, padded, of another
#                version; the radar's frames a byte at a time through noise, false starts and bad
#                checksums, each reading in its units, nobody clearing the rest, NaN and wild numbers
#                left out, stale readings dropped, someone there only once they agree (walked in, or
#                their heart and breathing close by; never its word or its rates alone, nothing in its
#                first seconds), the gate on top of that; then every SENSE line read back with
#                Python's json.
#                And sense_store (lib/oui_mesh/src/sense_store.c, the Recon's PRESENCE screen): each
#                sensor's newest readings, a stale one cleared, its kind and cone kept, when someone
#                came or went, the oldest pushed out by a ninth sensor, live 45 s across a wrap.
#                And the radar kit on a Recon's Grove port (lib/oui_mesh/src/grove_radar.h): the block it
#                packs from what its radar says, as fresh as its SENSE text, read back whole, any byte
#                wrong or an empty read refused, numbers held to the block's ends.
#   mr60_agree_test  no false someone from the radar kit (sensor-node/src/mr60_core.h, "The agreement";
#                the user: "we can have no false positives on mmwave detection"): a simulated MR60BHA2
#                replayed through the kit's parser, 10 min a run, 10 runs a room: empty, its word
#                blipping, fans (garbage vitals, a steady beat, oscillating), a curtain in a draught and
#                in gusts, ghosts hopping and still, its own start, vitals alone, a dropped link, its
#                word stuck on, its slower pace, the kit's loop held up (its frames read in one go,
#                its buffer full): no someone, no alert, nobody reported; real people walking in at
#                1, 0.5 and 0.3 m/s, crossing, noisy placings, arm swing, two at once, beside a fan,
#                sitting since before it started, still 3 m off, through ghosts, the kit held up: each
#                caught once within its bound (the time to catch printed), held while there, gone
#                within MR60_LOSE_MS of the last placing; its first 5 s, and 5 s after a dropped link:
#                nothing. "stress" as its argument: 100 runs each; "soak N": the rooms, N runs each.
#   bridge_core_test  the mesh detect's Meshtastic side (lib/oui_mesh/src/bridge_core.c, meshbridge/): its
#                E, R and S lines (and the dashboard's B lines) read back exactly, never over a text message's
#                200 bytes, a cut or garbled line giving nothing; nothing that came over LoRa sent back (a
#                detection, a drone, a sensor's readings; a desc saying LORA; a report another bridge put in);
#                a device's update not resent within a minute, a new sighting always; one message a gap,
#                drones first, then new detections, sensors, updates; several bridges on one mesh putting a
#                LoRa line in once; then two meshes joined by LoRa: everything one makes reaches the other's
#                Recon once, nothing comes back, with and without a lossy LoRa.
#   tracker_test the motion tracker screen (lib/recon_shell/src/tracker_core.c, SENSORS with the radar
#                kit on the Grove port): the picture's colours where it has them, at its own size and
#                on the Recon's, the people placed by the radar's metres, the wave's reach, the notch's
#                metres, the pulse quicker as they close. TRACKER_PNG_DIR: its pictures, as PPM.
#   radar_array_test  radar arrays (lib/recon_shell/src/radar_array_core.c, PRESENCE's round view): each
#                radar's placings turned by its facing into the array's frame (every facing, every place:
#                the same range, the bearing turned); one person placed by two radars at the same time and
#                place one dot, never two of one radar's people in one, never a chain run together, a walk
#                round a four-radar mount one dot all the way and two people always two; the arrays' lines
#                (`rarray set`) read and written, bad ones refused; their NVS block read back, cut or junk
#                ones refused with the arrays left as they were. The round motion tracker for an array
#                (array_tracker_core.c): the rings all round, a mark where each radar faces, people placed by
#                their metres (past the reach on the rim), unlit ones not drawn, the wave's ring all round;
#                the rectangles it sends make the next frame exactly, under half the screen a frame.
#                ARRAY_TRACKER_PNG_DIR: its pictures, as PPM.
#   hdg_test     the HDG line, which way the Recon points for the app's map (lib/recon_shell/src/
#                hdg_core.c): angles rounded to a tenth within one turn (359.96 reads 0.0, never 360.0
#                or -0.0, a running count of turns either way), deg null until north is known, north
#                walk, set or none and its age in whole seconds (-1 with none), still; cut short at every
#                buffer size without a byte past the end; every line, over a sweep of headings, offsets
#                and states, read as JSON with its five keys in order and its angles within half a tenth;
#                then the lines it wrote are read back with Python's json, keys in order, no position.
#   north_test   true north from a few steps of steady walking (lib/recon_shell/src/north_core.c), looked
#                at 10 times a second through made-up walks with noise, on the phone's GPS and on the
#                Recon's onboard receiver alone (the same rule): a steady walk learns in 4.5 to 6 s and
#                again every 4.5 s or more, each within 4 deg of the truth (around north too, the yaw many
#                turns along, the gyro drifting), a noiseless one exactly; standing, a slow walk, spins,
#                a curve, a weaving course, no course, a poor fix, fixes that stop and too few never;
#                after a turn nothing until a new steady run; a stalled loop starts a new run.
#   talk_test    TALK's arithmetic (lib/recon_shell/src/talk_core.c): IMA ADPCM bit for bit against
#                Python's audioop, the 40 ms voice frame against the mesh's 250-byte sealed size, the
#                32 to 8 kHz decimator, the TX levelling and gate, the floor (busy, collisions), and a
#                voice end to end with lost frames, each decoded alone; the 32 to 16 kHz one, and the chain
#                at 16 kHz that Opus gets: rooms from quiet to loud with words in them and with nobody.
#   piezo_voice_test  what TALK hears out of the Recon's own beeper (lib/recon_shell/src/piezo_voice.cpp, whole, with
#                piezo_voice_core.c, voice_net.c, talk_core.c and lib/opus_dec; its task, the I2S port, the beeper's gate, the clock and
#                the memory the test's, test/host/voice_stub): the bits on the pin and what a model of the beeper makes of
#                them. An over begun in time, its wave as worked out another way; frames mixed up, twice or late, bit for
#                bit the same; lost ones bridged, the time kept; the Recon's own notes and the BUZZER switch over it at
#                once, then on from where it was; the pin never changing hands but low; the apps' voices (Opus, packets of
#                the app's own coder, test/host/opus_voice), lost ones out of the next one, broken and random ones; a low
#                voice moved up and a high one left, whose it is known again at his next over; with the net in it; the
#                task, the port and every byte given back, with no port, no task and no memory too; the console's `voice`;
#                all of it at random for minutes.
#   voice_net_test  what makes a voice readable out of the beeper (lib/recon_shell/src/voice_net.c, whole): its transform,
#                its bands, its gains and its cut against plain sums, the net against the one that was learned
#                (tools/voice_net; voice_net_want.h is what that one says to the test's own sound).
#   talk_voice_test  who says a voice that comes in over TALK (lib/recon_shell/src/talk.cpp, whole, with talk_core.c;
#                the radio, the chat, the beeper's player and the app's link the test's, test/host/talk_stub and
#                back_walk/inc): the Recon's beeper with no app, the app alone while one listens, both when it says it
#                is quiet, one taking over from the other in the middle of an over; VOICE, the BUZZER, the boot clip and
#                the sound key; a direct message's; a press in the middle of it; the microphone off while it is said;
#                the chirps before and after it.
#   opus_enc_test  Opus's encoder as the Recon has it (lib/opus_enc), read back by its decoder (lib/opus_dec): in doubles
#                byte for byte the app's packets (test/host/opus_voice); as the board's, in floats, the voice at every
#                complexity, one packet in seven lost, never over 160 bytes whatever it is given.
#   talk_opus_test  this Recon's own microphone over TALK as Opus (lib/recon_shell/src/talk.cpp and talk_opus.cpp, whole, with
#                talk_core.c and lib/opus_enc; the encoder's task, the time a packet takes, the memory, the radio and the
#                beeper the test's, test/host/opus_stub and talk_stub): overs of any length as the apps' frames are, all of
#                the voice in them; in a conversation; with no memory for it, slow, stuck, switched off: ADPCM, never a
#                silent over; every byte given back; all of it at random for minutes.
#   mesh_ota_test  firmware updates over the mesh (lib/oui_mesh/src/mesh_ota.cpp), a home and a node
#                each running that file (built into a namespace each, test/host/ota_stubs standing in
#                for ESP-IDF's OTA, NVS and SHA-256; the node after its restart a third, its NVS kept)
#                over a modelled Long Range channel with loss each way:
#                the image byte for byte; a clean link in the first pass's time; a third lost on the
#                way out in that time over 0.68; the link of 2026-12-05 (a third out, 90 % of reports
#                lost back), 95 % back, back in bursts and late relayed reports, each finished in
#                times the sender of then never came near, never over 60 polls in a second, nor
#                from a home looping every 2 ms; one byte to a short last chunk; every DONE before
#                the restart lost: done once the node is back (a C5 image: once its 2.5 s are over),
#                only to its home's polls for that session, for a minute; the old image kept, the
#                node never back, the node gone, fwabort and no answer each ending with its own
#                words; every OTA line JSON with the app's keys, pct never going back.
#   batt_test    the battery (lib/recon_shell/src/batt_core.c) on a simulated board read by both chips
#                (the S3's own GPIO10 divider every 125 ms and the C5's BAT line): the cell's voltage
#                under load, noise and dips, the chargers' lift, the switch off (the chargers' output
#                hunting on the pad, fast or slow), a hand-built board with no cell: the % on the
#                battery through an hour; plugged and pulled each way timed (a computer, a wall
#                charger, a weak and a sagging port, a charge-only cable, a nearly full cell, the C5's
#                port, put back, a C5 image switch, a display restart), loads told of and not never a
#                charger or a pull, `bat log`; a charge to full never going back; a heavy load's sag
#                and its going, told or not, and the cell creeping back after it, never a charger,
#                while a charger plugged in under a load is one; a cell learned and forgotten
#                (`bat none`, `bat fitted`), the S3's reading used unless it floats, hunts or the
#                display's switch is off, the reading held while the C5 runs the SDR, stale ones dropped.
#   fx_test      the NeoPixels' looks and lights (lib/recon_shell/src/fx_core.h, run on the C5): every
#                pattern at every level never over its peak, dark only when off, periodic; front and back
#                their own; fades without a jump; one-shot lights in order and by priority; the wire's
#                scene and event packed and read back, bad ones refused; a screen's own colour streaming
#                in every 400 ms (the thermal camera's hottest pixel) gliding, never stepping.
#   feedback_test  what the lights and motor do (lib/recon_shell/src/feedback_core.c): a look for every
#                screen in each of the 12 themes (clean vivid colours, front and back their own), touches
#                short and subtle, each kind of detection its own light and buzz, one every 3 s at most;
#                FREEDRIVER's find its own green look, told from every detection.
#   torch_test   FLASHLIGHT (lib/recon_shell/src/torch_core.c): ten levels from 1 of 255 to 255 in even
#                steps of lightness (CIE L*), white and red; the C5 told at once of a new colour or image,
#                again every second while lit, black once; ten minutes of the shell's passes through a
#                model of the C5's hold (LINK_TORCH_HOLD_MS), lit throughout with every second resend lost;
#                the LED switch off while lit black at once and nothing more, on again lit at once.
#   fox_feel_test  FOXHUNTER's spin sweep felt and shown, and WARDRIVE's lights (hold_core.c,
#                fox_feel_core.c, feedback_core.c): the motor's hum from where an ERM turns to the level's
#                duty, never over 80 %, a kick from rest, a smooth slew; pulses on the strongest spot at
#                their rhythm, counted with the motor off too; a lease that leaves it off, a buzz taking
#                over and the hold back after it; the level where the Recon points from the sweep's floor
#                to its peak, the spot within 5 deg held to 12; the lights cold to hot, never a
#                detection's colour, flashing in step with the motor through the C5's engine; WARDRIVE's
#                states in every theme, a find's glint over the touches and under every detection.
#   buzz_test    the BUZZER switch and the one gate every sound of the piezo goes through (lib/oui_mesh/src/
#                rb_buzz.cpp), against a model of the S3's LEDC, the GPIO matrix, the esp_timer task and NVS
#                (test/host/buzz_stub) with Arduino 2.0.17's own LEDC calls over it: the switch saved, read
#                once, a failed save said; each call the modes make the core's own while on, silent muted with
#                its timer still set up, other channels and pins straight through; a mute silent at once and
#                the next write sounding after; the shells' notes (afresh or the divider, the pin taken back);
#                a mode's own timer back for its duty after a shell note (the Detector's 8 bits, IDF's, tone()'s);
#                tone() and noTone() as the core plays them (Sky Spy's tune, its beeps, Flock-You's blips),
#                muted keeping their times, a mode's stop, a full queue; then every order of each kind of write
#                against a mute, an unmute, and both, and of a mode's beep against a shell note, two tasks
#                switched at every call of the model. And the board's LED switch, the one gate every write
#                to its LED goes through (lib/oui_mesh/src/rb_led.cpp): saved in the mesh's own key, read
#                once, a failed save said, apart from the buzzer's; dark at once and the pin let go when off,
#                a mode's output and blink dark until on again, the next blink lit after; every order of a
#                blink and of the loop's hold against the switch going off, on, and both.
#   led_switch_test  every light at once (lib/recon_shell/src/neo_led.cpp over rb_led.cpp, NVS kept across
#                made-up restarts): the top button twice off and on, the C5 told 0 or the brightness in the
#                same call (ESP-SDR too), the brightness kept; the phone's switch heard within a pass;
#                SETTINGS > LED's OFF the switch, its levels on; `led` on, off, toggle, 0-3, its replies and
#                usage; a restart keeping it; a board from before the switch, its lights' OFF moved onto it
#                once; NVS full said.
#   fx_same      c5vrx/main/fx_core.h the same bytes as lib/recon_shell/src/fx_core.h, and every define of
#                c5vrx/main/link_proto.h the same in lib/recon_shell/src/link_proto.h.
#   espsdr_recon_test  the Recon's own ESP-SDR build's board logic (firmware/esp-sdr-c5 patch 0002,
#                main/recon/recon_core.h, taken out of the patch) against the S3's side: every look,
#                light and level the S3 writes as an FX line read back the same; a stream's input (an
#                FX line goes through it, anything else stops it); the status light's meter and
#                colours; the BAT line as the S3 reads it. And the patch's fx_core.h the same bytes.
#   skey_modem_test  the sound key's modem (lib/recon_shell/src/skey_modem.c: 11 bytes by tones, buzzer to
#                microphone): its code (CRC, the K=7 convolutional code and Viterbi, the interleaver)
#                against flipped bits and scrambled symbols; frames through a model of the Recon's piezo
#                (LEDC's pitches, the square wave's third harmonic, its resonance) at every start and block
#                size, to WAV and back; white noise at each SNR; ten minutes of noise and five of babble
#                with no frame; a burst, a whistle, switch jitter, pitch, clipping, frames back to back; and
#                the reach in five rooms (echo by RT60, noise by NC curve) at the data sheet's typical and
#                quietest levels. SKEY_WAV_DIR: its WAVs there (else build-host/skey).
#   skey_proto_test  a fleet key handed by sound and radio (lib/recon_shell/src/skey_proto.c), with made-up
#                keys between simulated boards on a lossy radio, beeps heard in earshot (and once through
#                the modem): a Recon and an OUI SPY give a Recon the key at up to 50% of frames lost; none
#                of it in the clear on the air; attackers on the radio, with a speaker, with a fake giver,
#                with forged OFFERs, replays and a flipped KEY get nothing (and the one case left, as
#                skey_proto.h says, warned of); the fingerprint the boards' own; secrets wiped after.
#   grove_test   the Grove port's thermal cameras (sky-spy-c5/src/mlx90640_core.c, lib/recon_shell/src/
#                thermal_img.h): the MLX90640's calibration and temperatures against the worked example in
#                Melexis's datasheet (revision 13: every value it prints, its pixel's 80.363 C), interleaved
#                and chess, slices, emissivity, the extended ranges joined, frames and EEPROMs refused, bad
#                pixels filled; a frame as bytes, cut into link pieces and put back exactly, a lost piece
#                losing its frame only; the app's SENSOR line at every buffer size; the heat palette; the
#                screen's options (lib/recon_shell/src/thermal_opts.cpp) fixed field by field, M5Stack's maps.
#   thermal_pic  the SENSORS screen's thermal picture (lib/recon_shell/src/thermal_pic.h) held to part 1's
#                (8c55994f, quick on the Recon): every view (normal, maximized, blocky, other cameras, odd
#                sizes, clipped) pixel for pixel against part 1's and part 2's renderers; and, built as the
#                image is (no sanitizers, optimized), each of the Thermal's four views at most 0.9 of part 1's
#                normal frame's time, the best of 15 runs, with part 2's maximized draw (the slow one the
#                Recon showed) failing that same budget: a draw grown back fails here first.
#   grove_bus_test  sky-spy-c5/src/grove.cpp whole, on a made-up I2C bus (test/host/grove_stub): each unit
#                found by itself and named, read, and what it sends the S3 read back through the link
#                framing: Thermal (the datasheet's part looking at a 25 C scene with one 60 C pixel, frames
#                a second apart at 400 kHz, a backed-up link, pulled out), an MLX90641 named, Thermal2's
#                subpages merged (and told apart once booted), ToF, ToF4M, Ultrasonic I2C (no echo), Heart, NCIR (never sent its sleep
#                command), NCIR2, TMOS PIR, Weight I2C, KMeterISO, the Seeed wiring, a unit behind a
#                PaHub; TVOC (SGP30) named by its feature set, a spoilt, late or slow answer asked again,
#                its 15 s after each IAQ init (its start; set up again after a minute of 400 / 0, in clean
#                air or reset; its clock slow; behind a PaHub) no reading but the seconds until one, and
#                the S3's side of that (lib/recon_shell/src/grove_warm_core.h) saying so from the first
#                of those lines to its reading;
#                swaps every way round (empty, TVOC, the Unit C6L, ENV's SHT30, a hub's channel), the
#                C6L restarting, a chip holding SDA low as it goes in or mid-read (clocked free), each
#                noticed within its time; an empty port (grove_uart_core.h's look on modelled lines and
#                noise, the pins' outputs Wire's and the RMT's as IDF leaves them): the field log's
#                serial unit found and gone every 1.5 s reproduced with the look as it was, and with
#                the look as it is "none" for 10 minutes on every kind of noise, after a TVOC or a C6L
#                went, with its output left with Wire, with looks that noise reads through; the TVOC
#                unit taken for a serial one as it was, named as it is; the C6L found on a port Wire
#                had, quiet 10 minutes without a flap, then swapped for the TVOC unit (noticed);
#                M5Stack's Unit Synth found by its wiring, played, set, pulled out, and never taken for
#                another unit nor one for it; its Unit MIDI named by the first note played into it, nothing
#                sent to it before, THRU whole and in order, its keys, tempo and its cable pulled out; both
#                picked by hand (PORT MODE), plugged in and out; every command of "synth ..." and its errors;
#                then every SENSOR line read back as JSON.
#   back_walk_test  each button twice on every screen (test/host/back_walk): the
#                firmware's own screens built as they are (each lib/recon_shell/src file that draws
#                with the UI kit, a new one too; shell.cpp's shell_back and shell_lights_twice cut
#                from it, the lights' switch built: neo_led.cpp, rb_led.cpp), what they call
#                and is not built answering zero or as fake_*.cpp says (the fleet, the Grove units, the
#                radars, the sound key, the SDR, TALK, FPV, the mic); from the launcher, every app of
#                APP_LIST, every BLUE mode stopped and running and every DASH view, bare and in each
#                world (world.cpp), a finger's every way on (a tap on each label and a few places more,
#                each button, a swipe each way), every screen within six of them, round by round, up
#                to 1000 a start: on each the double must change the screen, and again, to the main
#                menu (14 at most); a crash fails. The pairing PIN's box over each start's screen: the
#                double takes it away and nothing else, the next goes back a level, the next pairing's
#                PIN shows. The top button twice (USR1 double) on each screen and on the PIN's box: every
#                light off or on at once, the C5 told the level at once, nothing drawn or popped up,
#                the screen where it was, SETTINGS > LED saying it; the walk made with the lights off,
#                every start, mode and screen keeping them off (only SETTINGS > LED turns them on), and
#                the doubles back to the main menu keeping them as they were. A start reaching fewer
#                screens than its floor (walk.cpp k_floor) fails.
#   midi_screen_test  M5Stack's MIDI units on the SENSORS screen, with fingers on them (test/host/back_walk
#                midi_screen.cpp, the firmware's own screen): what each key, pad and button sends the unit,
#                the keys lit and dark, a held key no way back, what is held let go with the page, the
#                octave and the unit, every family's instruments, the number pad, PORT MODE, and each page's
#                words whole, on the screen and in nobody's way.
#   card_screen_test  FORMAT CARD on the screen (test/host/back_walk card_screen.cpp, the firmware's own
#                screens): its page from MAPS, from LOGS and from the MAP's button, and back; greyed with no
#                card or one in use; two taps and nothing less, for the card that was asked about; how far it
#                is and how it ended; every word for every size of card whole in its own button.
#   car_screen_test  CAR MODE and the app stick on the screen (test/host/back_walk car_screen.cpp, the
#                firmware's own screens): the switch in SETTINGS, off at first; SETTINGS > CAR APP, the app file
#                or why there is none, START greyed without one; each thing the Recon says while it is a USB
#                stick, whole, with its bar.
#
#   test/host/run_tests.sh
set -u
cd "$(dirname "$0")/../.."
OUT=build-host
mkdir -p "$OUT"
CXX=${CXX:-c++}
fail=0

$CXX -std=gnu++17 -O1 -g -Wall -Wno-unused-function -Wno-format-truncation -Wno-unknown-warning-option \
    -I test/host/stubs -I lib/oui_mesh/src -I lib/recon_link/src \
    lib/oui_mesh/src/rb_wardrive.cpp test/host/wd_log_test.cpp -o "$OUT/wd_log_test" || exit 1

if "$OUT/wd_log_test" "$OUT/wd_lines.txt" >"$OUT/wd_log_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' wd_log_test "$(tail -1 "$OUT/wd_log_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' wd_log_test "$OUT/wd_log_test.log"
    grep -E '^FAIL|^  ' "$OUT/wd_log_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++11 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-unknown-warning-option -I lib/recon_shell/src \
    lib/recon_shell/src/sd_log_core.cpp test/host/sd_log_test.cpp -o "$OUT/sd_log_test" || exit 1
if "$OUT/sd_log_test" >"$OUT/sd_log_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' sd_log_test "$(tail -1 "$OUT/sd_log_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' sd_log_test "$OUT/sd_log_test.log"
    grep -E '^FAIL|^  ' "$OUT/sd_log_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/oui_mesh/src test/host/c5_slots_test.cpp -o "$OUT/c5_slots_test" || exit 1
if "$OUT/c5_slots_test" >"$OUT/c5_slots_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' c5_slots_test "$(tail -1 "$OUT/c5_slots_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' c5_slots_test "$OUT/c5_slots_test.log"
    grep -E '^FAIL' "$OUT/c5_slots_test.log" | head -20
    fail=1
fi

C5B_S3="-I test/host/stubs -I lib/recon_link/src -I lib/recon_shell/src -I lib/oui_mesh/src"
$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I test/host/c5_boot_stub -I lib/recon_shell/src -c test/host/c5_boot_test.cpp \
    -o "$OUT/c5_boot_test.o" || exit 1
$CXX -std=gnu++17 -O1 -g -Wall -Wextra -Wno-unused-function $C5B_S3 -c test/host/c5_boot_s3.cpp -o "$OUT/c5_boot_s3.o" || exit 1
$CXX -std=gnu++17 -O1 -g -Wall -Wextra -Wno-unused-function $C5B_S3 -c lib/oui_mesh/src/c5_ota.cpp -o "$OUT/c5_boot_c5_ota.o" || exit 1
$CXX "$OUT/c5_boot_test.o" "$OUT/c5_boot_s3.o" "$OUT/c5_boot_c5_ota.o" -o "$OUT/c5_boot_test" || exit 1
if "$OUT/c5_boot_test" >"$OUT/c5_boot_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' c5_boot_test "$(tail -1 "$OUT/c5_boot_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' c5_boot_test "$OUT/c5_boot_test.log"
    grep -E '^FAIL' "$OUT/c5_boot_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/recon_shell/src test/host/det_sound_test.cpp -o "$OUT/det_sound_test" || exit 1
if "$OUT/det_sound_test" >"$OUT/det_sound_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' det_sound_test "$(tail -1 "$OUT/det_sound_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' det_sound_test "$OUT/det_sound_test.log"
    fail=1
fi
$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/recon_shell/src -I lib/oui_mesh/src test/host/gps_test.cpp -o "$OUT/gps_test" || exit 1
if "$OUT/gps_test" >"$OUT/gps_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' gps_test "$(tail -1 "$OUT/gps_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' gps_test "$OUT/gps_test.log"
    grep -E '^FAIL' "$OUT/gps_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/recon_shell/src test/host/grove_uart_test.cpp -o "$OUT/grove_uart_test" || exit 1
if "$OUT/grove_uart_test" >"$OUT/grove_uart_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' grove_uart_test "$(tail -1 "$OUT/grove_uart_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' grove_uart_test "$OUT/grove_uart_test.log"
    grep -E '^FAIL' "$OUT/grove_uart_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -I lib/recon_shell/src test/host/game_map_frame_test.cpp -o "$OUT/game_map_frame_test" || exit 1
if "$OUT/game_map_frame_test" >"$OUT/game_map_frame_test.log" 2>&1; then
    printf 'PASS  game_map_frame_test %s\n' "$(tail -1 "$OUT/game_map_frame_test.log")"
else
    printf 'FAIL  game_map_frame_test (see %s)\n' "$OUT/game_map_frame_test.log"
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -I lib/recon_shell/src test/host/glass_display_test.cpp -o "$OUT/glass_display_test" || exit 1
if "$OUT/glass_display_test" >"$OUT/glass_display_test.log" 2>&1; then
    printf 'PASS  glass_display_test %s\n' "$(tail -1 "$OUT/glass_display_test.log")"
else
    printf 'FAIL  glass_display_test (see %s)\n' "$OUT/glass_display_test.log"
    fail=1
fi
$CXX -std=gnu++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -I lib/recon_shell/src test/host/midi_core_test.cpp -o "$OUT/midi_core_test" || exit 1
if "$OUT/midi_core_test" >"$OUT/midi_core_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' midi_core_test "$(tail -1 "$OUT/midi_core_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' midi_core_test "$OUT/midi_core_test.log"
    grep -E '^FAIL' "$OUT/midi_core_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/recon_shell/src test/host/probe_gate_test.cpp -o "$OUT/probe_gate_test" || exit 1
if "$OUT/probe_gate_test" >"$OUT/probe_gate_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' probe_gate_test "$(tail -1 "$OUT/probe_gate_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' probe_gate_test "$OUT/probe_gate_test.log"
    grep -E '^FAIL' "$OUT/probe_gate_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/recon_shell/src test/host/netcheck_test.cpp -o "$OUT/netcheck_test" || exit 1
if "$OUT/netcheck_test" >"$OUT/netcheck_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' netcheck_test "$(tail -1 "$OUT/netcheck_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' netcheck_test "$OUT/netcheck_test.log"
    grep -E '^FAIL' "$OUT/netcheck_test.log" | head -20
    fail=1
fi
if python3 -c '
import json, sys
n = 0
for l in open(sys.argv[1]):
    if l.startswith("LINE "):
        j = json.loads(l[5:])
        assert len(l[5:].rstrip("\n").encode()) <= 255, l
        assert all(k in j for k in (("st", "b", "s", "n", "open", "q", "e", "t") if "st" in j else ("b", "s", "ch", "r", "iw"))), l
        n += 1
print("netcheck json: %d lines" % n)
sys.exit(0 if n else 1)
' "$OUT/netcheck_test.log"; then echo "PASS  netcheck json"; else echo "FAIL  netcheck json"; fail=1; fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/recon_shell/src test/host/ms_time_test.cpp -o "$OUT/ms_time_test" || exit 1
if "$OUT/ms_time_test" >"$OUT/ms_time_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' ms_time_test "$(tail -1 "$OUT/ms_time_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' ms_time_test "$OUT/ms_time_test.log"
    grep -E '^FAIL' "$OUT/ms_time_test.log" | head -20
    fail=1
fi
if grep -nE '=[^=;]*(now|millis\(\)) \| 1[uU]?[;,)]' lib/recon_shell/src/*.c lib/recon_shell/src/*.cpp lib/recon_shell/src/*.h \
    lib/blue_modes/src/*.cpp lib/oui_mesh/src/c5_ota.cpp sky-spy-c5/src/*.cpp; then
    echo "FAIL  a time kept as now | 1 (above): ms_stamp (lib/recon_shell/src/ms_time.h)"
    fail=1
else
    echo "PASS  no time kept as now | 1"
fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/recon_shell/src test/host/link_frame_test.cpp -o "$OUT/link_frame_test" || exit 1
if "$OUT/link_frame_test" >"$OUT/link_frame_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' link_frame_test "$(tail -1 "$OUT/link_frame_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' link_frame_test "$OUT/link_frame_test.log"
    grep -E '^FAIL' "$OUT/link_frame_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/oui_mesh/src test/host/radio_share_test.cpp -o "$OUT/radio_share_test" || exit 1
if "$OUT/radio_share_test" >"$OUT/radio_share_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' radio_share_test "$(tail -1 "$OUT/radio_share_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' radio_share_test "$OUT/radio_share_test.log"
    grep -E '^FAIL' "$OUT/radio_share_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/oui_mesh/src test/host/flood_core_test.cpp -o "$OUT/flood_core_test" || exit 1
if "$OUT/flood_core_test" >"$OUT/flood_core_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' flood_core_test "$(tail -1 "$OUT/flood_core_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' flood_core_test "$OUT/flood_core_test.log"
    grep -E '^FAIL' "$OUT/flood_core_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/recon_shell/src -I lib/oui_mesh/src test/host/usb_link_test.cpp -o "$OUT/usb_link_test" || exit 1
if "$OUT/usb_link_test" >"$OUT/usb_link_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' usb_link_test "$(tail -1 "$OUT/usb_link_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' usb_link_test "$OUT/usb_link_test.log"
    grep -E '^FAIL' "$OUT/usb_link_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -include test/host/feed_links_pre.h -I test/host/stubs -I test/host/back_walk/inc \
    -I lib/recon_link/src -I lib/recon_shell/src lib/recon_link/src/rb_out.cpp test/host/feed_links_test.cpp \
    -o "$OUT/feed_links_test" || exit 1
if "$OUT/feed_links_test" >"$OUT/feed_links_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' feed_links_test "$(tail -1 "$OUT/feed_links_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' feed_links_test "$OUT/feed_links_test.log"
    grep -E '^FAIL' "$OUT/feed_links_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/oui_mesh/src test/host/mesh_txctr_test.cpp -o "$OUT/mesh_txctr_test" || exit 1
if "$OUT/mesh_txctr_test" >"$OUT/mesh_txctr_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' mesh_txctr_test "$(tail -1 "$OUT/mesh_txctr_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' mesh_txctr_test "$OUT/mesh_txctr_test.log"
    grep -E '^FAIL' "$OUT/mesh_txctr_test.log" | head -20
    fail=1
fi

$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/oui_mesh/src test/host/fleet_key_test.cpp -o "$OUT/fleet_key_test" || exit 1
if "$OUT/fleet_key_test" >"$OUT/fleet_key_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' fleet_key_test "$(tail -1 "$OUT/fleet_key_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' fleet_key_test "$OUT/fleet_key_test.log"
    grep -E '^FAIL' "$OUT/fleet_key_test.log" | head -20
    fail=1
fi

for t in map_fx_test map_proj_test map_dots_test lcd_rows_test; do
    $CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/recon_shell/src "test/host/$t.cpp" -o "$OUT/$t" || exit 1
    if "$OUT/$t" >"$OUT/$t.log" 2>&1; then
        printf 'PASS  %-14s %s\n' "$t" "$(tail -1 "$OUT/$t.log")"
    else
        printf 'FAIL  %-14s (see %s)\n' "$t" "$OUT/$t.log"
        grep -E '^FAIL' "$OUT/$t.log" | head -20
        fail=1
    fi
done
$CXX -std=gnu++17 -O1 -g -Wall -Wextra -I lib/oui_mesh/src test/host/dash_track_test.cpp -o "$OUT/dash_track_test" || exit 1
if "$OUT/dash_track_test" >"$OUT/dash_track_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' dash_track_test "$(tail -1 "$OUT/dash_track_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' dash_track_test "$OUT/dash_track_test.log"
    grep -E '^FAIL' "$OUT/dash_track_test.log" | head -20
    fail=1
fi

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
echo 'int main(void){return 0;}' > "$OUT/san.c"
${CC:-cc} $SAN "$OUT/san.c" -o "$OUT/san" 2>/dev/null || SAN=""

pl_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/pluto_core_test.cpp \
    -o "$OUT/pluto_core_test" || pl_ok=0
if [ $pl_ok = 1 ] && "$OUT/pluto_core_test" >"$OUT/pluto_core_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' pluto_core_test "$(tail -1 "$OUT/pluto_core_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' pluto_core_test "$OUT/pluto_core_test.log"
    grep -E '^FAIL' "$OUT/pluto_core_test.log" | head -20
    fail=1
fi

uh_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -Wno-unused-parameter -I test/host/usb_sim -I test/host -I lib/recon_shell/src \
    test/host/usb_host_test.cpp test/host/usb_sim/sim.cpp lib/recon_shell/src/usb_host_link.cpp \
    lib/recon_shell/src/pluto_link.cpp -o "$OUT/usb_host_test" || uh_ok=0
if [ $uh_ok = 1 ] && "$OUT/usb_host_test" >"$OUT/usb_host_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' usb_host_test "$(tail -1 "$OUT/usb_host_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' usb_host_test "$OUT/usb_host_test.log"
    grep -E '^FAIL' "$OUT/usb_host_test.log" | head -20
    fail=1
fi

sl_ok=1
sl_objs=""
for f in sdr_proto sdr_client sdr_bands sdr_marks sdr_ident; do
    ${CC:-cc} -std=gnu11 -O1 -g $SAN -Wall -I lib/recon_shell/src -c "lib/recon_shell/src/$f.c" -o "$OUT/sl_$f.o" || sl_ok=0
    sl_objs="$sl_objs $OUT/sl_$f.o"
done
[ $sl_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -Wno-unused-parameter -Wno-comment -DBOARD_OUISPY_RECON \
    -I test/host/usb_sim -I test/host/back_walk/inc -I test/host -I lib/recon_shell/src -I lib/oui_mesh/src -I lib/recon_link/src \
    test/host/sdr_link_test.cpp test/host/usb_sim/sim.cpp lib/recon_shell/src/sdr_link.cpp lib/recon_shell/src/pluto_link.cpp \
    lib/recon_shell/src/usb_host_link.cpp $sl_objs -o "$OUT/sdr_link_test" || sl_ok=0
if [ $sl_ok = 1 ] && "$OUT/sdr_link_test" 6 >"$OUT/sdr_link_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' sdr_link_test "$(tail -1 "$OUT/sdr_link_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' sdr_link_test "$OUT/sdr_link_test.log"
    grep -E '^FAIL|ERROR|SUMMARY' "$OUT/sdr_link_test.log" | head -20
    fail=1
fi

hs_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/hl_sniff_core_test.cpp \
    -o "$OUT/hl_sniff_core_test" || hs_ok=0
if [ $hs_ok = 1 ] && "$OUT/hl_sniff_core_test" >"$OUT/hl_sniff_core_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' hl_sniff_core_test "$(tail -1 "$OUT/hl_sniff_core_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' hl_sniff_core_test "$OUT/hl_sniff_core_test.log"
    grep -E '^FAIL|ERROR|SUMMARY' "$OUT/hl_sniff_core_test.log" | head -20
    fail=1
fi

fd_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I test/host/freedriver_stub -isystem test/host/back_walk/inc \
    -I lib/recon_shell/src -I lib/oui_mesh/src lib/recon_shell/src/freedriver.cpp test/host/freedriver_ask_test.cpp \
    -o "$OUT/freedriver_ask_test" || fd_ok=0
if [ $fd_ok = 1 ] && "$OUT/freedriver_ask_test" >"$OUT/freedriver_ask_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' freedriver_ask_test "$(tail -1 "$OUT/freedriver_ask_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' freedriver_ask_test "$OUT/freedriver_ask_test.log"
    grep -E '^FAIL|ERROR|SUMMARY' "$OUT/freedriver_ask_test.log" | head -20
    fail=1
fi
if python3 -c '
import json, sys
n = 0
for l in open(sys.argv[1]):
    if l.startswith("LINE "):
        json.loads(l[5:])
        n += 1
print("freedriver json: %d lines" % n)
sys.exit(0 if n > 100 else 1)
' "$OUT/freedriver_ask_test.log"; then echo "PASS  freedriver json"; else echo "FAIL  freedriver json"; fail=1; fi

fdp_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/fd_pins_core.c -o "$OUT/fd_pins_core.o" || fdp_ok=0
[ $fdp_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/fd_pins_test.cpp \
    "$OUT/fd_pins_core.o" -o "$OUT/fd_pins_test" || fdp_ok=0
if [ $fdp_ok = 1 ] && "$OUT/fd_pins_test" >"$OUT/fd_pins_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' fd_pins_test "$(tail -1 "$OUT/fd_pins_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' fd_pins_test "$OUT/fd_pins_test.log"
    grep -E '^FAIL|ERROR|SUMMARY' "$OUT/fd_pins_test.log" | head -20
    fail=1
fi

mt_ok=1
{ awk '/rgb565_swapped\(uint8_t/{f=1} f{print} f&&/^}/{exit}' lib/recon_shell/src/shell.h
  grep '^#define C_BLACK ' lib/recon_shell/src/shell.h
  awk '/^\/\* Swapped RGB565/{f=1} f{print} /^void shell_text_to\(/{g=1} g&&/^}/{exit}' lib/recon_shell/src/shell.cpp
} >"$OUT/text_cut.h"
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/map_text_core.c -o "$OUT/map_text_core.o" || mt_ok=0
[ $mt_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src -I "$OUT" test/host/map_text_test.cpp \
    "$OUT/map_text_core.o" -o "$OUT/map_text_test" || mt_ok=0
if [ $mt_ok = 1 ] && "$OUT/map_text_test" >"$OUT/map_text_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' map_text_test "$(tail -1 "$OUT/map_text_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' map_text_test "$OUT/map_text_test.log"
    grep -E '^FAIL|ERROR|SUMMARY' "$OUT/map_text_test.log" | head -20
    fail=1
fi

uv_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/unitv2_test.cpp -o "$OUT/unitv2_test" || uv_ok=0
if [ $uv_ok = 1 ] && "$OUT/unitv2_test" >"$OUT/unitv2_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' unitv2_test "$(tail -1 "$OUT/unitv2_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' unitv2_test "$OUT/unitv2_test.log"
    grep -E '^FAIL|ERROR|SUMMARY' "$OUT/unitv2_test.log" | head -20
    fail=1
fi

link_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/oui_mesh/src -I lib/recon_shell/src test/host/dash_link_test.cpp \
    -o "$OUT/dash_link_test" || link_ok=0
if [ $link_ok = 1 ] && "$OUT/dash_link_test" >"$OUT/dash_link_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' dash_link_test "$(tail -1 "$OUT/dash_link_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' dash_link_test "$OUT/dash_link_test.log"
    grep -E '^FAIL' "$OUT/dash_link_test.log" | head -20
    fail=1
fi

dd_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/oui_mesh/src/det_kind.c -o "$OUT/det_kind_dd.o" || dd_ok=0
[ $dd_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-format-truncation \
    -Wno-unknown-warning-option -I test/host/stubs -I lib/oui_mesh/src -I lib/recon_link/src -I lib/recon_shell/src \
    -I lib/blue_modes/src lib/oui_mesh/src/rb_dash.cpp test/host/dash_drone_test.cpp "$OUT/det_kind_dd.o" \
    -o "$OUT/dash_drone_test" || dd_ok=0
if [ $dd_ok = 1 ] && "$OUT/dash_drone_test" >"$OUT/dash_drone_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' dash_drone_test "$(tail -1 "$OUT/dash_drone_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' dash_drone_test "$OUT/dash_drone_test.log"
    grep -E '^FAIL|ERROR|SUMMARY' "$OUT/dash_drone_test.log" | head -20
    fail=1
fi
SDR=lib/recon_shell/src
sdr_ok=1
for f in sdr_proto sdr_client sdr_bands sdr_marks sdr_ident; do
    ${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c "$SDR/$f.c" -o "$OUT/$f.o" || sdr_ok=0
done
[ $sdr_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -I "$SDR" test/host/sdr_proto_test.cpp \
    "$OUT/sdr_proto.o" "$OUT/sdr_client.o" "$OUT/sdr_bands.o" -o "$OUT/sdr_proto_test" || sdr_ok=0
if [ $sdr_ok = 1 ] && "$OUT/sdr_proto_test" >"$OUT/sdr_proto_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' sdr_proto_test "$(tail -1 "$OUT/sdr_proto_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' sdr_proto_test "$OUT/sdr_proto_test.log"
    grep -E '^FAIL' "$OUT/sdr_proto_test.log" | head -20
    fail=1
fi
marks_ok=$sdr_ok
[ $marks_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -I "$SDR" test/host/sdr_marks_test.cpp \
    "$OUT/sdr_marks.o" "$OUT/sdr_bands.o" -o "$OUT/sdr_marks_test" || marks_ok=0
if [ $marks_ok = 1 ] && "$OUT/sdr_marks_test" >"$OUT/sdr_marks_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' sdr_marks_test "$(tail -1 "$OUT/sdr_marks_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' sdr_marks_test "$OUT/sdr_marks_test.log"
    grep -E '^FAIL' "$OUT/sdr_marks_test.log" | head -20
    fail=1
fi

ident_ok=$sdr_ok
[ $ident_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -I "$SDR" test/host/sdr_ident_test.cpp \
    "$OUT/sdr_ident.o" "$OUT/sdr_bands.o" -lz -o "$OUT/sdr_ident_test" || ident_ok=0
if [ $ident_ok = 1 ] && "$OUT/sdr_ident_test" >"$OUT/sdr_ident_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' sdr_ident_test "$(tail -1 "$OUT/sdr_ident_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' sdr_ident_test "$OUT/sdr_ident_test.log"
    grep -E '^FAIL' "$OUT/sdr_ident_test.log" | head -20
    fail=1
fi

det_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-format-truncation \
    -Wno-unknown-warning-option -I test/host/stubs -I lib/oui_mesh/src -I lib/recon_link/src \
    lib/oui_mesh/src/rb_detlog.cpp lib/oui_mesh/src/rb_pace.cpp test/host/det_log_test.cpp -o "$OUT/det_log_test" || det_ok=0
if [ $det_ok = 1 ] && "$OUT/det_log_test" "$OUT/det_lines.txt" >"$OUT/det_log_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' det_log_test "$(tail -1 "$OUT/det_log_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' det_log_test "$OUT/det_log_test.log"
    grep -E '^FAIL|^  ' "$OUT/det_log_test.log" | head -20
    fail=1
fi

rid_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -w -I test/host/stubs -I lib/blue_modes/src -c lib/blue_modes/src/opendroneid.c -o "$OUT/opendroneid.o" || rid_ok=0
${CC:-cc} -std=gnu99 -O1 -g $SAN -w -I test/host/stubs -I lib/blue_modes/src -c lib/blue_modes/src/wifi.c -o "$OUT/odid_wifi.o" || rid_ok=0
[ $rid_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-format-truncation \
    -Wno-unknown-warning-option -I test/host/stubs -I lib/oui_mesh/src -I lib/recon_link/src -I lib/blue_modes/src \
    -I lib/recon_shell/src \
    lib/oui_mesh/src/rid.cpp lib/oui_mesh/src/rb_detlog.cpp lib/oui_mesh/src/rb_pace.cpp test/host/rid_test.cpp \
    "$OUT/opendroneid.o" "$OUT/odid_wifi.o" -o "$OUT/rid_test" || rid_ok=0
if [ $rid_ok = 1 ] && "$OUT/rid_test" "$OUT/rid_lines.txt" >"$OUT/rid_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' rid_test "$(tail -1 "$OUT/rid_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' rid_test "$OUT/rid_test.log"
    grep -E '^FAIL' "$OUT/rid_test.log" | head -20
    fail=1
fi

code_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/code_seq.c -o "$OUT/code_seq.o" || code_ok=0
[ $code_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/code_seq_test.cpp \
    "$OUT/code_seq.o" -o "$OUT/code_seq_test" || code_ok=0
if [ $code_ok = 1 ] && "$OUT/code_seq_test" >"$OUT/code_seq_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' code_seq_test "$(tail -1 "$OUT/code_seq_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' code_seq_test "$OUT/code_seq_test.log"
    grep -E '^FAIL' "$OUT/code_seq_test.log" | head -20
    fail=1
fi
bp_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_link/src test/host/ble_pin_test.cpp -o "$OUT/ble_pin_test" || bp_ok=0
if [ $bp_ok = 1 ] && "$OUT/ble_pin_test" >"$OUT/ble_pin_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' ble_pin_test "$(tail -1 "$OUT/ble_pin_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' ble_pin_test "$OUT/ble_pin_test.log"
    grep -E '^FAIL' "$OUT/ble_pin_test.log" | head -20
    fail=1
fi
np_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/numpad_test.cpp -o "$OUT/numpad_test" || np_ok=0
if [ $np_ok = 1 ] && "$OUT/numpad_test" >"$OUT/numpad_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' numpad_test "$(tail -1 "$OUT/numpad_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' numpad_test "$OUT/numpad_test.log"
    grep -E '^FAIL' "$OUT/numpad_test.log" | head -20
    fail=1
fi

dp_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/drone_pick_core.c -o "$OUT/drone_pick_core.o" || dp_ok=0
[ $dp_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/drone_pick_test.cpp \
    "$OUT/drone_pick_core.o" -o "$OUT/drone_pick_test" || dp_ok=0
if [ $dp_ok = 1 ] && "$OUT/drone_pick_test" >"$OUT/drone_pick_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' drone_pick_test "$(tail -1 "$OUT/drone_pick_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' drone_pick_test "$OUT/drone_pick_test.log"
    grep -E '^FAIL' "$OUT/drone_pick_test.log" | head -20
    fail=1
fi

ride_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/oui_mesh/src/ride_core.c -o "$OUT/ride_core.o" || ride_ok=0
[ $ride_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/oui_mesh/src test/host/ride_test.cpp \
    "$OUT/ride_core.o" -o "$OUT/ride_test" || ride_ok=0
if [ $ride_ok = 1 ] && "$OUT/ride_test" >"$OUT/ride_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' ride_test "$(tail -1 "$OUT/ride_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' ride_test "$OUT/ride_test.log"
    grep -E '^FAIL' "$OUT/ride_test.log" | head -20
    fail=1
fi

hdg_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/hdg_core.c -o "$OUT/hdg_core.o" || hdg_ok=0
[ $hdg_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/hdg_test.cpp \
    "$OUT/hdg_core.o" -o "$OUT/hdg_test" || hdg_ok=0
if [ $hdg_ok = 1 ] && "$OUT/hdg_test" "$OUT/hdg_lines.txt" >"$OUT/hdg_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' hdg_test "$(tail -1 "$OUT/hdg_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' hdg_test "$OUT/hdg_test.log"
    grep -E '^FAIL|^  ' "$OUT/hdg_test.log" | head -20
    hdg_ok=0
    fail=1
fi
if [ $hdg_ok = 1 ] && command -v python3 >/dev/null; then
    if python3 - "$OUT/hdg_lines.txt" <<'EOF'
import json, re, sys
keys = ["deg", "rel", "north", "age", "still"]
tenth = re.compile(r'^(0|[1-9]\d{0,2})\.\d$')   # one decimal, 0.0 .. 359.9 (never 360.0, never -0.0)
n, bad = 0, 0
def fail(msg, l):
    global bad
    bad += 1
    print(msg + ":", l[:200])
for l in open(sys.argv[1], encoding="utf-8").read().splitlines():
    n += 1
    head, _, body = l.partition(" ")
    if head != "HDG":
        fail("not an HDG line", l)
        continue
    try:
        j = json.loads(body)
    except ValueError:
        fail("not JSON", l)
        continue
    if list(j) != keys:                       # its five keys in order, so no position either
        fail("keys %s" % list(j), l)
        continue
    raw = dict(re.findall(r'"(deg|rel)":([^,}]*)', body))
    for k in ("deg", "rel"):
        if k == "deg" and j[k] is None:
            continue
        if type(j[k]) is not float or not tenth.match(raw[k]) or not 0 <= j[k] <= 359.9:
            fail("%s %s" % (k, raw[k]), l)
    if j["north"] not in ("walk", "set", "none"): fail("north", l)
    if type(j["age"]) is not int or j["age"] < -1: fail("age", l)
    if (j["north"] == "none") != (j["age"] == -1): fail("age -1 without north only", l)
    if j["north"] == "none" and j["deg"] is not None: fail("deg without north", l)
    if type(j["still"]) is not bool: fail("still", l)
print("hdg json: %d lines, %d bad" % (n, bad))
sys.exit(1 if bad or not n else 0)
EOF
    then echo "PASS  hdg json"; else echo "FAIL  hdg json"; fail=1; fi
fi

nt_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/north_core.c -o "$OUT/north_core.o" || nt_ok=0
[ $nt_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/north_test.cpp \
    "$OUT/north_core.o" -o "$OUT/north_test" || nt_ok=0
if [ $nt_ok = 1 ] && "$OUT/north_test" >"$OUT/north_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' north_test "$(tail -1 "$OUT/north_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' north_test "$OUT/north_test.log"
    grep -E '^FAIL|^  ' "$OUT/north_test.log" | head -20
    fail=1
fi

mg_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/mcp_grants.c -o "$OUT/mcp_grants.o" || mg_ok=0
[ $mg_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/mcp_grants_test.cpp \
    "$OUT/mcp_grants.o" -o "$OUT/mcp_grants_test" || mg_ok=0
if [ $mg_ok = 1 ] && "$OUT/mcp_grants_test" test/host/fixtures/mcp_needs.tsv >"$OUT/mcp_grants_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' mcp_grants_test "$(tail -1 "$OUT/mcp_grants_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' mcp_grants_test "$OUT/mcp_grants_test.log"
    grep -E '^FAIL' "$OUT/mcp_grants_test.log" | head -20
    fail=1
fi
# the same rows for the desktop bridge's copy of the rules (tools/ouispy_mcp_bridge.py; the rest of
# the bridge is tools/test_bridge.py's, which needs uv)
if python3 -c '
import sys
sys.dont_write_bytecode = True
sys.path.insert(0, "tools")
from ouispy_mcp_bridge import command_needs
rows = [l.rstrip("\n").split("\t") for l in open("test/host/fixtures/mcp_needs.tsv", encoding="utf-8") if l.strip() and l[0] != "#"]
bad = 0
for cmd, want in ((r[0], r[-1].strip()) for r in rows):
    got = command_needs(cmd)
    if got != (set() if want == "-" else set(want.split(","))):
        bad += 1
        print("FAIL %r needs %s, the bridge says %s" % (cmd, want, ",".join(sorted(got)) or "-"))
print("%d of %d rows" % (len(rows) - bad, len(rows)))
sys.exit(1 if bad or not rows else 0)
' >"$OUT/mcp_bridge_needs.log" 2>&1; then
    printf 'PASS  %-14s %s\n' mcp_bridge_needs "$(tail -1 "$OUT/mcp_bridge_needs.log")"
else
    printf 'FAIL  %-14s (see %s)\n' mcp_bridge_needs "$OUT/mcp_bridge_needs.log"
    head -20 "$OUT/mcp_bridge_needs.log"
    fail=1
fi

cd_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/cap_del.c -o "$OUT/cap_del.o" || cd_ok=0
[ $cd_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/cap_del_test.cpp \
    "$OUT/cap_del.o" -o "$OUT/cap_del_test" || cd_ok=0
if [ $cd_ok = 1 ] && "$OUT/cap_del_test" >"$OUT/cap_del_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' cap_del_test "$(tail -1 "$OUT/cap_del_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' cap_del_test "$OUT/cap_del_test.log"
    grep -E '^FAIL|ERROR|SUMMARY' "$OUT/cap_del_test.log" | head -20
    fail=1
fi

sf_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/sd_fmt_test.cpp -o "$OUT/sd_fmt_test" || sf_ok=0
if [ $sf_ok = 1 ] && "$OUT/sd_fmt_test" >"$OUT/sd_fmt_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' sd_fmt_test "$(tail -1 "$OUT/sd_fmt_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' sd_fmt_test "$OUT/sd_fmt_test.log"
    grep -E '^FAIL|ERROR|SUMMARY' "$OUT/sd_fmt_test.log" | head -20
    fail=1
fi

sc_ok=1
rm -f "$OUT/sd_fmt_lines.txt"
awk '/^bool map_sd_ready\(void\)/{f=1} f' lib/recon_shell/src/map_tiles.cpp >"$OUT/map_sd_hooks.inc"
grep -q '^void map_sd_take' "$OUT/map_sd_hooks.inc" || sc_ok=0
[ $sc_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -Wno-unused-function -Wno-comment -I test/host/sdfmt_stub -I test/host/stubs \
    -I "$OUT" -I lib/recon_shell/src -I lib/recon_link/src -I lib/oui_mesh/src test/host/sd_fmt_card_test.cpp \
    lib/recon_shell/src/sd_fmt.cpp -pthread -o "$OUT/sd_fmt_card_test" || sc_ok=0
if [ $sc_ok = 1 ] && "$OUT/sd_fmt_card_test" "$OUT/sd_fmt_lines.txt" >"$OUT/sd_fmt_card_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' sd_fmt_card_test "$(tail -1 "$OUT/sd_fmt_card_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' sd_fmt_card_test "$OUT/sd_fmt_card_test.log"
    [ $sc_ok = 1 ] && grep -E '^FAIL|ERROR|SUMMARY' "$OUT/sd_fmt_card_test.log" | head -20
    fail=1
fi
if [ -s "$OUT/sd_fmt_lines.txt" ]; then
    if python3 - "$OUT/sd_fmt_lines.txt" <<'EOF'
import json, sys
n = bad = 0
for l in open(sys.argv[1], encoding="utf-8").read().splitlines():
    if not l.startswith(("SDFMT ", "OK sdfmt: ", "ERR sdfmt: ", "ERR usage: sdfmt")):
        bad += 1
        print("not one of its lines:", l[:200])
    if not l.startswith("SDFMT "): continue
    n += 1
    try:
        j = json.loads(l[6:])
        ok = j["state"] in ("none", "card", "unknown", "formatting", "done", "failed")
    except (ValueError, KeyError):
        ok = False
    if not ok:
        bad += 1
        print("not an SDFMT line:", l[:200])
print("sdfmt json: %d lines, %d bad" % (n, bad))
sys.exit(1 if bad or not n else 0)
EOF
    then echo "PASS  sdfmt json"; else echo "FAIL  sdfmt json"; fail=1; fi
fi

as_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/app_stick_test.cpp -o "$OUT/app_stick_test" || as_ok=0
if [ $as_ok = 1 ] && "$OUT/app_stick_test" >"$OUT/app_stick_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' app_stick_test "$(tail -1 "$OUT/app_stick_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' app_stick_test "$OUT/app_stick_test.log"
    [ $as_ok = 1 ] && grep -E '^FAIL|ERROR|SUMMARY' "$OUT/app_stick_test.log" | head -20
    fail=1
fi
as_fsck=$(command -v fsck_msdos || command -v fsck.fat || command -v fsck.vfat || ls /sbin/fsck_msdos /sbin/fsck.fat 2>/dev/null | head -1)
if [ $as_ok = 1 ] && [ -n "$as_fsck" ]; then
    as_clean=1
    : >"$OUT/app_stick_fsck.log"
    for n in 1 4096 3000000 39349865 300000000; do
        "$OUT/app_stick_test" --image "$OUT/app_stick.img" $n && "$as_fsck" -n "$OUT/app_stick.img" >>"$OUT/app_stick_fsck.log" 2>&1 || as_clean=0
    done
    rm -f "$OUT/app_stick.img"
    if [ $as_clean = 1 ]; then echo "PASS  app stick      $(basename "$as_fsck"): nothing to mend on 5 sticks"
    else echo "FAIL  app stick      $as_fsck (see $OUT/app_stick_fsck.log)"; fail=1; fi
fi

cm_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/car_mode_test.cpp -o "$OUT/car_mode_test" || cm_ok=0
if [ $cm_ok = 1 ] && "$OUT/car_mode_test" >"$OUT/car_mode_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' car_mode_test "$(tail -1 "$OUT/car_mode_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' car_mode_test "$OUT/car_mode_test.log"
    [ $cm_ok = 1 ] && grep -E '^FAIL|ERROR|SUMMARY' "$OUT/car_mode_test.log" | head -20
    fail=1
fi

preset_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -Wno-unused-function -I test/host/stubs -I lib/blue_modes/src \
    test/host/det_preset_test.cpp -o "$OUT/det_preset_test" || preset_ok=0
if [ $preset_ok = 1 ] && "$OUT/det_preset_test" >"$OUT/det_preset_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' det_preset_test "$(tail -1 "$OUT/det_preset_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' det_preset_test "$OUT/det_preset_test.log"
    grep -E '^FAIL' "$OUT/det_preset_test.log" | head -20
    fail=1
fi

alias_ok=1
{ awk '/^void normalizeMACAddress\(/{f=1} f{print} f&&/^}/{exit}' lib/blue_modes/src/raw/detector.cpp
  awk '/^\/\/ Device Alias Functions/{f=1} /^\/\/ Persistent Device Storage Functions/{f=0} f' lib/blue_modes/src/raw/detector.cpp
} >"$OUT/det_alias_block.inc" && grep -q 'DET_ALIASES_MAX' "$OUT/det_alias_block.inc" || alias_ok=0
[ $alias_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -Wno-sign-compare -I "$OUT" test/host/det_alias_test.cpp \
    -o "$OUT/det_alias_test" || alias_ok=0
if [ $alias_ok = 1 ] && "$OUT/det_alias_test" >"$OUT/det_alias_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' det_alias_test "$(tail -1 "$OUT/det_alias_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' det_alias_test "$OUT/det_alias_test.log"
    grep -E '^FAIL' "$OUT/det_alias_test.log" | head -20
    fail=1
fi

kind_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/oui_mesh/src/det_kind.c -o "$OUT/det_kind.o" || kind_ok=0
[ $kind_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/oui_mesh/src test/host/det_kind_test.cpp \
    "$OUT/det_kind.o" -o "$OUT/det_kind_test" || kind_ok=0
if [ $kind_ok = 1 ] && "$OUT/det_kind_test" >"$OUT/det_kind_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' det_kind_test "$(tail -1 "$OUT/det_kind_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' det_kind_test "$OUT/det_kind_test.log"
    grep -E '^FAIL' "$OUT/det_kind_test.log" | head -20
    fail=1
fi

sig_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/blue_modes/src/det_sig.c -o "$OUT/det_sig.o" || sig_ok=0
[ $sig_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/blue_modes/src test/host/det_sig_test.cpp \
    "$OUT/det_sig.o" -o "$OUT/det_sig_test" || sig_ok=0
if [ $sig_ok = 1 ] && "$OUT/det_sig_test" >"$OUT/det_sig_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' det_sig_test "$(tail -1 "$OUT/det_sig_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' det_sig_test "$OUT/det_sig_test.log"
    grep -E '^FAIL' "$OUT/det_sig_test.log" | head -20
    fail=1
fi

pend_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_link/src/scan_pend.c -o "$OUT/scan_pend.o" || pend_ok=0
[ $pend_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_link/src test/host/scan_pend_test.cpp \
    "$OUT/scan_pend.o" -o "$OUT/scan_pend_test" || pend_ok=0
if [ $pend_ok = 1 ] && "$OUT/scan_pend_test" >"$OUT/scan_pend_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' scan_pend_test "$(tail -1 "$OUT/scan_pend_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' scan_pend_test "$OUT/scan_pend_test.log"
    grep -E '^FAIL' "$OUT/scan_pend_test.log" | head -20
    fail=1
fi

mic_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/mic_dsp.c -o "$OUT/mic_dsp.o" || mic_ok=0
[ $mic_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/mic_dsp_test.cpp \
    "$OUT/mic_dsp.o" -o "$OUT/mic_dsp_test" || mic_ok=0
if [ $mic_ok = 1 ] && "$OUT/mic_dsp_test" >"$OUT/mic_dsp_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' mic_dsp_test "$(tail -1 "$OUT/mic_dsp_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' mic_dsp_test "$OUT/mic_dsp_test.log"
    grep -E '^FAIL' "$OUT/mic_dsp_test.log" | head -20
    fail=1
fi

rot_ok=$mic_ok
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/mic_rotor.c -o "$OUT/mic_rotor.o" || rot_ok=0
[ $rot_ok = 1 ] && $CXX -std=gnu++17 -O2 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/mic_rotor_test.cpp \
    "$OUT/mic_dsp.o" "$OUT/mic_rotor.o" -o "$OUT/mic_rotor_test" || rot_ok=0
if [ $rot_ok = 1 ] && "$OUT/mic_rotor_test" >"$OUT/mic_rotor_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' mic_rotor_test "$(tail -1 "$OUT/mic_rotor_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' mic_rotor_test "$OUT/mic_rotor_test.log"
    grep -E '^FAIL' "$OUT/mic_rotor_test.log" | head -20
    fail=1
fi

if command -v python3 >/dev/null; then
    if python3 - "$OUT/sdcard" <<'EOF'
import csv, glob, io, json, os, re, sys, datetime
import xml.etree.ElementTree as ET
root, bad, n = sys.argv[1], 0, {"csv": 0, "jsonl": 0, "kml": 0, "wigle": 0}
def fail(msg):
    global bad
    bad += 1
    print(msg)
broken = set()
if os.path.exists(os.path.join(root, "expect-broken.txt")):
    broken = set(l.strip() for l in open(os.path.join(root, "expect-broken.txt")) if l.strip())
# every KML parses, except the parts the test cut on purpose (which must not)
for p in sorted(glob.glob(os.path.join(root, "**", "*.kml"), recursive=True)):
    rel = os.path.relpath(p, os.path.dirname(os.path.dirname(root)))
    try:
        ET.parse(p)
        ok = True
    except ET.ParseError as e:
        ok = False
        err = e
    if any(p.endswith(b) or b.endswith(rel) for b in broken):
        if ok: fail("%s should be the cut part, and parses" % p)
    elif not ok:
        fail("%s: not XML: %s" % (p, err))
    n["kml"] += 1
# session 0004 holds rows as the Recon writes them: every row against its header
s4 = os.path.join(root, "log", "0004")
for p in sorted(glob.glob(os.path.join(s4, "*.csv"))):
    rows = list(csv.reader(io.open(p, newline="", encoding="utf-8")))
    name = os.path.basename(p)
    if name.startswith("wigle"):
        # WiGLE CSV 1.6 (api.wigle.net/csvFormat.html), as WiGLE's Android app writes it
        first = open(p, encoding="utf-8").readline()
        pre = rows[0]
        if not first.startswith("WigleWifi-1.6,appRelease="): fail("%s: no WigleWifi-1.6 line: %r" % (name, first))
        keys = [x.split("=", 1)[0] for x in pre[1:]]
        if keys != ["appRelease", "model", "release", "device", "display", "board", "brand", "star", "body", "subBody"]:
            fail("%s: pre-header keys %s" % (name, keys))
        if pre[-3:] != ["star=Sol", "body=3", "subBody=0"]: fail("%s: planet %s" % (name, pre[-3:]))
        head = rows[1]
        if head != ["MAC", "SSID", "AuthMode", "FirstSeen", "Channel", "Frequency", "RSSI", "CurrentLatitude",
                    "CurrentLongitude", "AltitudeMeters", "AccuracyMeters", "RCOIs", "MfgrId", "Type"]:
            fail("%s: WiGLE columns %s" % (name, head))
        for r in rows[2:]:
            n["wigle"] += 1
            if len(r) != 14: fail("%s: %d columns: %s" % (name, len(r), r)); continue
            if not re.match(r"^([0-9a-f]{2}:){5}[0-9a-f]{2}$", r[0]): fail("%s: MAC %s" % (name, r[0]))
            datetime.datetime.strptime(r[3], "%Y-%m-%d %H:%M:%S")
            if r[13] not in ("WIFI", "BLE"): fail("%s: type %s" % (name, r[13]))
            if not (-90 <= float(r[7]) <= 90 and -180 <= float(r[8]) <= 180): fail("%s: position %s" % (name, r))
            if r[4]: int(r[4])
            if r[5]: int(r[5])
            int(r[6]); int(r[9]); float(r[10])
            if r[12]: int(r[12])
            if r[11]: fail("%s: RCOIs %s" % (name, r[11]))
            if r[13] == "BLE" and (r[2] != "Misc [LE]" or r[4] != "0" or r[5]): fail("%s: BLE row %s" % (name, r))
            if r[13] == "WIFI" and r[2] and not re.match(r"^(\[[A-Z0-9+-]+\])*\[ESS\]$", r[2]): fail("%s: AuthMode %s" % (name, r[2]))
        continue
    head = rows[0]
    if name.startswith("drones"):
        mm = ["timestamp", "alias", "mac", "rssi", "drone_lat", "drone_long", "drone_altitude", "pilot_lat", "pilot_long",
              "basic_id", "faa_data"]
        if head[:11] != mm: fail("%s: not drone-mesh-mapper's columns first: %s" % (name, head[:11]))
    for r in rows[1:]:
        n["csv"] += 1
        if len(r) != len(head): fail("%s: %d fields for %d columns: %s" % (name, len(r), len(head), r))
        d = dict(zip(head, r))
        if "faa_data" in d: json.loads(d["faa_data"])
        for k in ("utc", "timestamp", "start", "end"):
            if d.get(k): datetime.datetime.strptime(d[k], "%Y-%m-%dT%H:%M:%S.%fZ")
for p in sorted(glob.glob(os.path.join(s4, "*.jsonl"))):
    for l in open(p, encoding="utf-8"):
        n["jsonl"] += 1
        try: json.loads(l)
        except ValueError: fail("%s: not JSON: %s" % (p, l[:120]))
print("card files: %d CSV rows, %d WiGLE rows, %d JSONL lines, %d KML files checked, %d bad" % (n["csv"], n["wigle"], n["jsonl"], n["kml"], bad))
sys.exit(1 if bad or not n["kml"] or not n["wigle"] else 0)
EOF
    then echo "PASS  card files"; else echo "FAIL  card files"; fail=1; fi
    if python3 - "$OUT/wd_lines.txt" <<'EOF'
import json, sys
live, bad, replays, same = {}, 0, 0, 0
lines = open(sys.argv[1], encoding="utf-8", errors="replace").read().splitlines()
for l in lines:
    head, _, body = l.partition(" ")
    if head not in ("WD", "WDR", "WDSINCE", "WDDONE", "WDST"):
        continue
    try:
        j = json.loads(body)
    except ValueError:
        bad += 1
        print("not JSON:", l[:160])
        continue
    if head == "WD" and "node" not in j:     # a line relayed from the mesh has no boot or seq
        live[(j["boot"], j["seq"])] = j
    elif head == "WDR":
        replays += 1
        age = j.pop("age")
        was = live.get((j["boot"], j["seq"]))
        if was is not None:
            same += 1
            if was != j or not isinstance(age, int) or age < 0:
                bad += 1
                print("replayed line differs from its live line:\n ", was, "\n ", j)
print("json: %d lines, %d replays, %d checked against their live line, %d bad" % (len(lines), replays, same, bad))
sys.exit(1 if bad or not same else 0)
EOF
    then echo "PASS  json"; else echo "FAIL  json"; fail=1; fi
    if python3 - "$OUT/det_lines.txt" <<'EOF'
import json, sys
live, bad, replays, same, n = {}, 0, 0, 0, 0
lines = open(sys.argv[1], encoding="utf-8", errors="replace").read().splitlines()
heads = ("DETR", "DETSINCE", "DETDONE", "DETST", "ALIASL", "DASHDET", "FAA", "RID")
for l in lines:
    if l.startswith("{"):
        head, body = "DET", l
    else:
        head, _, body = l.partition(" ")
        if head not in heads:
            continue
    n += 1
    try:
        j = json.loads(body)
    except ValueError:
        bad += 1
        print("not JSON:", l[:160])
        continue
    if head in ("DET", "RID") and "seq" in j:
        live[(j["boot"], j["seq"])] = j
    elif head == "DETR":
        replays += 1
        age, t = j.pop("age"), j.pop("t")
        was = live.get((j["boot"], j["seq"]))
        if was is not None:
            same += 1
            kind = "rid" if "src" in was else "det"
            if was != j or t != kind or not isinstance(age, int) or age < 0:
                bad += 1
                print("replayed catch differs from its live line:\n ", was, "\n ", t, j)
print("det json: %d lines, %d replays, %d checked against their live line, %d bad" % (n, replays, same, bad))
sys.exit(1 if bad or not same else 0)
EOF
    then echo "PASS  det json"; else echo "FAIL  det json"; fail=1; fi
    if python3 - "$OUT/rid_lines.txt" <<'EOF'
import json, sys
n, bad = 0, 0
for l in open(sys.argv[1], encoding="utf-8", errors="replace").read().splitlines():
    if not l.startswith("RID "):
        continue
    n += 1
    try:
        json.loads(l[4:])
    except ValueError:
        bad += 1
        print("not JSON:", l[:160])
print("rid json: %d lines, %d bad" % (n, bad))
sys.exit(1 if bad or not n else 0)
EOF
    then echo "PASS  rid json"; else echo "FAIL  rid json"; fail=1; fi
fi

sg_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/siggen_test.cpp -o "$OUT/siggen_test" || sg_ok=0
if [ $sg_ok = 1 ] && "$OUT/siggen_test" >"$OUT/siggen_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' siggen_test "$(tail -1 "$OUT/siggen_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' siggen_test "$OUT/siggen_test.log"
    grep -E '^FAIL' "$OUT/siggen_test.log" | head -20
    fail=1
fi
pl_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/pkt_line_test.cpp -o "$OUT/pkt_line_test" || pl_ok=0
if [ $pl_ok = 1 ] && "$OUT/pkt_line_test" >"$OUT/pkt_line_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' pkt_line_test "$(tail -1 "$OUT/pkt_line_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' pkt_line_test "$OUT/pkt_line_test.log"
    grep -E '^FAIL' "$OUT/pkt_line_test.log" | head -20
    fail=1
fi
ps_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/pkt_share_test.cpp -o "$OUT/pkt_share_test" || ps_ok=0
if [ $ps_ok = 1 ] && "$OUT/pkt_share_test" >"$OUT/pkt_share_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' pkt_share_test "$(tail -1 "$OUT/pkt_share_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' pkt_share_test "$OUT/pkt_share_test.log"
    grep -E '^FAIL' "$OUT/pkt_share_test.log" | head -20
    fail=1
fi
bl_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/oui_mesh/src test/host/btle_ll_test.cpp -o "$OUT/btle_ll_test" || bl_ok=0
if [ $bl_ok = 1 ] && "$OUT/btle_ll_test" >"$OUT/btle_ll_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' btle_ll_test "$(tail -1 "$OUT/btle_ll_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' btle_ll_test "$OUT/btle_ll_test.log"
    grep -E '^FAIL' "$OUT/btle_ll_test.log" | head -20
    fail=1
fi
tk_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/talk_core.c -o "$OUT/talk_core.o" || tk_ok=0
[ $tk_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/talk_test.cpp \
    "$OUT/talk_core.o" -o "$OUT/talk_test" || tk_ok=0
if [ $tk_ok = 1 ] && "$OUT/talk_test" >"$OUT/talk_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' talk_test "$(tail -1 "$OUT/talk_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' talk_test "$OUT/talk_test.log"
    grep -E '^FAIL' "$OUT/talk_test.log" | head -20
    fail=1
fi
pv_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/piezo_voice_core.c -o "$OUT/piezo_voice_core.o" || pv_ok=0
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/voice_net.c -o "$OUT/voice_net.o" || pv_ok=0
# Opus's decoder, as lib/opus_dec/build.py builds it for the board
OD="$PWD/lib/opus_dec/src"
mkdir -p "$OUT/opus_dec"
(cd "$OUT/opus_dec" && find "$OD" -name '*.c' -print0 | xargs -0 -P 8 -n 4 ${CC:-cc} -O1 -g $SAN -w -DOPUS_BUILD -DFIXED_POINT \
    -DDISABLE_FLOAT_API -DNONTHREADSAFE_PSEUDOSTACK -DHAVE_LRINT -DHAVE_LRINTF -DOPUS_EXPORT= -iquote"$OD/opus/include" \
    -iquote"$OD/opus/src" -iquote"$OD/opus/celt" -iquote"$OD/opus/silk" -c) || pv_ok=0
[ $tk_ok = 1 ] && [ $pv_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -pthread -Wall -Wextra -Wno-missing-field-initializers \
    -I test/host/voice_stub -I lib/recon_shell/src -I lib/recon_link/src -I lib/opus_dec/src test/host/piezo_voice_test.cpp \
    "$OUT/talk_core.o" "$OUT/piezo_voice_core.o" "$OUT/voice_net.o" "$OUT"/opus_dec/*.o -o "$OUT/piezo_voice_test" || pv_ok=0
if [ $pv_ok = 1 ] && "$OUT/piezo_voice_test" >"$OUT/piezo_voice_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' piezo_voice_test "$(tail -1 "$OUT/piezo_voice_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' piezo_voice_test "$OUT/piezo_voice_test.log"
    grep -E '^FAIL' "$OUT/piezo_voice_test.log" | head -20
    fail=1
fi
vn_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I test/host test/host/voice_net_test.cpp -o "$OUT/voice_net_test" || vn_ok=0
if [ $vn_ok = 1 ] && "$OUT/voice_net_test" >"$OUT/voice_net_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' voice_net_test "$(tail -1 "$OUT/voice_net_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' voice_net_test "$OUT/voice_net_test.log"
    grep -E '^FAIL' "$OUT/voice_net_test.log" | head -20
    fail=1
fi
tv_ok=1
[ $tk_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
    -I test/host/talk_stub -I test/host/back_walk/inc -I lib/recon_shell/src -I lib/oui_mesh/src -I lib/recon_link/src \
    test/host/talk_voice_test.cpp "$OUT/talk_core.o" -o "$OUT/talk_voice_test" || tv_ok=0
if [ $tv_ok = 1 ] && "$OUT/talk_voice_test" >"$OUT/talk_voice_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' talk_voice_test "$(tail -1 "$OUT/talk_voice_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' talk_voice_test "$OUT/talk_voice_test.log"
    grep -E '^FAIL' "$OUT/talk_voice_test.log" | head -20
    fail=1
fi
# Opus's encoder, as lib/opus_enc/build.py builds it for the board; and in doubles, set as the app's is, to hold against that
OE="$PWD/lib/opus_enc/src"
opus_enc() { # <folder> [flags]
    mkdir -p "$OUT/$1"
    (cd "$OUT/$1" && shift && find "$OE" -name '*.c' -print0 | xargs -0 -P 8 -n 4 ${CC:-cc} -O1 -g $SAN -w -fsingle-precision-constant "$@" \
        -include "$OE/opus_enc_float.h" -iquote"$OE/s3" -iquote"$OE/opus/silk" -iquote"$OE/opus/silk/float" \
        -iquote"$OD/opus/include" -iquote"$OD/opus/celt" -iquote"$OD/opus/silk" -c)
}
oe_ok=$pv_ok
opus_enc opus_enc || oe_ok=0
opus_enc opus_enc_app -DOPUS_ENC_DOUBLE -DOPUS_ENC_LOSS=15 || oe_ok=0
[ $oe_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/opus_dec/src -I lib/opus_enc/src -c test/host/opus_enc_test.cpp \
    -o "$OUT/opus_enc_test.o" || oe_ok=0
for how in opus_enc opus_enc_app; do
    [ $oe_ok = 1 ] && $CXX $SAN "$OUT/opus_enc_test.o" "$OUT/$how"/*.o "$OUT"/opus_dec/*.o -o "$OUT/${how}_test" || oe_ok=0
done
if [ $oe_ok = 1 ] && "$OUT/opus_enc_test" >"$OUT/opus_enc_test.log" 2>&1 && "$OUT/opus_enc_app_test" app >>"$OUT/opus_enc_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' opus_enc_test "$(tail -2 "$OUT/opus_enc_test.log" | paste -sd ' ' -)"
else
    printf 'FAIL  %-14s (see %s)\n' opus_enc_test "$OUT/opus_enc_test.log"
    grep -E '^FAIL' "$OUT/opus_enc_test.log" | head -20
    fail=1
fi
to_ok=$oe_ok
[ $tk_ok = 1 ] || to_ok=0
TO="-std=gnu++17 -O1 -g $SAN -pthread -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -I test/host/opus_stub
    -I test/host/talk_stub -I test/host/back_walk/inc -I test/host -I lib/recon_shell/src -I lib/oui_mesh/src -I lib/recon_link/src
    -I lib/opus_enc/src -I lib/opus_dec/src"
[ $to_ok = 1 ] && $CXX $TO -Dopus_enc_run=timed_opus_enc_run -c lib/recon_shell/src/talk_opus.cpp -o "$OUT/talk_opus.o" || to_ok=0
[ $to_ok = 1 ] && $CXX $TO test/host/talk_opus_test.cpp "$OUT/talk_opus.o" "$OUT/talk_core.o" "$OUT"/opus_enc/*.o "$OUT"/opus_dec/*.o \
    -o "$OUT/talk_opus_test" || to_ok=0
if [ $to_ok = 1 ] && "$OUT/talk_opus_test" >"$OUT/talk_opus_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' talk_opus_test "$(tail -1 "$OUT/talk_opus_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' talk_opus_test "$OUT/talk_opus_test.log"
    grep -E '^FAIL' "$OUT/talk_opus_test.log" | head -20
    fail=1
fi
ch_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/chat_core.c -o "$OUT/chat_core.o" || ch_ok=0
# the keys' primitives over OpenSSL on the host (the boards' are mbedtls: chat selftest runs the same vectors there)
SSL=${OPENSSL_PREFIX:-$(brew --prefix openssl@3 2>/dev/null || echo /usr/local/opt/openssl@3)}
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -Wno-deprecated-declarations -I lib/recon_shell/src -I "$SSL/include" \
    -c test/host/chat_crypto_host.c -o "$OUT/chat_crypto_host.o" || ch_ok=0
# ML-KEM-768 and a DM's post-quantum key, plain C (chat.cpp, and their own tests below, take them)
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -Wshadow -I lib/recon_shell/src -c lib/recon_shell/src/mlkem768.c -o "$OUT/mlkem768.o" || ch_ok=0
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -Wshadow -I lib/recon_shell/src -c lib/recon_shell/src/chat_pq.c -o "$OUT/chat_pq.o" || ch_ok=0
[ $ch_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/chat_test.cpp \
    "$OUT/chat_core.o" "$OUT/chat_crypto_host.o" -L "$SSL/lib" -lcrypto -o "$OUT/chat_test" || ch_ok=0
if [ $ch_ok = 1 ] && "$OUT/chat_test" >"$OUT/chat_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' chat_test "$(tail -1 "$OUT/chat_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' chat_test "$OUT/chat_test.log"
    grep -E '^FAIL' "$OUT/chat_test.log" | head -20
    fail=1
fi
# chat.cpp itself, as board B, over stand-ins for the Arduino core, NVS, SPIFFS and the mesh
cs_ok=$ch_ok
[ $cs_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I test/host/chat_stub -I lib/recon_shell/src \
    -c lib/recon_shell/src/chat.cpp -o "$OUT/chat_svc_chat.o" || cs_ok=0
[ $cs_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I test/host/chat_stub -I lib/recon_shell/src test/host/chat_svc_test.cpp \
    "$OUT/chat_svc_chat.o" "$OUT/chat_pq.o" "$OUT/mlkem768.o" "$OUT/chat_core.o" "$OUT/chat_crypto_host.o" -L "$SSL/lib" -lcrypto \
    -o "$OUT/chat_svc_test" || cs_ok=0
if [ $cs_ok = 1 ] && "$OUT/chat_svc_test" >"$OUT/chat_svc_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' chat_svc_test "$(tail -1 "$OUT/chat_svc_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' chat_svc_test "$OUT/chat_svc_test.log"
    grep -E '^FAIL' "$OUT/chat_svc_test.log" | head -20
    fail=1
fi
# ML-KEM-768 (lib/recon_shell/src/mlkem768.c) against OpenSSL's own (3.5 or later), byte for byte
mk_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src -I "$SSL/include" -x c++ test/host/mlkem_test.cpp \
    -L "$SSL/lib" -lcrypto -o "$OUT/mlkem_test" || mk_ok=0
if [ $mk_ok = 1 ] && "$OUT/mlkem_test" >"$OUT/mlkem_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' mlkem_test "$(tail -1 "$OUT/mlkem_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' mlkem_test "$OUT/mlkem_test.log"
    grep -E '^FAIL' "$OUT/mlkem_test.log" | head -20
    fail=1
fi
# a DM's post-quantum key: boards against each other on a simulated mesh
pq_ok=$ch_ok
[ $pq_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/chat_pq_test.cpp \
    "$OUT/chat_pq.o" "$OUT/mlkem768.o" "$OUT/chat_core.o" "$OUT/chat_crypto_host.o" -L "$SSL/lib" -lcrypto -o "$OUT/chat_pq_test" || pq_ok=0
if [ $pq_ok = 1 ] && "$OUT/chat_pq_test" >"$OUT/chat_pq_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' chat_pq_test "$(tail -1 "$OUT/chat_pq_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' chat_pq_test "$OUT/chat_pq_test.log"
    grep -E '^FAIL' "$OUT/chat_pq_test.log" | head -20
    fail=1
fi
# the sound key: its modem (to WAV and back, rooms, noise) and its protocol between simulated boards
sk_ok=1
SKEY_WAV_DIR=${SKEY_WAV_DIR:-$OUT/skey}
mkdir -p "$SKEY_WAV_DIR"
${CC:-cc} -std=c99 -O2 -g $SAN -Wall -Wextra -Wshadow -c lib/recon_shell/src/skey_modem.c -o "$OUT/skey_modem.o" || sk_ok=0
[ $sk_ok = 1 ] && $CXX -std=gnu++17 -O2 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/skey_modem_test.cpp \
    "$OUT/skey_modem.o" -o "$OUT/skey_modem_test" || sk_ok=0
if [ $sk_ok = 1 ] && "$OUT/skey_modem_test" "$SKEY_WAV_DIR" >"$OUT/skey_modem_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' skey_modem_test "$(tail -1 "$OUT/skey_modem_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' skey_modem_test "$OUT/skey_modem_test.log"
    grep -E '^FAIL' "$OUT/skey_modem_test.log" | head -20
    fail=1
fi
sp_ok=$ch_ok
[ $sk_ok = 1 ] || sp_ok=0
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -Wshadow -I lib/recon_shell/src -c lib/recon_shell/src/skey_proto.c -o "$OUT/skey_proto.o" || sp_ok=0
[ $sp_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src -I lib/oui_mesh/src -I "$SSL/include" \
    test/host/skey_proto_test.cpp "$OUT/skey_proto.o" "$OUT/skey_modem.o" "$OUT/mlkem768.o" "$OUT/chat_core.o" "$OUT/chat_crypto_host.o" \
    -L "$SSL/lib" -lcrypto -o "$OUT/skey_proto_test" || sp_ok=0
if [ $sp_ok = 1 ] && "$OUT/skey_proto_test" >"$OUT/skey_proto_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' skey_proto_test "$(tail -1 "$OUT/skey_proto_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' skey_proto_test "$OUT/skey_proto_test.log"
    grep -E '^FAIL' "$OUT/skey_proto_test.log" | head -20
    fail=1
fi
ft_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/fox_track_core.c -o "$OUT/fox_track_core.o" || ft_ok=0
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/fox_probe_core.c -o "$OUT/fox_probe_core.o" || ft_ok=0
[ $ft_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-format-truncation \
    -Wno-unknown-warning-option -I test/host/stubs -I lib/oui_mesh/src -I lib/recon_link/src -I lib/recon_shell/src \
    lib/recon_shell/src/fox_track.cpp lib/recon_shell/src/fox_probe.cpp lib/oui_mesh/src/rb_pace.cpp test/host/fox_track_test.cpp \
    "$OUT/fox_track_core.o" "$OUT/fox_probe_core.o" -o "$OUT/fox_track_test" || ft_ok=0
if [ $ft_ok = 1 ] && "$OUT/fox_track_test" "$OUT/fox_lines.txt" >"$OUT/fox_track_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' fox_track_test "$(tail -1 "$OUT/fox_track_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' fox_track_test "$OUT/fox_track_test.log"
    grep -E '^FAIL|ERROR|SUMMARY' "$OUT/fox_track_test.log" | head -20
    fail=1
fi
if [ $ft_ok = 1 ] && command -v python3 >/dev/null; then
    if python3 - "$OUT/fox_lines.txt" <<'EOF'
import json, re, sys
pt_keys = ["h", "i", "ago", "src", "rssi", "max", "n", "lat", "lon", "acc", "gsrc"]
est_keys = ["h", "n", "src", "hot", "cen", "fit"]
probe_keys = ["ssid", "mac", "rssi", "ch"]
srcs = ("ble", "wifi", "zigbee", "fpv", "sdr", "probe")
mac = re.compile(r'^([0-9A-F]{2}:){5}[0-9A-F]{2}$')
sub = {"hot": ["lat", "lon", "rssi", "i"], "cen": ["lat", "lon", "rssi", "n"], "fit": ["lat", "lon", "err", "p0", "pts", "ago"]}
pos = re.compile(r'"(lat|lon)":(-?\d{1,3}\.\d+)')
n, bad, pts, ests, probes = 0, 0, 0, 0, 0
def fail(msg, l):
    global bad
    bad += 1
    print(msg + ":", l[:200])
for l in open(sys.argv[1], encoding="utf-8").read().splitlines():
    head, _, body = l.partition(" ")
    n += 1
    try:
        j = json.loads(body)
    except ValueError:
        fail("not JSON", l)
        continue
    for k, v in pos.findall(body):           # every position as %.7f prints it (MCP's location filter)
        if len(v.split(".")[1]) != 7: fail("%s not 7 places" % k, l)
    if head == "FOXPT":
        pts += 1
        if list(j) != pt_keys: fail("FOXPT keys %s" % list(j), l)
        for k in ("h", "i", "ago", "rssi", "max", "n"):
            if type(j.get(k)) is not int: fail("FOXPT %s not an integer" % k, l)
        if j.get("src") not in srcs: fail("FOXPT src", l)
        if j.get("gsrc") not in ("phone", "onboard"): fail("FOXPT gsrc", l)
        if not re.search(r'"acc":\d+\.\d,', body): fail("FOXPT acc", l)
        if not (-127 <= j["rssi"] <= -1 and -127 <= j["max"] <= -1 and j["rssi"] <= j["max"] and j["n"] >= 1 and j["i"] >= 1):
            fail("FOXPT values", l)
        if not (-90 <= j["lat"] <= 90 and -180 <= j["lon"] <= 180): fail("FOXPT position", l)
    elif head == "FOXEST":
        ests += 1
        if list(j) != est_keys: fail("FOXEST keys %s" % list(j), l)
        if j.get("src") is not None and j["src"] not in srcs: fail("FOXEST src", l)
        for k, ks in sub.items():
            if j.get(k) is not None and list(j[k]) != ks: fail("FOXEST %s keys %s" % (k, list(j[k])), l)
    elif head == "FOXPROBE":
        probes += 1
        if list(j) != probe_keys: fail("FOXPROBE keys %s" % list(j), l)
        if type(j.get("ssid")) is not str or not j["ssid"] or not mac.match(str(j.get("mac"))): fail("FOXPROBE ssid, mac", l)
        if type(j.get("rssi")) is not int or not -127 <= j["rssi"] <= -1 or type(j.get("ch")) is not int: fail("FOXPROBE values", l)
        if "lat" in j or "lon" in j: fail("FOXPROBE with a position", l)
    else:
        fail("not a fox line", l)
print("fox json: %d lines, %d FOXPT, %d FOXEST, %d FOXPROBE, %d bad" % (n, pts, ests, probes, bad))
sys.exit(1 if bad or not pts or not ests or not probes else 0)
EOF
    then echo "PASS  fox json"; else echo "FAIL  fox json"; fail=1; fi
fi
fp_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/fox_probe_core.c -o "$OUT/fox_probe_core.o" || fp_ok=0
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/fox_track_core.c -o "$OUT/fox_track_core_fp.o" || fp_ok=0
[ $fp_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/fox_probe_test.cpp \
    "$OUT/fox_probe_core.o" "$OUT/fox_track_core_fp.o" -o "$OUT/fox_probe_test" || fp_ok=0
if [ $fp_ok = 1 ] && "$OUT/fox_probe_test" "$OUT/probe_lines.txt" >"$OUT/fox_probe_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' fox_probe_test "$(tail -1 "$OUT/fox_probe_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' fox_probe_test "$OUT/fox_probe_test.log"
    grep -E '^FAIL|ERROR|SUMMARY' "$OUT/fox_probe_test.log" | head -20
    fp_ok=0
    fail=1
fi
if [ $fp_ok = 1 ] && command -v python3 >/dev/null; then
    if python3 - "$OUT/probe_lines.txt" <<'EOF'
import json, re, sys
probe_keys = ["ssid", "mac", "rssi", "ch"]
fox_keys = ["target", "rssi", "ago", "tracking", "buzzer", "led", "sweep"]
hunt_keys = fox_keys + ["probe", "pmac", "pago"]
mac = re.compile(r'^([0-9A-F]{2}:){5}[0-9A-F]{2}$')
n, bad, probes, foxes, hunts = 0, 0, 0, 0, 0
def fail(msg, l):
    global bad
    bad += 1
    print(msg + ":", l[:200])
def ints(j, *ks):
    return all(type(j.get(k)) is int for k in ks)
for l in open(sys.argv[1], encoding="utf-8").read().splitlines():
    n += 1
    head, _, body = l.partition(" ")
    try:
        j = json.loads(body)
    except ValueError:
        fail("not JSON", l)
        continue
    if head == "FOXPROBE":
        probes += 1
        if list(j) != probe_keys: fail("FOXPROBE keys %s" % list(j), l)
        elif type(j["ssid"]) is not str or not j["ssid"] or len(j["ssid"]) > 32: fail("FOXPROBE ssid", l)
        elif type(j["mac"]) is not str or not mac.match(j["mac"]): fail("FOXPROBE mac", l)
        elif not ints(j, "rssi", "ch") or not -127 <= j["rssi"] <= -1 or not 0 <= j["ch"] <= 255: fail("FOXPROBE values", l)
    elif head == "FOX":
        foxes += 1
        keys = list(j)
        if keys == hunt_keys:
            hunts += 1
            if j["target"] != "" or type(j["probe"]) is not str or not j["probe"] or len(j["probe"]) > 32: fail("FOX probe", l)
            elif type(j["pmac"]) is not str or (j["pmac"] and not mac.match(j["pmac"])): fail("FOX pmac", l)
            elif type(j["pago"]) is not int or j["pago"] < -1 or (j["pago"] == -1) != (j["pmac"] == ""): fail("FOX pago", l)
        elif keys != fox_keys:
            fail("FOX keys %s" % keys, l)
        if not ints(j, "rssi", "ago") or any(type(j.get(k)) is not bool for k in ("tracking", "buzzer", "led")) or \
           j.get("sweep") not in ("once", "continuous") or type(j.get("target")) is not str:
            fail("FOX values", l)
    else:
        fail("not a probe hunt's line", l)
    if re.search(r'"(lat|lon)":', body): fail("a position", l)
print("probe json: %d lines, %d FOXPROBE, %d FOX (%d of a probe hunt), %d bad" % (n, probes, foxes, hunts, bad))
sys.exit(1 if bad or not probes or not hunts or foxes == hunts else 0)
EOF
    then echo "PASS  probe json"; else echo "FAIL  probe json"; fail=1; fi
fi
ba_ok=1
${CC:-cc} -std=gnu11 -O1 -g $SAN -Wall -Wextra -I lib/clip_jpg -c lib/clip_jpg/clip_jpg.c -o "$OUT/clip_jpg.o" || ba_ok=0
$CXX -std=gnu++20 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src -I lib/clip_jpg test/host/boot_art_test.cpp "$OUT/clip_jpg.o" -o "$OUT/boot_art_test" || ba_ok=0
if [ $ba_ok = 1 ] && "$OUT/boot_art_test" >"$OUT/boot_art_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' boot_art_test "$(tail -1 "$OUT/boot_art_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' boot_art_test "$OUT/boot_art_test.log"
    grep -E '^FAIL' "$OUT/boot_art_test.log" | head -20
    fail=1
fi
sw_ok=1
$CXX -std=gnu++20 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/sd_wake_test.cpp -o "$OUT/sd_wake_test" || sw_ok=0
if [ $sw_ok = 1 ] && "$OUT/sd_wake_test" >"$OUT/sd_wake_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' sd_wake_test "$(tail -1 "$OUT/sd_wake_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' sd_wake_test "$OUT/sd_wake_test.log"
    grep -E '^FAIL' "$OUT/sd_wake_test.log" | head -20
    fail=1
fi
sz_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/sd_zeros_test.cpp -o "$OUT/sd_zeros_test" || sz_ok=0
if [ $sz_ok = 1 ] && "$OUT/sd_zeros_test" >"$OUT/sd_zeros_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' sd_zeros_test "$(tail -1 "$OUT/sd_zeros_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' sd_zeros_test "$OUT/sd_zeros_test.log"
    grep -E '^FAIL' "$OUT/sd_zeros_test.log" | head -20
    fail=1
fi
mp_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/map_pack_test.cpp -o "$OUT/map_pack_test" || mp_ok=0
if [ $mp_ok = 1 ] && "$OUT/map_pack_test" >"$OUT/map_pack_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' map_pack_test "$(tail -1 "$OUT/map_pack_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' map_pack_test "$OUT/map_pack_test.log"
    grep -E '^FAIL' "$OUT/map_pack_test.log" | head -20
    fail=1
fi
bh_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/boot_chime_core.c -o "$OUT/boot_chime_core.o" || bh_ok=0
[ $bh_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/boot_chime_test.cpp \
    "$OUT/boot_chime_core.o" -o "$OUT/boot_chime_test" || bh_ok=0
if [ $bh_ok = 1 ] && "$OUT/boot_chime_test" >"$OUT/boot_chime_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' boot_chime_test "$(tail -1 "$OUT/boot_chime_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' boot_chime_test "$OUT/boot_chime_test.log"
    grep -E '^FAIL' "$OUT/boot_chime_test.log" | head -20
    fail=1
fi
rh_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/reboot_hold_core.c -o "$OUT/reboot_hold_core.o" || rh_ok=0
[ $rh_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/reboot_hold_test.cpp \
    "$OUT/reboot_hold_core.o" -o "$OUT/reboot_hold_test" || rh_ok=0
if [ $rh_ok = 1 ] && "$OUT/reboot_hold_test" >"$OUT/reboot_hold_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' reboot_hold_test "$(tail -1 "$OUT/reboot_hold_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' reboot_hold_test "$OUT/reboot_hold_test.log"
    grep -E '^FAIL' "$OUT/reboot_hold_test.log" | head -20
    fail=1
fi
btn_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/button_core.c -o "$OUT/button_core.o" || btn_ok=0
[ $btn_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/button_core_test.cpp \
    "$OUT/button_core.o" -o "$OUT/button_core_test" || btn_ok=0
if [ $btn_ok = 1 ] && "$OUT/button_core_test" >"$OUT/button_core_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' button_core_test "$(tail -1 "$OUT/button_core_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' button_core_test "$OUT/button_core_test.log"
    grep -E '^FAIL' "$OUT/button_core_test.log" | head -20
    fail=1
fi
bridge_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/oui_mesh/src/bridge_core.c -o "$OUT/bridge_core.o" || bridge_ok=0
[ $bridge_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/oui_mesh/src test/host/bridge_core_test.cpp \
    "$OUT/bridge_core.o" -o "$OUT/bridge_core_test" || bridge_ok=0
if [ $bridge_ok = 1 ] && "$OUT/bridge_core_test" >"$OUT/bridge_core_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' bridge_core_test "$(tail -1 "$OUT/bridge_core_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' bridge_core_test "$OUT/bridge_core_test.log"
    grep -E '^FAIL' "$OUT/bridge_core_test.log" | head -20
    fail=1
fi
sense_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/oui_mesh/src/sense_core.c -o "$OUT/sense_core.o" || sense_ok=0
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -I lib/oui_mesh/src -c sensor-node/src/mr60_core.c -o "$OUT/mr60_core.o" || sense_ok=0
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/oui_mesh/src/sense_store.c -o "$OUT/sense_store.o" || sense_ok=0
sense_objs=$sense_ok   # the radar's core built (mr60_agree_test below needs it, whatever sense_test says)
[ $sense_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/oui_mesh/src -I sensor-node/src \
    test/host/sense_test.cpp "$OUT/sense_core.o" "$OUT/mr60_core.o" "$OUT/sense_store.o" -o "$OUT/sense_test" || sense_ok=0
if [ $sense_ok = 1 ] && "$OUT/sense_test" "$OUT/sense_lines.txt" >"$OUT/sense_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' sense_test "$(tail -1 "$OUT/sense_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' sense_test "$OUT/sense_test.log"
    grep -E '^FAIL' "$OUT/sense_test.log" | head -20
    sense_ok=0
    fail=1
fi
if ! $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/oui_mesh/src test/host/cpz_link_test.cpp "$OUT/sense_core.o" "$OUT/sense_store.o" -o "$OUT/cpz_link_test" || ! "$OUT/cpz_link_test"; then
    fail=1
fi
if ! $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/oui_mesh/src test/host/cpz_reply_test.cpp -o "$OUT/cpz_reply_test" || ! "$OUT/cpz_reply_test"; then
    fail=1
fi
if ! $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/oui_mesh/src test/host/cpz_plot_test.cpp -o "$OUT/cpz_plot_test" || ! "$OUT/cpz_plot_test"; then
    fail=1
fi
agree_ok=$sense_objs
[ $agree_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/oui_mesh/src -I sensor-node/src \
    test/host/mr60_agree_test.cpp "$OUT/mr60_core.o" "$OUT/sense_core.o" -o "$OUT/mr60_agree_test" || agree_ok=0
if [ $agree_ok = 1 ] && "$OUT/mr60_agree_test" >"$OUT/mr60_agree_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' mr60_agree_test "$(tail -1 "$OUT/mr60_agree_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' mr60_agree_test "$OUT/mr60_agree_test.log"
    grep -E '^FAIL' "$OUT/mr60_agree_test.log" | head -20
    fail=1
fi
if [ $sense_ok = 1 ] && command -v python3 >/dev/null; then
    if python3 - "$OUT/sense_lines.txt" <<'EOF'
import json, re, sys
node = re.compile(r'^[0-9A-F]{6}$')
n, bad = 0, 0
for l in open(sys.argv[1], encoding="utf-8").read().splitlines():
    n += 1
    head, _, body = l.partition(" ")
    try:
        o = json.loads(body)
    except ValueError as e:
        bad += 1
        print("not JSON:", l[:200], e)
        continue
    if head == "TRACK":
        tg = o.get("tg", []) if isinstance(o, dict) else None
        if not isinstance(o, dict) or list(o)[:4] != ["node", "seq", "pres", "n"] or not node.match(o["node"]) \
                or o["pres"] not in (0, 1) or not isinstance(tg, list) or len(tg) > 3 \
                or any(not isinstance(p, list) or len(p) != 3 or not all(isinstance(v, (int, float)) for v in p) for p in tg) \
                or (o["pres"] == 0 and (o["n"] != 0 or "tg" in o or "dist" in o)):
            bad += 1
            print("not a TRACK line:", l[:200])
        continue
    if head != "SENSE" or not isinstance(o, dict) or list(o)[:3] != ["node", "seq", "ev"] \
            or not node.match(o["node"]) or o["ev"] not in (0, 1) or not isinstance(o.get("kind"), str):
        bad += 1
        print("not a SENSE line:", l[:200])
print("%d SENSE and TRACK lines, %d bad" % (n, bad))
sys.exit(1 if bad or n < 6 else 0)
EOF
    then
        echo "PASS  sense_lines    every SENSE and TRACK line is one JSON object: node, seq, then the sensor's own"
    else
        echo "FAIL  sense_lines    a SENSE line that is not JSON (see above)"
        fail=1
    fi
fi

tr_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/tracker_core.c -o "$OUT/tracker_core.o" || tr_ok=0
[ $tr_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/tracker_test.cpp \
    "$OUT/tracker_core.o" -o "$OUT/tracker_test" || tr_ok=0
if [ $tr_ok = 1 ] && "$OUT/tracker_test" ${TRACKER_PNG_DIR:+"$TRACKER_PNG_DIR"} >"$OUT/tracker_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' tracker_test "$(tail -1 "$OUT/tracker_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' tracker_test "$OUT/tracker_test.log"
    grep -E '^FAIL' "$OUT/tracker_test.log" | head -20
    fail=1
fi

ra_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/radar_array_core.c -o "$OUT/radar_array_core.o" || ra_ok=0
[ $ra_ok = 1 ] && ${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/array_tracker_core.c -o "$OUT/array_tracker_core.o" || ra_ok=0
[ $ra_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/radar_array_test.cpp \
    "$OUT/radar_array_core.o" "$OUT/array_tracker_core.o" -o "$OUT/radar_array_test" || ra_ok=0
if [ $ra_ok = 1 ] && "$OUT/radar_array_test" >"$OUT/radar_array_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' radar_array_test "$(tail -1 "$OUT/radar_array_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' radar_array_test "$OUT/radar_array_test.log"
    grep -E '^FAIL' "$OUT/radar_array_test.log" | head -20
    fail=1
fi

ota_ok=1
OTA_F="-std=gnu++17 -O1 -g $SAN -Wall -Wno-unused-function -Wno-format-truncation -Wno-unknown-warning-option
    -I test/host/ota_stubs -I test/host/stubs -I lib/oui_mesh/src -I lib/recon_link/src"
$CXX $OTA_F -DMESH_OTA_SIDE=home -c test/host/mesh_ota_test.cpp -o "$OUT/mesh_ota_home.o" || ota_ok=0
[ $ota_ok = 1 ] && $CXX $OTA_F -DMESH_OTA_SIDE=node -c test/host/mesh_ota_test.cpp -o "$OUT/mesh_ota_node.o" || ota_ok=0
[ $ota_ok = 1 ] && $CXX $OTA_F -DMESH_OTA_SIDE=node2 -c test/host/mesh_ota_test.cpp -o "$OUT/mesh_ota_node2.o" || ota_ok=0
[ $ota_ok = 1 ] && $CXX $OTA_F -c test/host/mesh_ota_test.cpp -o "$OUT/mesh_ota_main.o" || ota_ok=0
[ $ota_ok = 1 ] && $CXX $SAN "$OUT/mesh_ota_home.o" "$OUT/mesh_ota_node.o" "$OUT/mesh_ota_node2.o" "$OUT/mesh_ota_main.o" \
    -o "$OUT/mesh_ota_test" || ota_ok=0
if [ $ota_ok = 1 ] && "$OUT/mesh_ota_test" >"$OUT/mesh_ota_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' mesh_ota_test "$(tail -1 "$OUT/mesh_ota_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' mesh_ota_test "$OUT/mesh_ota_test.log"
    grep -E '^FAIL|ERROR|SUMMARY' "$OUT/mesh_ota_test.log" | head -20
    fail=1
fi
bt_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c lib/recon_shell/src/batt_core.c -o "$OUT/batt_core.o" || bt_ok=0
[ $bt_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/batt_test.cpp \
    "$OUT/batt_core.o" -o "$OUT/batt_test" || bt_ok=0
if [ $bt_ok = 1 ] && "$OUT/batt_test" >"$OUT/batt_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' batt_test "$(tail -1 "$OUT/batt_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' batt_test "$OUT/batt_test.log"
    grep -E '^FAIL' "$OUT/batt_test.log" | head -20
    fail=1
fi
fx_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/fx_test.cpp -o "$OUT/fx_test" || fx_ok=0
if [ $fx_ok = 1 ] && "$OUT/fx_test" >"$OUT/fx_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' fx_test "$(tail -1 "$OUT/fx_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' fx_test "$OUT/fx_test.log"
    grep -E '^FAIL' "$OUT/fx_test.log" | head -20
    fail=1
fi
tp_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/thermal_pic_test.cpp \
    -o "$OUT/thermal_pic_test" || tp_ok=0
$CXX -std=gnu++17 -O2 -Wall -Wextra -I lib/recon_shell/src test/host/thermal_pic_test.cpp \
    -o "$OUT/thermal_pic_speed" || tp_ok=0
if [ $tp_ok = 1 ] && "$OUT/thermal_pic_test" >"$OUT/thermal_pic_test.log" 2>&1 &&
    "$OUT/thermal_pic_speed" --speed >>"$OUT/thermal_pic_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' thermal_pic "$(grep ' checks, ' "$OUT/thermal_pic_test.log" | paste -sd ';' -)"
else
    printf 'FAIL  %-14s (see %s)\n' thermal_pic "$OUT/thermal_pic_test.log"
    grep -E '^FAIL' "$OUT/thermal_pic_test.log" | head -20
    fail=1
fi
fb_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -I lib/oui_mesh/src -c lib/recon_shell/src/feedback_core.c \
    -o "$OUT/feedback_core.o" || fb_ok=0
[ $fb_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src -I lib/oui_mesh/src \
    test/host/feedback_test.cpp "$OUT/feedback_core.o" -o "$OUT/feedback_test" || fb_ok=0
if [ $fb_ok = 1 ] && "$OUT/feedback_test" >"$OUT/feedback_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' feedback_test "$(tail -1 "$OUT/feedback_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' feedback_test "$OUT/feedback_test.log"
    grep -E '^FAIL' "$OUT/feedback_test.log" | head -20
    fail=1
fi
tc_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src -c lib/recon_shell/src/torch_core.c \
    -o "$OUT/torch_core.o" || tc_ok=0
[ $tc_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src test/host/torch_test.cpp \
    "$OUT/torch_core.o" -o "$OUT/torch_test" || tc_ok=0
if [ $tc_ok = 1 ] && "$OUT/torch_test" >"$OUT/torch_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' torch_test "$(tail -1 "$OUT/torch_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' torch_test "$OUT/torch_test.log"
    grep -E '^FAIL' "$OUT/torch_test.log" | head -20
    fail=1
fi
ff_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src -c lib/recon_shell/src/hold_core.c \
    -o "$OUT/hold_core.o" || ff_ok=0
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src -c lib/recon_shell/src/fox_feel_core.c \
    -o "$OUT/fox_feel_core.o" || ff_ok=0
[ $ff_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src -I lib/oui_mesh/src \
    test/host/fox_feel_test.cpp "$OUT/hold_core.o" "$OUT/fox_feel_core.o" "$OUT/feedback_core.o" \
    -o "$OUT/fox_feel_test" || ff_ok=0
if [ $ff_ok = 1 ] && "$OUT/fox_feel_test" >"$OUT/fox_feel_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' fox_feel_test "$(tail -1 "$OUT/fox_feel_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' fox_feel_test "$OUT/fox_feel_test.log"
    grep -E '^FAIL' "$OUT/fox_feel_test.log" | head -20
    fail=1
fi
bz_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -pthread -Wall -Wextra -I test/host/buzz_stub -I lib/oui_mesh/src \
    test/host/buzz_test.cpp -o "$OUT/buzz_test" || bz_ok=0
if [ $bz_ok = 1 ] && "$OUT/buzz_test" >"$OUT/buzz_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' buzz_test "$(tail -1 "$OUT/buzz_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' buzz_test "$OUT/buzz_test.log"
    grep -E '^FAIL' "$OUT/buzz_test.log" | head -20
    fail=1
fi
ls_ok=1
$CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I test/host/led_stub -isystem test/host/back_walk/inc \
    -I lib/recon_shell/src -I lib/oui_mesh/src -I lib/recon_link/src test/host/led_switch_test.cpp \
    -o "$OUT/led_switch_test" || ls_ok=0
if [ $ls_ok = 1 ] && "$OUT/led_switch_test" >"$OUT/led_switch_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' led_switch_test "$(tail -1 "$OUT/led_switch_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' led_switch_test "$OUT/led_switch_test.log"
    grep -E '^FAIL' "$OUT/led_switch_test.log" | head -20
    fail=1
fi
# The C5VRX image (firmware/c5vrx, ESP-IDF) keeps its own copies of the link's header and the lights'
# engine: the engine byte for byte, every define of its link header the same value here.
c5vrx=../c5vrx/main
if [ -d "$c5vrx" ]; then
    same=1
    cmp -s lib/recon_shell/src/fx_core.h "$c5vrx/fx_core.h" || { echo "  c5vrx/main/fx_core.h differs"; same=0; }
    while read -r name val; do
        here=$(awk -v n="$name" '$1 == "#define" && $2 == n { print $3; exit }' lib/recon_shell/src/link_proto.h)
        [ "$here" = "$val" ] || { echo "  $name: $val in c5vrx, '${here}' here"; same=0; }
    done < <(awk '$1 == "#define" && NF >= 3 && $2 !~ /\(/ { print $2, $3 }' "$c5vrx/link_proto.h")
    if [ $same = 1 ]; then
        echo "PASS  fx_same        c5vrx's fx_core.h the same bytes, its link_proto.h defines the same values"
    else
        echo "FAIL  fx_same        c5vrx's copies differ (see above)"
        fail=1
    fi
fi
# The Recon's own ESP-SDR build (firmware/esp-sdr-c5, ESP-IDF, GPL): its board logic as patch 0002 adds
# it (main/recon/, taken out of the patch: the build's clone is not kept here), against the S3's side.
patch2=$(ls ../esp-sdr-c5/patches/0002-*.patch 2>/dev/null | head -1)
if [ -n "$patch2" ]; then
    er="$OUT/espsdr_recon"
    rm -rf "$er"
    mkdir -p "$er"
    pfx=$(git rev-parse --show-prefix 2>/dev/null)   # git apply takes paths from the repository's top
    er_ok=1
    git apply --include="$pfx$er/main/recon/*" --directory="$pfx$er" "$patch2" && [ -f "$er/main/recon/recon_core.h" ] || er_ok=0
    # as ESP-IDF builds it: C, every warning an error
    [ $er_ok = 1 ] && printf '#include "recon_core.h"\n' | ${CC:-cc} -std=gnu99 -Wall -Wextra -Werror -fsyntax-only \
        -I "$er/main/recon" -x c - || er_ok=0
    [ $er_ok = 1 ] && cmp -s "$SDR/fx_core.h" "$er/main/recon/fx_core.h" || { [ $er_ok = 1 ] && echo "  the patch's fx_core.h differs"; er_ok=0; }
    [ $er_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I "$er/main/recon" -I "$SDR" \
        test/host/espsdr_recon_test.cpp "$OUT/sdr_proto.o" -o "$OUT/espsdr_recon_test" || er_ok=0
    if [ $er_ok = 1 ] && "$OUT/espsdr_recon_test" >"$OUT/espsdr_recon_test.log" 2>&1; then
        printf 'PASS  %-14s %s\n' espsdr_recon_test "$(tail -1 "$OUT/espsdr_recon_test.log")"
    else
        printf 'FAIL  %-14s (see %s)\n' espsdr_recon_test "$OUT/espsdr_recon_test.log"
        grep -E '^FAIL' "$OUT/espsdr_recon_test.log" 2>/dev/null | head -20
        fail=1
    fi
fi

gr_ok=1
${CC:-cc} -std=c99 -O1 -g $SAN -Wall -Wextra -c sky-spy-c5/src/mlx90640_core.c -o "$OUT/mlx90640_core.o" || gr_ok=0
[ $gr_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -I lib/recon_shell/src -I sky-spy-c5/src test/host/grove_test.cpp \
    lib/recon_shell/src/thermal_opts.cpp "$OUT/mlx90640_core.o" -o "$OUT/grove_test" || gr_ok=0
if [ $gr_ok = 1 ] && "$OUT/grove_test" "$OUT/grove_lines.txt" >"$OUT/grove_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' grove_test "$(tail -1 "$OUT/grove_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' grove_test "$OUT/grove_test.log"
    grep -E '^FAIL' "$OUT/grove_test.log" | head -20
    fail=1
fi
gb_ok=$gr_ok
[ $gb_ok = 1 ] && $CXX -std=gnu++17 -O1 -g $SAN -Wall -Wextra -Wno-unused-function -I test/host/grove_stub -I lib/recon_shell/src \
    -I sky-spy-c5/src test/host/grove_bus_test.cpp sky-spy-c5/src/tof/VL53L0X.cpp sky-spy-c5/src/tof/VL53L1X.cpp \
    "$OUT/mlx90640_core.o" -o "$OUT/grove_bus_test" || gb_ok=0
if [ $gb_ok = 1 ] && "$OUT/grove_bus_test" "$OUT/grove_bus_lines.txt" >"$OUT/grove_bus_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' grove_bus_test "$(tail -1 "$OUT/grove_bus_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' grove_bus_test "$OUT/grove_bus_test.log"
    grep -E '^FAIL' "$OUT/grove_bus_test.log" | head -20
    gb_ok=0
    fail=1
fi
if [ $gr_ok = 1 ] && [ $gb_ok = 1 ] && command -v python3 >/dev/null; then
    if cat "$OUT/grove_lines.txt" "$OUT/grove_bus_lines.txt" | python3 -c '
import base64, json, sys
n = bad = 0
for l in sys.stdin.read().splitlines():
    n += 1
    try:
        j = json.loads(l)
    except ValueError:
        bad += 1
        print("not JSON:", l[:200])
        continue
    if "px" in j and len(base64.b64decode(j["px"])) != j["cols"] * j["rows"]:
        bad += 1
        print("a picture of the wrong size:", l[:200])
    if "h" in j and "s" in j and j["s"] in ("mlx90640", "thermal2", "amg8833"):
        bad += 1
        print("a thermal line with an \"h\" (humidity) key:", l[:200])
print("grove json: %d lines, %d bad" % (n, bad))
sys.exit(1 if bad or not n else 0)
'; then echo "PASS  grove json"; else echo "FAIL  grove json"; fail=1; fi
fi
bw_ok=1
bash test/host/back_walk/build.sh "$OUT/back_walk" >"$OUT/back_walk_build.log" 2>&1 || bw_ok=0
if [ $bw_ok = 1 ] && "$OUT/back_walk/walk" >"$OUT/back_walk_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' back_walk_test "$(tail -1 "$OUT/back_walk_test.log")"
elif [ $bw_ok = 1 ]; then
    printf 'FAIL  %-14s (see %s)\n' back_walk_test "$OUT/back_walk_test.log"
    grep -E '^FAIL|^CRASH' "$OUT/back_walk_test.log" | head -20
    fail=1
else
    printf 'FAIL  %-14s not built (see %s)\n' back_walk_test "$OUT/back_walk_build.log"
    grep -v '^ld: warning' "$OUT/back_walk_build.log" | tail -20
    fail=1
fi
if [ $bw_ok = 1 ] && "$OUT/back_walk/midi_screen" >"$OUT/midi_screen_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' midi_screen_test "$(tail -1 "$OUT/midi_screen_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' midi_screen_test "$OUT/midi_screen_test.log"
    [ $bw_ok = 1 ] && grep -E '^FAIL' "$OUT/midi_screen_test.log" | head -20
    fail=1
fi
if [ $bw_ok = 1 ] && "$OUT/back_walk/card_screen" >"$OUT/card_screen_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' card_screen_test "$(tail -1 "$OUT/card_screen_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' card_screen_test "$OUT/card_screen_test.log"
    [ $bw_ok = 1 ] && grep -E '^FAIL' "$OUT/card_screen_test.log" | head -20
    fail=1
fi
if [ $bw_ok = 1 ] && "$OUT/back_walk/car_screen" >"$OUT/car_screen_test.log" 2>&1; then
    printf 'PASS  %-14s %s\n' car_screen_test "$(tail -1 "$OUT/car_screen_test.log")"
else
    printf 'FAIL  %-14s (see %s)\n' car_screen_test "$OUT/car_screen_test.log"
    [ $bw_ok = 1 ] && grep -E '^FAIL' "$OUT/car_screen_test.log" | head -20
    fail=1
fi
# One build stamp in the image: RB_BUILD (tools/build_stamp.py), the build the Recon reports (RST
# fw, Settings). A source writing __DATE__ " " __TIME__ as one string puts a second, later stamp in
# the image, and the app (app/lib/data/firmware.dart buildStamp: the image's newest) then never
# matches the Recon's fw after an update ("not the new build").
stamps=$(grep -rnE '__DATE__[[:space:]]*" "[[:space:]]*__TIME__' lib --include='*.c' --include='*.cpp' --include='*.h' --include='*.ino' 2>/dev/null)
if [ -z "$stamps" ]; then
    echo "PASS  one stamp      no second build stamp in the sources"
else
    echo "FAIL  one stamp      a second build stamp in the image:"
    echo "$stamps" | head -5
    fail=1
fi
exit $fail
