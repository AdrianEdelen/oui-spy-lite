#pragma once
/*
 * rb_detlog.h - every catch the Recon makes, kept for the phone app to catch up from after
 * its link was down (store and forward), as the wardrive keeps its lines (rb_wardrive.h):
 *
 *   a detection, the first time it is caught: this Recon's own (rb_mesh.cpp drainDetections)
 *     and every one the mesh relays (meshReport). A signal update (the same device heard
 *     again, "upd":1) is not a catch: its line goes out live only;
 *   a drone (rid.cpp printBody, this Recon's own and the mesh's): its first Remote ID report,
 *     then each fix while it moves, one in 0.8 s at most (one every 5 s while it sits still),
 *     and any report that says more than the last kept one (its ID, its position, its pilot's,
 *     its operator, its description). The extension the fleet's nodes add (fix time,
 *     accuracies, class, a second ID) is kept with it.
 *
 * Kept whether or not a phone or USB is linked, whatever the feed setting, numbered 1, 2, 3 ...
 * each boot under the boot id the wardrive draws at random (wdBoot(): one id a boot), in a
 * 512 KB PSRAM ring: some 7,000 detections or 3,300 drone reports. When it is full the oldest
 * go; the ones asked for and gone are counted, never skipped without a word. A firmware update
 * that finds no PSRAM for its image takes this memory too (after the wardrive's): the update
 * restarts the Recon, which ends the log anyway. Shell loop only.
 *
 * Lines (USB and the Bluetooth console). The live ones are the lines they always were, with
 * the catch's boot id and number at the end:
 *   {"mac","alias","rssi","type","match","desc","node","dom"[,"upd":1][,"lat","lon","acc","gsrc"],
 *    "boot","seq"}                                  a detection (an update has no boot or seq)
 *   RID {"mac","node","rssi","src",...,"boot","seq"}   a drone report the log kept (the ones
 *                                                     in between have no boot or seq)
 * and a catch-up's, to the link that asked alone:
 *   DETSINCE {"boot","from","to","n","lost","same"}   first: what follows, and how many of
 *            the catches asked for are older than the log's oldest
 *   DETR {"t":"det",...the detection line's fields...,"boot","seq","age"}
 *   DETR {"t":"rid",...the RID line's fields...,"boot","seq","age"}   age: ms since caught
 *   DETDONE {"boot","from","to","sent","lost"}        last (lost counts the ones the log let
 *            go while the catch-up ran too)
 *   DETST {"boot","seq","kept","oldest","span_s","log_kb","replay"}   for `det log`
 * TLM carries "detboot" and "detseq" (the newest catch's number).
 *
 * Console (rb_mesh.cpp hands it `det since` and `det log`; the Detector's own `det` verbs stay
 * with the Detector, mode_ctl.cpp):
 *   det since <boot|-> <seq> [<to>]   the catches after seq, up to to: all of this boot's when
 *        boot is not this boot's id (the Recon restarted since, or the app never had one).
 *        Paced as `wd since` is, so live lines always go first; a new one replaces one
 *        still running; a link that goes ends it. Refused over MCP: its lines would reach the
 *        link past MCP's location gate.
 *   det log                           DETST
 */
#include <Arduino.h>

#define DL_LINE_MAX 768                /* the longest: a replayed drone report with every field of its extension, about 700 */

/* A detection: printed live (when print) and, unless it is an update, numbered and kept. own:
 * this Recon caught it, so it carries where the Recon is (rb_gps). Its number (0: an update). */
uint32_t detlogDetection(const char *mac, const char *node, const char *match, const char *desc, int rssi,
                         uint8_t type, bool wifi, bool update, bool own, bool print);

/* A drone report (rid.cpp's wire body: RID_BODY_LEN, or RID_WIRE_LEN with the extension):
 * printed live (when print) as its RID line; numbered and kept when it is a catch (above). Its
 * number, 0 when not kept. */
uint32_t detlogRid(const uint8_t *body, int len, bool print);

/* The RID line of a wire body of len bytes (rid.cpp printBody's fields, in its order, then the
 * extension's as the fleet's nodes print them), with its boot id and number when seq; 0 when it
 * does not fit cap. */
int detlogRidLine(char *out, size_t cap, const uint8_t *body, int len, uint32_t seq, bool replay, uint32_t ageMs);

const char *detlogTypeCode(uint8_t type);   /* "OUI" "MAC" "CID" ... the mesh's filter types */

bool detlogConsole(const String &verb, const String &rest);   /* det since, det log; true when ours */
void detlogTick(void);                 /* rbmesh_tick: a catch-up, a slice a pass */

uint32_t detlogBoot(void);             /* this boot's id (wdBoot) */
uint32_t detlogSeq(void);              /* the newest catch's number (0: none yet this boot) */
void detlogRelease(void);              /* gives the log's PSRAM back (a firmware update needs it) */
void detlogLend(bool lend);            /* RB_QUAKE: its empty part to a game, and back (the loop) */
