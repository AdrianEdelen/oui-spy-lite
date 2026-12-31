#pragma once
/**
 * grove.h - what is on the Recon's Grove port (carrier J2, the C5's GPIO8 / GPIO9).
 *
 * J2 is an HY2.0-4P Grove / M5Stack port: yellow = GPIO8, white = GPIO9, red = 3.3 V,
 * black = GND. Most M5Stack (and Seeed) sensor units talk I2C on it, so the C5 looks for
 * them there by itself: both wirings (M5Stack puts SDA on yellow, Seeed on white), every
 * address, then each answer told apart by its ID registers, and the units it knows read
 * every couple of seconds, or a few times a second what a hand moves. A unit plugged in or
 * pulled out is noticed within seconds. Behind M5Stack's PaHub each channel is looked at on
 * its own: every unit on it is found, named and read, two of a kind included.
 *
 * A serial unit is looked for first, before any I2C (grove_uart.h): M5Stack's Unit C6L with
 * Meshtastic's serial module in TEXTMSG mode, above all. Its lines go to the S3 as they come
 * (LINE GROVE_TEXT, raw UTF-8); the S3's messages go to it (CMD GROVE_TX, grove_send()).
 * M5Stack's UnitV2 camera is told by its lines (unitv2_core.h): its findings go to the S3 as
 * readings, the S3 switches its function with a GROVE_TX line (uv2_cmd()).
 *
 * M5Stack's MIDI units (midi_core.h): its Unit Synth, which only listens, is told by its wiring; its Unit
 * MIDI by the first note played into it. The S3 plays them and sets them with GROVE_CTL ("synth ...").
 *
 * To the S3 in LINE SENSOR packets (link_proto.h), JSON:
 *   {"port":"i2c","sda":8,"scl":9,"unit":"ENV III","list":"sht30@44,qmp6988@70"}   what is there
 *   {"port":"i2c",...,"unit":"PAHUB","list":"pahub@70","hub":[0,3]}                 a PaHub, units on channels 0 and 3,
 *   {"port":"hub","ch":0,"unit":"TOF","list":"vl53l0x@29"}                            ... each on a line of its own
 *   {"port":"uart","rx":8,"tx":9,"baud":38400,"unit":"MESHTASTIC"}                a serial unit ("SERIAL" until it
 *                                                                                   sends "Name: text"; "UNITV2")
 *   {"port":"uart",...,"unit":"MIDI","mode":"midi","here":1}                       picked by hand (GROVE_CTL "mode"):
 *                                                                                   here 0 while it is not plugged in
 *   {"port":"synth","pin":8,"unit":"SYNTH","list":"synth"}                         the Unit Synth on yellow
 *                                                                                   (,"mode":"synth": picked by hand)
 *   {"port":"none"}                                                                  nothing answers
 *   {"s":"sht30","a":68,"t":23.41,"h":44.2}                                          one reading ("ch":N behind a hub)
 *   {"s":"sgp30","a":88,"warmup":12}                                                 no reading yet: the seconds until one
 *                                                                                    (the TVOC unit's first 15 s after it
 *                                                                                    is set up)
 *   {"s":"uart","sent":12,"id":3}   {"s":"uart","err":"no serial unit","id":3}     a GROVE_TX message gone, or not
 *   {"s":"scales","tare":1}   {"s":"uart","baud":115200}                            a GROVE_CTL done (grove_ctl())
 *   {"s":"unitv2","fn":"Object Recognition","n":2,"o":[["person",87,120,40,200,400],...]}
 *                                                                                    the camera's findings (uv2_line())
 *   {"s":"synth","a":0,"prog":1,"vol":60,"rev":0,"thru":1}                         what is set on the synthesizer: its
 *                                                                                    instrument (1-128), volume (%), reverb
 *                                                                                    (0 none, 1-8); thru: the MIDI unit's
 *   {"s":"midi","a":0,"n":12,"mch":1,"msg":"C4 ON 100","keys":[60],"bpm":120}      played into the MIDI unit: how many
 *                                                                                    messages, the last one's channel and
 *                                                                                    words, the keys held, a clock's tempo
 * every 10 s and on every change; readings each time they are taken, one as before again only every
 * 2 s. Their keys: t (C), h (%), p (hPa), co2, eco2 (ppm), tvoc (ppb), lux, obj, amb (C), hdg (degrees),
 * ax, ay, az (g), rgb ("RRGGBB"), mm (a distance; -1: nothing in range), jx, jy (0-255), btn (0 / 1),
 * time ("HH:MM:SS", or "NOT SET"), date ("YYYY-MM-DD"), v (volts), i (amps), adc (counts of the unit's
 * full scale), pres, mot (0 / 1: someone there, something moving), wt (grams), tp (C, a thermocouple;
 * "probe":"FAULT" when it is open or shorted), warmup (seconds until a reading: a chip warming up, its
 * line carrying no reading). The radar kit (the Seeed MR60BHA2 kit on the sensor node
 * firmware, lib/oui_mesh/src/grove_radar.h) answers at 0x6E: unit "MR60BHA2", read five times a
 * second, a line on each new reading and every 2 s:
 *   {"s":"mr60","a":110,"id":"198D1C","pres":1,"dist":0.84,"hr":72,"br":14,"n":2,"lux":38,
 *    "tg":[[0.31,0.80,0.05],[-0.50,1.90,0.00]],"rng":6.0,"fov":120,"vr":1.5}
 *
 * The thermal cameras (Unit Thermal, an MLX90640; Thermal2) send their frames instead, one after
 * each subpage the camera measures (16 a second: the MLX90640 is set to that, Thermal2 goes at its
 * own setting), in LINE THERMAL packets (link_thermal_t, thermal_img.h): 32 x 24 pixels as bytes
 * between the frame's coldest and hottest, with the readings (coldest, hottest, centre,
 * surroundings) in each piece. Every 10 s while one is on the port, how its frames go:
 *   {"s":"thermal_stat","unit":"THERMAL","set":16,"subs":15.9,"lost":0,"mixed":0,"read":40.2,
 *    "readmax":44.0,"math":8.1,"mathmax":9.0,"made":15.9,"sent":15.9,"dropped":0}
 * set: subpages a second it is set to (0: its own setting); subs, made, sent: a second; lost: subpages
 * not read whole, mixed of them read across the next one's landing; read, math: ms a subpage, its
 * read from its flag to its last word and its arithmetic; dropped: frames a newer one replaced.
 *
 * The red pin is 3.3 V: units that need 5 V on it do not work here (GROVE.md has the list; the Unit
 * C6L and the UnitV2 run on their own USB: three wires to the Recon, GND, yellow and white).
 */
#include <stdint.h>

void grove_begin(void);     /* setup() */
void grove_tick(void);      /* loop(): looks, reads, reports */
bool grove_lcd_pending(void);
void grove_out(void);       /* loop(), first thing a pass: a thermal camera's newest frame to the S3, ahead of the
                             * rest the C5 sends (grove_tick sends it too) */
void grove_pause(bool on);  /* an update over the link: the port is let go meanwhile */
void grove_send(const uint8_t *p, int n, uint8_t id);   /* CMD GROVE_TX: a message for the serial unit */
void grove_ctl(const uint8_t *p, int n);                /* CMD GROVE_CTL: "tare", "baud <rate>", "synth on 60" ... */
