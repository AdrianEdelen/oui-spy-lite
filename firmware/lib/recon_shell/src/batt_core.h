#pragma once
/**
 * batt_core.h - the Recon's battery as the display shows it: on its battery and how full, charging,
 * full, or running from USB with no cell to measure. Plain C, no hardware, tested on the host
 * (test/host/batt_test.cpp); c5_coscan.cpp feeds it and the launcher, TLM and `bat` read it.
 *
 * What it reads:
 *   - the S3's own reading of its BAT pad: GPIO10 through the display board's 316K / 160K divider
 *     (Seeed's schematic, R14 / R15), so it reads whatever the C5 runs (ESP-SDR, an update, an
 *     image with no battery line, no link at all): a pass every BATT_PASS_MS (batt_pass_s3), each
 *     the trimmed mean of 16 conversions; BATT_PASS_N passes make a reading (every 2 s), its
 *     spread how far they moved (twice the width of their middle half: a burst's passes left out;
 *     the chargers hunting jump inside it), its scatter the smaller of that and 12/5 of the median
 *     change from one pass to the next (a step inside it is one change): the passes' own noise,
 *     which the fast path's marks rise with (the scatter inside a pass is the ADC's and the USB's
 *     noise, 140-160 mV on a charging board, not the cell's);
 *   - the C5's BAT line (link_proto.h, the scanner and C5VRX), every 2 s: its pad through its 1:2
 *     divider, the spread of its 16 samples, and whether a USB host is on the C5's own USB-C, and
 *     at once ("chg") when that host comes or goes;
 * and, every pass, the display's own USB host (the S3's start-of-frame packets, HWCDC::isPlugged).
 * No pin says USB power is in (a later board could sense VBUS): a charger, a charge-only cable or
 * a computer asleep show only in the reading.
 *
 * Whose reading: the S3's, while it is a cell's and agrees with the C5's (BATT_AGREE_MV: the wiring
 * between the pads lifts one over the other while charging, never by this much). The C5's when the
 * S3's hunts or is out of range (the display's own switch off: its pad has only its charger) or
 * disagrees BATT_DISAGREE_N times in a row (a display with no divider: the pin floats), until they
 * agree again BATT_AGREE_N times. A C5 whose readings hunt never keeps the S3's out (an old C5 image
 * reads low and over 2 V wide whatever the cell does), and at a start, while the S3's passes come
 * and no reading of theirs has, its hunting says nothing: not known yet, never "no cell". A reading
 * that wide is never the cell's level. One source at a time fills the cell's history.
 *
 * The board (hardware/xiao147-carrier/README.md): the LiPo reaches both XIAOs' BAT pads through the
 * carrier's SW1, the S3's through the display's switch too. Three chargers: the carrier's MCP73831
 * (before SW1, so it charges with SW1 off) and both XIAOs' (after it). So:
 *   - SW1 off with USB in: the pads show the chargers' own output, which hunts (readings spread
 *     BATT_HUNT_MV or more, or jump BATT_JUMP_MV between readings); the hand-built units with no
 *     cell sit at a steady ~4012 mV instead;
 *   - a charger plugged in lifts the reading at once by (charge + load current) x the cell's
 *     resistance, about 45-130 mV; pulled, it drops as much, or only the load's 20-45 mV at full;
 *   - a USB host shows at once on either chip; a wall charger or a host asleep only by the reading.
 *
 * A reading is bad when its spread is BATT_HUNT_MV or more or it is out of range. A lone bad one is
 * dropped (a radio burst inside the samples); BATT_HUNT_OF of the last 4 (the S3's: never its first
 * one or two alone, a start settling), BATT_JUMPS jumps in the
 * last 8 readings, or BATT_MOVES of the last 6 unsteady (bad, or BATT_STEADY_MV from the one
 * before) is hunting: no cell to read, until BATT_CLEAN_N readings in a row are calm (good, under
 * BATT_STEADY_MV from the one before, back or not). A jump is no hunting's once the next reading
 * stays within BATT_STAY_MV of it (a step: a charger, a load), nor is one back within as much of
 * where it was two readings before, nor the one before it (a charger, or a load, in and out):
 * hunting goes anywhere. The 2 readings across a change it knows of (a host coming or going, a load
 * told of, a hold's edge, a plug the passes judged) count no jump and no move. On the battery
 * only the S3's bad readings count (its spread is its passes': loads do not widen it, and USB may
 * be in unseen: a charger on the C5's port with SW1 off); jumps and moves count on USB power only
 * (loads move a cell's reading). The C5's pad hunts only with SW1 off, and then the S3's does too:
 * while the C5's readings hunt, the S3's do with BATT_CROSS_N of their last 6 unsteady or moved,
 * back or not.
 *
 * The fast path, on the S3's passes (while they come, are a cell's and agree with the C5's): plugged
 * in, the loads move to USB and the chargers start, so the reading steps up at once; pulled, it
 * steps down as much (at full, the loads' share alone, 20-45 mV). The level now (the median of the
 * newest BATT_NOW_N passes) against the level before (the passes 1.5 to 3.5 s back). Each mark
 * rises with the passes' noise, sigma (the third widest scatter of the last BATT_NOISE_N readings
 * with no step in them, x 10/23; until 4, the newest passes' median change if more): big 3 sigma,
 * fast 3.75, weak 3, a load not told of 3, a jump between passes 6 (a lone pass off and back: none):
 *   BATT_BIG_MV or more on the newest 3 passes, alike                            plugged / pulled
 *   BATT_FAST_MV or more, held 2 passes                                          plugged / pulled
 *   BATT_WEAK_MV or more, held BATT_WEAK_IN_MS (in) or BATT_WEAK_OUT_MS (out)   a weak port, a full cell
 *            (and the median of the newest second of passes as far)
 *   ... in, only with the level BATT_CEIL_OVER_MV over the highest of late on the battery (as the
 *            passes start again: the highest of theirs, and a weak step held BATT_CEIL_LEARN_MS)
 *   ... and the step BATT_SAG_DROP_MV (or a quarter) over the drops of loads not told of still out
 *            (each BATT_SAG_DROP_MV held BATT_REST_N passes): its going only returns the level by
 *            as much: a rise (BATT_SAG_DROP_MV - 2, or judged and not past) takes off the one, or
 *            the several together, nearest its size (within a quarter, 4 mV at least); none near,
 *            none
 *   ... out, past the swing of late on USB (a sagging port leaves a share of the loads not told
 *            of on the cell): the most the level moved from the one before and came back, or
 *            stayed, with no step judged, or a step out not past it (down 1 mV each
 *            BATT_SWING_LEAK_MS), a quarter of it over (5 mV at least); the first BATT_NEED_MS
 *            charging, half the step it came in with too (BATT_FAST_MV at most)
 *   ... the passes since it (8 to 16) back half way to the level before it within BATT_UNDO_MS,
 *            or a step back there judged, or (out) 2 passes a jump over where it went (the power
 *            back, or the chargers hunting: SW1 off as the level fell): none (a run of noisy
 *            passes the same way): as it was, the lift and the charge too    (on USB: stayed)
 *   a host gone: on the battery at once, the charge as it was; then the drop needed (a third of
 *            the lift, BATT_GONE_MV to BATT_FAST_MV, 2 sigma at least) under the level while it
 *            was there, 2 passes                                                 pulled (stays)
 *            ... none within BATT_GONE_FAST_MS (and not half of it), a charge going in
 *                                                                                a computer asleep
 *            ... half of it (the lift going in steps): the readings after BATT_GONE_MS / 2
 *            ... none, at full (no lift to lose)                                 stays: the fall says
 * Not across a load the S3 tells of (batt_quiet: BATT_EDGE_MS, the passes start again after), nor
 * while the passes jump (the chargers hunting); the motor's passes (loaded) are no level. The C5
 * switching images (a hold): from its start for BATT_SWITCH_MS and from its end for
 * BATT_HOLD_EDGE_MS a step counts only BATT_SWITCH_MV and 4 sigma (40 mV at least) past the level
 * before, or before the switch if further (its load goes and comes, FPV's receiver with it), on 3
 * passes alike or the median of 5; then a last look, and the passes go on from where the level
 * settled. Through a long hold, a step in is big at once, or fast and held BATT_HOLD_EDGE_MS. While
 * it judges, the readings' own step and drop below stand down, and their fall only counts off the top
 * (BATT_TOP_MV: a charger that has finished lets the cell relax, falling for many minutes),
 * BATT_PEAK_TOP_MV under the highest on it (a pull at full too small to judge: the cell's fall on
 * the battery says it within the hour).
 *
 * External power (ext), with a cell to read:
 *   a USB host on either chip (the C5's gone after 2 lines, or 1 sent at once)  on USB, at once
 *            (back before its going was judged: the lift and the top as they were, the
 *            readings since still having it; first seen at a start whose readings were taken
 *            for the battery's, none judged before: no plug's step from them within 10 s, not
 *            even a weak port's (the passes' weak mark: BATT_WEAK_MV, 3 sigma on a noisy board),
 *            its lift was in them: BATT_LIFT_MV, the charge taken again, as for a host seen at once)
 *   the host gone                                                                on the battery, at once
 *   ... and (passes not judging) no drop in 2 readings within BATT_GONE_MS, with a
 *            charge going in (a computer asleep still charges)                   a charger, below
 *   no host: the median of the last 3 readings BATT_STEP_MV or more over the 3 before  a charger
 *            the minutes rising (3 each BATT_TREND_STEP_MV, or 10 slowly)        a charger
 *            (none judged before in the run, BATT_START_MS from its first reading at most: in
 *            since the start, its lift in every reading: BATT_LIFT_MV, the charge taken again)
 *            the first BATT_CV_FIRST_MS at BATT_CV_MV or more                    a charger
 *   a charger (not a host): the median BATT_DROP_MV under the 3 before,
 *            or BATT_PEAK_MV under the highest since it came (the source in use's: a
 *            change of source starts it again, each reads on its own scale),
 *            or the minutes falling (3 each 1 mV, BATT_FALL_MV in all; BATT_CV_FALL_MV
 *            one taken at the top: a charger there holds the reading)           on the battery
 *   the display restarted on USB power (batt_resume): as before (the charge shown, the top and its
 *            minutes too), unless the first reading fell
 * Steps are not judged within BATT_QUIET_MS of a load the S3 starts or stops (batt_quiet: the FPV
 * picture or its stream, SDR, a transmitter; a hold's edges: an image switch) or of a change of
 * source, and the minutes start again BATT_SETTLE_MS after (the cell's reading creeps back for
 * minutes after a heavy load: no charger's rise); so they do after any sudden change of
 * BATT_JOLT_MV on the battery (a load's: a charger's rise is slow). A load not told of: a drop of BATT_DROP_MV on the
 * battery (its whole history on the battery, from under BATT_SAG_TOP_MV: a reading that high is a
 * charger's) keeps the reading before it for BATT_SAG_MS, and a step up to no more than
 * BATT_SAG_OVER_MV over it is that load going, not a charger.
 *
 * A cell: in auto mode (`bat auto`, the default) the steady readings are the cell's once one has
 * been seen on this unit (learned; the caller keeps it in NVS): a steady reading under
 * BATT_NOCELL_MV, any steady reading with no USB host for BATT_HOST_LEARN_MS, steady readings after
 * the chargers hunted (SW1 switched on, on USB), or the minutes rising on a host (a charge: the
 * chargers' own output does not climb). Before that, a steady reading at or over BATT_NOCELL_MV on a
 * USB host is the chargers' output (the hand-built units: USB, never a made-up charge).
 * `bat fitted`: every steady reading is the cell; `bat none`: none is.
 *
 * The charge (batt_lipo_pct): a LiPo's resting voltage, 100 % from 4.17 V (a cell relaxed after a
 * full charge) to 0 at 3.35 V (the Recon's regulators giving out), from the cell's resting voltage
 * as the reading says it (ocv_mv): on the battery the reading plus the loads' share of it (load3,
 * load5: each source's own, learned; else BATT_LOAD_MV) and the told loads' step (ls_mv, below);
 * charging, less the charger's lift (measured as it came, else BATT_LIFT_MV: the reading before
 * it) plus that share, on either USB-C. The reading is first put on the cell's own scale by the top
 * learned (below), so a board whose divider and ADC read 2 % low shows its charge right all the
 * same. The charge is eased (a 20 s time constant; the first reading of a source taken as it is: a
 * start, the source before found wrong (no cell's, hunting), or the new one the better known: its
 * top learned and the old one's not; else a change of source moves nothing). At a start it is shown once the C5's first
 * line has said whether a USB host is on its port (BATT_WAIT_MS at most). On the battery it falls
 * no faster than the cell can be run down (BATT_PCT_DOWN: the most the Recon draws, BATT_DRAW_MA,
 * from its BATT_CELL_MAH cell; BATT_PCT_DOWN_MAX near empty, or far over the reading a while), and
 * rises only once the reading has said BATT_RISE_PCT more for BATT_RISE_MS (a heavy load's sag
 * gone), or in its first 6 s when started there (the S3's first reading is of 4 passes, a quick
 * start: its first 3 of all may raise it); charging it only rises, by BATT_PCT_UP % a minute at
 * most; one BATT_RESEED_PCT off the other way slides there at BATT_PCT_DOWN_MAX, never a jump (but
 * a charger found by its rise in since the start, or a host seen late there: the charge it showed
 * had its lift in it, so it is taken again from the estimate, as at a start). A
 * plug or a pull the passes judged comes before the readings have it (each the median of 3 of 2 s):
 * the charge holds for BATT_PCT_HOLD_N readings after it, so it neither dips at a plug (the lift
 * taken off a reading that has none yet) nor jumps at a pull (one that still has it).
 *
 * The loads' share: pulled at full (BATT_FULL_MS at the top: the reading flat there), the chargers
 * seen finished (chg_done: the minutes at full BATT_DONE_MV under their stretch's highest
 * BATT_DONE_N in a row, their last current's lift gone; or BATT_DONE_MS from the top; till then the
 * step has that lift in it, 37 mV on EC2BD0 as it is full, and a share learned from it read 4 %
 * high on the battery), a host or the passes saying it at once, the S3 telling of no load, not the
 * C5's port (the S3's loads were on the cell there already): each source's level just before (its
 * readings eased over about a minute, the newest out of it if the drop is in it already; on USB
 * the loads on the cell are a port's
 * share, the lift gone) less its level BATT_PULL_MS after (the source in use's 4 newest readings,
 * all after; the other's newest 3) is that source's loads' share on the battery, learned
 * (load_now: the caller keeps them; each after moves it half way), BATT_LOAD_MV ..
 * BATT_LOAD_MAX_MV; under BATT_LOAD_MV it is not taken. Until it is taken the charge holds
 * (BATT_PULL_END_MS at most): full stays 100 % until the cell's own level says less.
 *
 * Told loads (batt_loads: the FPV picture, its stream, SDR, the screen off): on the battery, a
 * change of them (BATT_LS_BITS) holds the charge while its step is taken: the level before it, and
 * BATT_LS_MS after (and after a hold's edges, BATT_LS_MAX_MS at most), each the newest 4 readings'
 * mean (BATT_MEAN_MS) on the cell's scale; ls_mv takes it, so the charge does not move with the load. With none told of
 * (the loads the share was learned with) ls_mv is 0 again: no step's error kept. One on at a pull,
 * or told of within BATT_PULL_MS of it (the readings there still the charger's): its step is taken
 * from the level the cell reads on the battery without it (pull_ref: the level just before, less
 * the charger's lift and the loads' share), so the charge goes on from where it was (the share of
 * them on the cell on USB already, the C5's part of the FPV picture or SDR, is in that level: until
 * they are closed the charge reads that much low). From a pull the loads' share could be learned
 * at, with only loads fed from VBUS there told of (BATT_LS_VBUS_BITS: the screen put out), or one
 * told of only after it: once none is told of again, what their steps leave over is that share's
 * error, learned then, so the charge does not move there either.
 *
 * The top: on USB, BATT_CV_N minutes in a row (their means, kept across a load coming or going: a
 * step it makes is no rise; loads coming and going every minute or more often are part of the
 * level, their mean, so the minutes never stop coming) level (cv_level: a charge still going in
 * rises faster; a fall no faster than a cell relaxing as the chargers finish; the chargers handing
 * the cell over to one another drift up slower), their median BATT_CV_GATE_MV or more, or within
 * the loads' share of the top learned (BATT_CV_NEAR_MV at least: on the C5's port the S3's own loads
 * stay on the cell, and its reading there is under the top by their share), or level BATT_CV_RING
 * minutes within BATT_CV_FAR_MV of it with the charge BATT_CV_FAR_PCT or more (a top learned too
 * high: another port's, or a lift in it): the chargers hold the cell at their 4.2 V (CV). Level is
 * BATT_CV_RISE_X10 / 10 mV a minute at most, BATT_CV_KNEE_RISE_X10 / 10 after the knee (below). From
 * there the charge rises to 100 % over BATT_FULL_MS by the time alone (the reading held at their
 * 4.2 V says nothing of the charge still going in; the current tapering, their lift fades from it
 * over that time, the loads' share does not), and it is full; the minutes rising faster than
 * BATT_CV_RERISE_X10 meanwhile: no top, a charge still going in. The knee (the minutes rising
 * BATT_CV_KNEE_MV in BATT_CV_KNEE_N, a charge at the chargers' CC: a weak port's slow one never
 * does, then within a few minutes BATT_CV_KNEE_N level near the top; the charge shown within
 * BATT_CV_KNEE_LAG of the reading's, not still catching up after a replug): CV just begun, and the
 * charge starts its rise to 100 % from there, not BATT_CV_N minutes on (it sat at 89 % that
 * long); the top's rule found within BATT_CV_KNEE_MS of it dates the top from the knee, and the
 * minutes rising BATT_CV_UNKNEE_MV in BATT_CV_KNEE_N after it end it (a charge still going in
 * after all). No knee (the S3's reading still climbing as CV began): the top is dated up to
 * BATT_CV_BACK_MS back, as its minutes were level, no further than leaves the charge shown twice
 * the time it needs to rise to 100 % at BATT_PCT_UP a minute.
 * Whatever the board's ADC read there, held steady, is its top: learned as it is full (on the C5's
 * port alone not over one seen: the S3's loads on the cell there, its level is under the chargers'
 * by their share, and the share a pull on the display's port learns reckons with that port's top),
 * within BATT_TOP_MIN_MV .. BATT_TOP_MAX_MV (the caller keeps it), it puts every reading of that
 * source on the cell's scale. The other source's at the same time, from the two sources' readings
 * eased over the last minute or so (theirs to the one in use's, at the same cell), when it is heard
 * and not hunting: the two chips' ADCs may read 70 mV apart, and a change of source then moves
 * nothing. A level a charge rose into (BATT_CV_ROSE_MV) is the chargers' own
 * 4.2 V (BATT_TOP_TRUE_MV); one held from the start, or after a replug of a full cell, may be a cell
 * resting full, the chargers finished (BATT_TOP_REST_MV): taken for that until one seen at the
 * chargers' replaces it (each of a kind after moves it half way; a resting one never moves theirs).
 * Full holds on USB, the chargers stopping and starting again (a cell sitting full), until
 * BATT_FULL_LOSE_N minutes in a row are BATT_FULL_LOSE_MV under the top (a port not keeping up).
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BATT_MIN_MV        3000     /* a reading outside these is no cell's */
#define BATT_MAX_MV        4350
#define BATT_HUNT_MV       120      /* a reading's spread this wide: bad */
#define BATT_ABSURD_MV     1000     /* ... this wide: no charger's hunting either (theirs 150-450 wide): an old C5 image's */
#define BATT_HUNT_OF       3        /* bad readings in the last 4: hunting */
#define BATT_JUMP_MV       60       /* readings this far apart ... */
#define BATT_JUMPS         3        /* ... this often in the last 8: hunting */
#define BATT_CLEAN_N       6        /* hunting ends after this many calm readings in a row */
#define BATT_STAY_MV       20       /* a jump's next reading this near it (stayed) or the one before it (back): a step, a blip */
#define BATT_STEADY_MV     30       /* a reading this far from the one before (both good, not back where it
                                     * was two before) moved; it or a bad one is unsteady: */
#define BATT_MOVES         5        /* ... this often in the last 6: hunting (a cell's, 3 at most: loads not told of, radio dips) */
#define BATT_CROSS_N       3        /* ... the S3's (or moved, back or not) this often while the C5's hunt (its own, 2 at most) */
#define BATT_NOCELL_MV     3950     /* auto, nothing learned: a steady reading at or over this on a host may be the chargers' */
#define BATT_STEP_MV       35       /* a charger plugged in */
#define BATT_DROP_MV       20       /* a charger pulled (the 3-reading median this much under the 3 before) */
#define BATT_PEAK_MV       60       /* ... or the reading this far under its highest since the charger came */
#define BATT_PEAK_TOP_MV   80       /* ... this far at the top, while the passes judge (a cell relaxing after a charge ends: less) */
#define BATT_FALL_MV       5        /* ... or the minutes falling, 1 mV each and this much in all */
#define BATT_CV_FALL_MV    3        /* ... this much, a charger taken at the cell's top (no step seen) */
#define BATT_GONE_MV       10       /* the host gone: two readings this much under the reading then: pulled */
#define BATT_GONE_MS       8000UL   /* ... not within this: a charger still in (a computer asleep) */
#define BATT_CV_MV         4180     /* the first BATT_CV_FIRST_MS this high: charging at the cell's top */
#define BATT_CV_FIRST_MS   180000UL /* (a cell on the battery falls under it by then: its load, its relaxing) */
#define BATT_START_MS      (30UL * 60UL * 1000UL)   /* a charger found by its rise this soon after the run's first reading, none judged before: in since the start */
#define BATT_FULL_MS       (20UL * 60UL * 1000UL)   /* at the top this long: full (the charge rising to 100 % meanwhile) */
#define BATT_KEEP_MAX_MS   (40UL * 24UL * 3600UL * 1000UL)   /* a time kept across a restart longer than this is none (millis() wraps at 49 days) */
#define BATT_TOP_MV        4050     /* a reading this high is at the cell's top (a charger's fall counts only off it) */
#define BATT_TOP_TRUE_MV   4200     /* the chargers' top: U2 (MCP73831-2) and both XIAOs', CC/CV to 4.2 V */
#define BATT_TOP_REST_MV   4180     /* a cell resting full, the chargers finished (no current): 15-30 mV under their top */
#define BATT_CV_ROSE_MV    20       /* a level reached by a charge rising this much into it (its stretch): the chargers' top */
#define BATT_TOP_HOLD_X100 20       /* a level learned: rising 0.2 mV a minute at most through its BATT_CV_RING minutes at the
                                     * top (the chargers' own: CV, or a cell resting full or relaxing, flat or falling; a
                                     * weak port's slow charge still rises) */
#define BATT_TOP_MIN_MV    3950     /* a top learned only this high (a reading 6 % low) ... */
#define BATT_TOP_MAX_MV    4400     /* ... to this (5 % high): else none of a board's */
#define BATT_CV_N          10       /* the top: minutes on USB in a row, ... */
#define BATT_CV_RING       20       /* (kept: the rule is tried on the newest 10, 15 and 20, the longer for loads coming and going) */
#define BATT_CV_RISE_X10   5        /* ... their slope 0.5 mV a minute at most (x 10; a charge going in at 0.1 C: 1.2 and up,
                                     * a weak port's too: with 1, one in eight noisy runs of it read 100 % at 87) */
#define BATT_CV_KNEE_RISE_X10 10    /* ... 1 after the knee (the chargers handing the cell over to one another drift up slower) */
#define BATT_CV_DROP_MV    4        /* ... no fall faster than this a minute (the cell relaxing as the chargers finish) */
#define BATT_CV_GATE_MV    3980     /* ... their median this high, no top learned (a reading up to 5 % low) */
#define BATT_CV_NEAR_MV    60       /* ... or within this of the top learned, ... */
#define BATT_CV_SHARE_MV   40       /* ... or the loads' share and this (the C5's port: the S3's loads on the cell) */
#define BATT_CV_FAR_MV     150      /* ... or level BATT_CV_RING minutes within this, ... */
#define BATT_CV_FAR_PCT    75       /* ... the charge this much or more (a top learned too high) */
#define BATT_CV_RERISE_X10 20       /* at the top, before full: the minutes rising faster than this (x 10) say a charge still going in */
#define BATT_CV_KNEE_N     4        /* the knee: minutes rising ... */
#define BATT_CV_KNEE_MV    8        /* ... this much in all (2 mV a minute: the chargers' CC, 2.5-3.3 at the top; a weak
                                     * port's 1.2), then as many level ... */
#define BATT_CV_KNEE_FLAT_MV 4      /* ... this much up at most (1 mV a minute), BATT_CV_KNEE_FLAT_MV + 1 apart */
#define BATT_CV_UNKNEE_MV  5        /* ... and none once the minutes rise this much in as many again */
#define BATT_CV_KNEE_LAG   3.0f     /* ... and none with the charge shown this many % under the reading's (still catching up
                                     * after a replug: from the knee it would have 20 minutes less to get to 99 %) */
#define BATT_CV_KNEE_MS    (15UL * 60UL * 1000UL)   /* the top's rule found within this of it: the top from the knee */
#define BATT_CV_BACK_MS    (8UL * 60UL * 1000UL)    /* the top found with no knee: dated this far back at most (the
                                                    * rule's 10 minutes pass with 8 or more of them level) */
#define BATT_CV_SXX        20.0f    /* ... their stretches between loads saying this much at least (one of 10 minutes: 82.5) */
#define BATT_CV_JOIN_MV    3        /* a load came or went and the reading moved no more than this: the same stretch */
#define BATT_FULL_LOSE_MV  200      /* full holds on USB (the chargers recharging from 4.05 V and lower) until ... */
#define BATT_FULL_LOSE_N   3        /* ... this many minutes in a row this far under the top */
#define BATT_LOAD_MV       30       /* the loads' share of the reading on the battery, until learned (a full cell pulled drops 20-45 mV) */
#define BATT_LOAD_MAX_MV   150      /* ... learned at a pull from full: no more than this */
#define BATT_PULL_MS       10000UL  /* pulled at full: the loads' step taken this long after (4 readings all after it) ... */
#define BATT_PULL_END_MS   30000UL  /* ... until this long (else not), the charge held meanwhile */
#define BATT_DONE_N        3        /* at full on USB, the chargers finished: this many minutes in a row ... */
#define BATT_DONE_MV       5        /* ... this far under the highest of their stretch (U2's 7.5 % of 500 mA: 5-7 mV, then the
                                     * cell relaxing; a load's step makes a stretch of its own) */
#define BATT_DONE_MS       (90UL * 60UL * 1000UL)   /* ... or this long from the top (their CV is about 70 minutes on EC2BD0) */
#define BATT_LS_BITS       0x17u    /* told loads whose step is taken (the frames coming in, 8, are the picture's own) */
#define BATT_LS_VBUS_BITS  0x10u    /* ... those fed from VBUS on the display's USB-C (the screen): none of them on the cell there */
#define BATT_LS_MS         10000UL  /* a told load came or went: its step taken this long after, the charge held meanwhile */
#define BATT_LS_MAX_MS     40000UL  /* ... a hold's edges waited for (the C5 switching images), this long at most */
#define BATT_LS_MAX_MV     150      /* ... the told loads' step in all, no more than this */
#define BATT_MEAN_MS       8000UL   /* the newest 4 readings span this long: a level taken across a change is their mean when
                                     * all are clear of it (and of a hold, a source, USB), else the median of 3 */
#define BATT_PCT_UP        1.0f     /* charging, the charge rises at most this many % a minute (the chargers' 700 mA at most: 0.6) */
#define BATT_CELL_MAH      2000     /* the Recon's cell (a 103450) */
#define BATT_DRAW_MA       600      /* the most the Recon draws for long (the FPV picture and its stream, the screen at full: a bound, not measured) */
#define BATT_PCT_DOWN      ((float)BATT_DRAW_MA * 100.0f / (float)BATT_CELL_MAH / 60.0f)   /* on the battery it falls at most this
                                     * many % a minute (0.5: a cell run down no faster) */
#define BATT_PCT_DOWN_MAX  1.0f     /* ... near empty (BATT_LOW_PCT and under), or BATT_RESEED_PCT over the reading for BATT_RISE_MS;
                                     * a slide back as fast */
#define BATT_LOW_PCT       15
#define BATT_PCT_FULL_UP   2.0f     /* full: up to 100 % this fast */
#define BATT_TREND_N       3        /* minutes, each rising by ... */
#define BATT_TREND_STEP_MV 3
#define BATT_TREND_MV      15       /* ... and this much in all: a charger */
#define BATT_SLOW_N        10       /* or the last minutes none falling, rising ... */
#define BATT_SLOW_HALF_MV  6        /* ... this much in the last half */
#define BATT_SLOW_MV       12       /* ... and this much in all: a slow charger */
#define BATT_LIFT_MV       110      /* the charger's lift when it was not seen coming (U2's 500 mA, the XIAOs', the loads) */
#define BATT_SEED_N        1        /* the first readings of a source: the charge is theirs as they say it */
#define BATT_HOST_LEARN_MS 10000UL  /* no USB host this long, a steady reading: a cell */
#define BATT_QUIET_MS      8000UL   /* a load started or stopped: no step judged */
#define BATT_SETTLE_MS     120000UL /* ... and the minutes start again this long after */
#define BATT_JOLT_MV       15       /* on the battery, the median this far from the 3 before: a load changed (the minutes again) */
#define BATT_SAG_OVER_MV   15       /* on the battery, a step up to no more than this over the reading before a drop: the load gone */
#define BATT_SAG_MS        (30UL * 60UL * 1000UL)   /* the reading before a drop kept this long */
#define BATT_SAG_TOP_MV    4160     /* ... from under this (the cell on its own stays under it; over it, a charger was in) */
#define BATT_STALE_MS      30000UL  /* nothing heard this long (and not held): not known */
#define BATT_SRC_MS        5000UL   /* a source not heard this long: not used */
#define BATT_WAIT_MS       3000UL   /* a start: the S3's first reading waited for this long after the first heard; a source's
                                       * first readings bad, nothing said for this long after it was taken */
#define BATT_AGREE_MV      300      /* the S3's and the C5's readings this far apart: disagree */
#define BATT_DISAGREE_N    3        /* in a row: the C5's */
#define BATT_AGREE_N       10       /* in a row: the S3's again */
#define BATT_RESEED_PCT    10
#define BATT_PCT_HOLD_N    3        /* readings the charge holds after a plug or a pull the passes judged */
#define BATT_RISE_PCT      2        /* on the battery the charge rises once the reading says this many more ... */
#define BATT_RISE_MS       120000UL /* ... for this long */
#define BATT_HIST          6        /* readings kept for the step */
#define BATT_MIN_N         12       /* minute means kept */
#define BATT_PASS_MS       125      /* the S3 reads its pad this often (batt_pass_s3) */
#define BATT_PASS_N        16       /* passes a reading (2 s) */
#define BATT_RING          32       /* passes kept (4 s) */
#define BATT_NOW_N         5        /* the level now: the median of the newest passes */
#define BATT_FAST_MV       30       /* a step this big, held 2 passes: plugged in or pulled */
#define BATT_WEAK_MV       12       /* ... this big, held: */
#define BATT_WEAK_IN_MS    1000UL   /* ... this long in, */
#define BATT_WEAK_OUT_MS   750UL    /* ... this long out */
#define BATT_CEIL_OVER_MV  8        /* a step in: the level this far over the highest of late on the battery, and */
#define BATT_SAG_DROP_MV   8        /* ... the step this far (or a quarter) over the loads not told of still out, */
#define BATT_REST_N        4        /* ... each a step of BATT_SAG_DROP_MV held this many passes */
#define BATT_OUT_N         4        /* ... this many kept (more: the two smallest as one) */
#define BATT_CEIL_CAP_MV   25       /* ... which is never more than this over the level before */
#define BATT_CEIL_LEAK_MS  20000UL  /* ... and comes down 1 mV this often (the cell's own fall) */
#define BATT_CEIL_LEARN_MS 4000UL   /* ... younger than this (the passes just started again): a weak step held this long */
#define BATT_NEED_MS       600000UL /* a step out this soon after it came in: half its step too */
#define BATT_SWING_LEAK_MS 120000UL /* the swing of late on USB comes down 1 mV this often (an untold load every few minutes kept) */
#define BATT_EDGE_MS       1000UL   /* a load told of: no step judged across it */
#define BATT_HOLD_EDGE_MS  5000UL   /* a hold's end (the C5's new image starting): a step past BATT_SWITCH_MV only */
#define BATT_SWITCH_MS     8000UL   /* ... and its start (the C5 restarting into another, heard within 7 s) */
#define BATT_SWITCH_MV     60       /* the most a C5 switch moves the reading (its load gone, FPV's receiver with it) */
#define BATT_GONE_FAST_MS  2000UL   /* a host gone (on the battery at once) and no drop in this long: its power stayed */
#define BATT_UNDO_MS       2000UL   /* a step the passes judged, its level back half way within this: none (as it was) */
#define BATT_BIG_MV        60       /* a step this big on the newest 3 passes: judged on them at once */
#define BATT_NOISE_N       8        /* the S3's readings whose spread says the passes' scatter (16 s) */
#define BATT_FAST_LIVE_MS  1000UL   /* passes this recent: the fast path judges */
#define BATT_LOG_N         24       /* changes kept (bat log) */

enum { BATT_AUTO, BATT_FITTED, BATT_NONE, BATT_MODES };   /* bat auto|fitted|none */

typedef enum {
    BATT_UNKNOWN,       /* nothing heard yet, or nothing for BATT_STALE_MS */
    BATT_DISCHARGING,   /* on its battery */
    BATT_CHARGING,      /* on USB, the cell taking charge */
    BATT_FULL,          /* on USB, the cell full */
    BATT_NO_CELL,       /* on USB, no cell to read: none fitted, or SW1 off (learned: one is fitted) */
} batt_state_t;

/* Why it is taken to be on USB. */
enum { BATT_EXT_NONE, BATT_EXT_HOST_S3, BATT_EXT_HOST_C5, BATT_EXT_STEP, BATT_EXT_TREND, BATT_EXT_CV, BATT_EXT_NOCELL,
       BATT_EXT_ASLEEP, BATT_EXT_FAST, BATT_EXT_RESUMED, BATT_EXT_STAYED };

/* Whose reading. */
enum { BATT_SRC_NONE, BATT_SRC_S3, BATT_SRC_C5 };

typedef struct {
    uint32_t ms;                /* the last reading (0 none) */
    int mv, spread;             /* as it came */
    uint8_t bad;                /* a bit a reading, newest lowest: bad */
    uint8_t hbad;               /* ... bad and counted towards hunting (on USB, not across a change known of) */
    uint8_t n;                  /* readings heard (to 255) */
    int prev_mv, prev2_mv;      /* the reading before, and the one before it (for the jumps) */
    uint8_t jumps;              /* a bit a reading, newest lowest: BATT_JUMP_MV or more from the one before
                                 * (cleared as the next stays, or comes back: a step, a blip) */
    uint8_t moves;              /* a bit a reading: unsteady (bad, or BATT_STEADY_MV or more from the one
                                 * before and not back where it was two before) */
    uint8_t shifts;             /* ... good and BATT_STEADY_MV or more from the one before, back or not */
    uint8_t calm;               /* good readings in a row under BATT_STEADY_MV from the one before */
    bool hunting;               /* its readings hunt: until BATT_CLEAN_N in a row are calm */
    bool drop;                  /* the last reading is not used (bad: its spread, out of range) */
    uint8_t told;               /* readings still to come across a change known of (a host, a load told
                                 * of, a hold's edge): their jump is that change, not the chargers hunting */
    int32_t ema;                /* its good readings eased (x 16, 1/32 a reading: about a minute), 0 none */
    uint8_t ema_n;              /* ... readings in it (to 255) */
} batt_src_t;

/* A change of what it says (bat log): the state, why on USB, the hosts then. */
typedef struct {
    uint32_t ms;                /* when */
    uint8_t state;              /* batt_state_t */
    uint8_t why;                /* BATT_EXT_* while on USB, else BATT_EXT_NONE */
    uint8_t hosts;              /* 1 the display's, 2 the C5's */
    uint8_t src;                /* whose readings */
    int16_t mv;                 /* the level then (the fast path's, else the reading's) */
    int16_t pct;                /* the charge then, -1 none */
    int16_t step;               /* the step that said it, mV (0: none measured) */
    uint16_t took;              /* ms from the step's start to the change (0: not measured) */
} batt_ev_t;

/* What the meter keeps across a restart of the display (an update, a crash, a mode that restarts it),
 * in memory a restart leaves: on USB power with a cell, why, the level then, the charger's lift, full
 * or not; the charge shown, and the top as it stood (how long at it, its level, the charge as it got
 * there, the knee, the chargers seen finished) with its minutes. Without them the reading less the
 * chargers' whole lift (theirs in CC, gone by the time they finish) was taken for the cell: at the
 * top 99 % came back as 90 and the top's minutes started again. */
#define BATT_KEEP_VER      2        /* its layout: a change of it changes this (the caller's sum has it: an image's
                                     * keep laid out otherwise is none to the next) */
typedef struct {
    uint8_t why;                /* BATT_EXT_* then, BATT_EXT_NONE: nothing kept */
    uint8_t full;
    int16_t mv;                 /* the level then */
    int16_t off;                /* the charger's lift, measured as it came (0: not) */
    uint8_t src;                /* whose readings (the level's, the top's and its minutes' scale) */
    uint8_t flags;              /* 1 the chargers seen finished, 2 the top held steady (learned once
                                 * full), 4 reached by a charge rising into it */
    float pctf;                 /* the charge shown (-1 none) */
    uint32_t top_ms;            /* at the top this long (0: not) ... */
    int16_t top_mv;             /* ... its level */
    int16_t cv_min;             /* the lowest minute of the newest stretch */
    float top_p0;               /* ... the charge as it got there */
    uint32_t knee_ms;           /* the knee this long ago (0: none) ... */
    float knee_p0;              /* ... the charge then */
    int16_t cvm[BATT_CV_RING];  /* the top's minutes, as batt_t's */
    uint8_t cvs[BATT_CV_RING];
    uint8_t cvm_n, cv_seg, cv_flick;
} batt_keep_t;

typedef struct {
    /* settings */
    uint8_t mode;               /* BATT_AUTO .. */
    bool learned;               /* a cell has been seen on this unit (the caller keeps it) */
    bool learned_now;           /* just learned: the caller saves it and clears this */
    /* what it says */
    batt_state_t state;
    bool ext;                   /* on external power */
    uint8_t ext_why;            /* BATT_EXT_* */
    int mv;                     /* the cell's reading now (median of the last 3), 0 none */
    int pct;                    /* 0 .. 100, -1 when there is no cell to read */
    uint8_t src;                /* BATT_SRC_*: whose readings these are */
    /* what it heard */
    bool heard;
    uint32_t heard_ms;          /* the first reading from either, this run (0 none) */
    uint32_t src_ms;            /* the source in use taken then */
    uint32_t last_ms;           /* the last reading from either */
    int raw_mv, raw_spread;     /* the last reading used, as it came */
    bool host_s3, host_c5;
    batt_src_t s3, c5;
    bool s3_off;                /* the S3's reading not used: it disagreed with the C5's */
    uint8_t disagree, agree;    /* in a row */
    uint8_t c5_zero;            /* the C5's "no host" lines in a row */
    bool held;                  /* the last tick's hold */
    uint32_t held_ms;           /* the last time held */
    /* inside */
    int hist[BATT_HIST];        /* the cell's readings, newest first */
    uint8_t nhist;
    uint8_t step_n;             /* readings since the last quiet: a step is judged on BATT_HIST of them */
    uint32_t quiet_until;
    uint32_t settle_until;      /* the minutes start again from this (0: now) */
    int sag_mv;                 /* on the battery: the reading before a drop not told of (0 none) ... */
    uint32_t sag_ms;            /* ... since */
    uint32_t nohost_since;      /* no USB host since (0: there is one) */
    uint32_t ext_ms;            /* when ext last changed */
    uint8_t ext_n;              /* cell readings since (to 255) */
    int ext_base_mv;            /* the reading as ext began (for the lift) */
    int offset_mv;              /* what the charger adds to the reading */
    bool offset_seen;           /* ... measured as it came (else BATT_LIFT_MV) */
    int peak_mv;                /* the highest median since the charger came */
    uint32_t full_since;        /* on USB at the top since (0 not) */
    int host_mv;                /* the reading the last time a host was surely there (no "no host" line pending) */
    uint32_t gone_ms;           /* the host went (0 not) ... */
    int gone_mv;                /* ... the reading while it was there */
    uint8_t gone_low;           /* readings (or passes) under it by the drop needed, in a row */
    int16_t gone_off;           /* ... the charger's lift then (0 not known), */
    bool gone_lift;             /* ... a charge going in then (its power staying shows: no drop), */
    uint32_t gone_full;         /* ... and on USB at the top since (full_since) */
    uint32_t first_ms;          /* the first cell reading of this run (0 none) */
    int first_lo;               /* the lowest median since */
    bool first_done;
    bool run_ext;               /* a charger judged in this run (a host, a step, the passes, the top, a restart's) */
    bool late_host;             /* a host first seen at the run's start, its readings the battery's: a plug's step to come? */
    bool hunted;                /* the chargers hunted (no cell) and no cell since */
    uint32_t nocell_ms;         /* with no cell to read since (0 not) */
    bool nocell_hunt;           /* the last "no cell" was the chargers hunting (else: not yet taken for a cell) */
    bool prev_ext;              /* on USB before it, and why (a spell under BATT_HOST_LEARN_MS goes back to it) */
    uint8_t prev_why;
    float pctf;                 /* the eased charge, -1 none */
    uint8_t pct_hold;           /* readings it holds for yet (BATT_PCT_HOLD_N) */
    uint8_t pct_seed;           /* readings of a new source it takes as they are yet (BATT_SEED_N) */
    uint8_t seed_up;            /* the charge from the S3's first reading (4 passes) on the battery: the next this many may raise it */
    uint32_t rise_since;        /* on the battery: the reading over the charge since (0 not) */
    /* the minutes, for the trends */
    int32_t min_sum;
    uint16_t min_n;
    uint32_t min_t0;
    int minute[BATT_MIN_N];     /* newest first */
    uint8_t nminute;
    /* the passes (the fast path) */
    int16_t pv[BATT_RING];      /* the good passes since the last start again, newest first */
    uint32_t pt[BATT_RING];     /* ... when */
    uint8_t pn;
    uint32_t pass_ms;           /* the last pass (0 none) */
    uint8_t pbad;               /* a bit a pass, newest lowest: bad */
    uint16_t pjump_up, pjump_dn;    /* a bit a good pass: BATT_JUMP_MV or more over / under the one before */
    uint32_t fq_until;          /* no step judged until (0 none) */
    uint32_t edge_until;        /* a hold's edge (the C5 switching images): until then a step past
                                 * BATT_SWITCH_MV only, then the passes kept from where the level settled */
    int edge_ref;               /* ... the level before the switch (0 none): a step is also from it */
    int8_t pend;                /* a step being held: +1 up, -1 down */
    int pend_ref, pend_ceil;    /* ... from this level; the highest of late then */
    int pend_out;               /* ... the loads not told of then (in: those still out, one being seen;
                                 * out: the swing of late) */
    int pend_max;               /* ... the furthest it went (out: back before held, a swing) */
    uint32_t pend_ms, pend_t0;  /* ... since; its first pass */
    int ceil_mv;                /* on the battery: the highest level of late (0 none) */
    uint32_t ceil_ms;           /* ... last brought down */
    uint32_t ceil_t0;           /* ... since (its age) */
    int16_t fo[BATT_OUT_N];     /* on the battery, the drops of loads not told of still out: their going
                                 * only returns the level by as much */
    uint32_t fo_ms[BATT_OUT_N]; /* ... each added (forgotten BATT_SAG_MS after) */
    uint8_t fo_n;
    int fawy, fawy_ref;         /* such a step being seen: its deepest, the level before it */
    int fbck, fbck_ref;         /* a step back being seen (under a step judged): its largest, the level before */
    uint8_t away_n, back_n;     /* passes in a row of each */
    int fsw, fexc;              /* on USB, the swing of late (no pull's), and the one being seen */
    uint32_t fsw_ms;            /* ... last brought down */
    int host_lvl;               /* the level while a host was surely there */
    uint32_t host_lvl_ms;       /* ... taken then */
    int gone_ref;               /* a host gone: the level before (0: the readings judge it) */
    uint32_t undo_ms;           /* a step the passes judged: when (0 none), its level looked at for BATT_UNDO_MS */
    int16_t undo_ref, undo_d;   /* ... the level before it, the step (in: up) */
    int16_t undo_off;           /* ... out: the lift as it was, */
    bool undo_seen;             /* ... measured or not, */
    uint8_t undo_why;           /* ... why on USB, */
    uint32_t undo_full;         /* ... and full since */
    int16_t noise_v[BATT_NOISE_N];  /* the passes' own scatter: their last good readings' scatter; a step
                                 * must stand out of the third widest */
    uint8_t noise_at, noise_n;  /* ... the next to write; how many (BATT_NOISE_N at most) */
    bool noise_skip;            /* ... a step under way or judged in this reading (or a C5 switch): not its */
    /* the reading being made of the passes, in their order */
    int16_t acc_v[BATT_PASS_N];
    uint8_t acc_n, acc_all;
    /* what it said (bat log), a ring */
    batt_ev_t log[BATT_LOG_N];
    uint8_t log_n, log_at;
    batt_ev_t last;
    int why_step;               /* the step behind the next change, and how long it took */
    uint32_t why_took;
    batt_keep_t resume;         /* on USB power before the display restarted (batt_resume) */
    /* the top: the chargers holding the cell at their 4.2 V */
    uint16_t top3, top5;        /* what each source reads there, learned (0: not yet; the caller keeps them) */
    uint8_t top_sure;           /* bit 0 the S3's, bit 1 the C5's: seen there (a level a charge rose into); else from
                                 * a cell resting full (BATT_TOP_REST_MV), until one seen there replaces it */
    bool top_now;               /* just learned: the caller saves them and clears this */
    int16_t cvm[BATT_CV_RING];  /* on USB, the minutes' means, newest first (a load's coming or going does not clear them) */
    uint8_t cvs[BATT_CV_RING];  /* ... the stretch each is in (a load came or went between two, the reading stepping) */
    uint8_t cvm_n, cv_seg;
    int16_t cv_min;             /* the lowest minute of the newest stretch (a rise into a level) */
    bool cv_cut;                /* a load came or went: the next minute starts a stretch if the reading stepped */
    uint8_t cv_cuts;            /* loads came or went in the minute being made (only the first drops what it had) */
    uint8_t cv_flick;           /* ... minutes in a row they did: from the third, part of the level (no drop, no stretch) */
    uint32_t cv_soft;           /* the knee: CV begun since (0 none), the charge rising to 100 % from there */
    float soft_p0;              /* ... the charge then */
    int32_t cv_sum;             /* ... the minute being made */
    uint16_t cv_cnt;
    uint32_t cv_t0;
    int full_mv;                /* the top's level, at it since full_since */
    float full_p0;              /* the charge as it reached the top */
    bool full_learn;            /* held steady there: learned once full */
    bool chg_done;              /* at full, the chargers seen finished (BATT_DONE_N minutes BATT_DONE_MV under) */
    bool full_rose;             /* ... reached by a charge rising into it: the chargers' top, else a cell resting full */
    uint32_t pct_ms;            /* the charge last moved (its rate) */
    int ocv_mv;                 /* the cell's resting voltage the charge comes from (0 none) */
    uint32_t fall_since;        /* on the battery, the reading BATT_RESEED_PCT under the charge since (0 not) */
    /* the loads' share of each source's reading on the battery (learned at a pull from full) */
    uint8_t load3, load5;       /* mV, 0: not learned (BATT_LOAD_MV; the caller keeps them) */
    bool load_now;              /* just learned: the caller saves them and clears this */
    uint32_t pull_ms;           /* pulled at full: when (0 none) ... */
    uint8_t pull_src;           /* ... the source in use then */
    int16_t pull3, pull5;       /* ... each source's level on USB just before (0: not taken) */
    /* the loads the S3 tells of (batt_loads) */
    uint8_t lmask;              /* told now (all of them) */
    uint32_t ls_ms;             /* a change of BATT_LS_BITS of them, its step being taken: since (0 none) */
    uint32_t ls_t0;             /* ... the first change of it */
    int16_t ls_ref;             /* ... the level before it (on the cell's scale) */
    int16_t pull_ref;           /* pulled: the level the cell reads on the battery, told loads aside (the level
                                 * just before less the charger's lift and the loads' share, on the cell's
                                 * scale); a told load's step within BATT_PULL_MS taken from it; 0 none */
    uint8_t ls_src;
    int16_t ls_mv;              /* their step since none were told of, on the cell's scale: added back */
    bool pull_clean;            /* the last pull: from full, its level known well (as for the loads' share) */
    bool ls_learn;              /* the told loads' steps run from such a pull: none told of again, what they
                                 * leave over is the loads' share's error, learned */
} batt_t;

void batt_init(batt_t *b, int mode, bool learned);
/* The tops kept (the caller's), after batt_init: what the S3's and the C5's readings say at the
 * chargers' 4.2 V (0: not learned), and which were seen there (sure: bit 0 the S3's, bit 1 the C5's).
 * batt_set_top(b, 0, 0, 0) forgets them (a trim given by hand). */
void batt_set_top(batt_t *b, int top3, int top5, int sure);
/* The loads' shares kept (the caller's), after batt_init: each source's on the battery, mV (0: not
 * learned). batt_set_load(b, 0, 0) forgets them (a trim given by hand). */
void batt_set_load(batt_t *b, int load3, int load5);
/* `bat auto|fitted|none`; auto also forgets a learned cell (it is learned again when seen). */
void batt_set_mode(batt_t *b, int mode);
/* A BAT line from the C5: mv the mean, spread max - min, c5host 1/0 (the C5's USB-C host), -1 not sent;
 * chg: sent at once as that host came or went (a "no host" counts at once). */
void batt_reading(batt_t *b, uint32_t now, int mv, int spread, int c5host, bool chg);
/* The S3's own reading of its BAT pad: mv the median of its passes, spread how far they moved over
 * the 2 s (twice the width of their middle half: a burst's passes left out). */
void batt_reading_s3(batt_t *b, uint32_t now, int mv, int spread);
/* A pass of it, every BATT_PASS_MS: mv the trimmed mean of its conversions, loaded while the motor
 * runs (its draw is no level); range, their trimmed spread, is the ADC's and the USB's noise, not
 * the cell's, and is not used. BATT_PASS_N make a reading (batt_reading_s3); each pass judges a
 * plug or a pull at once (the fast path). */
void batt_pass_s3(batt_t *b, uint32_t now, int mv, int range, bool loaded);
/* Every pass or so: the display's own USB host, and hold (true while the C5 cannot say: ESP-SDR
 * has the link, an update or an image switch runs), which keeps the last reading from going stale
 * and judges no step (the load changes). */
void batt_tick(batt_t *b, uint32_t now, bool s3host, bool hold);
/* A load the S3 starts or stops (a transmitter, FPV, SDR): no step judged for BATT_QUIET_MS, the
 * minutes again after BATT_SETTLE_MS. */
void batt_quiet(batt_t *b, uint32_t now);
/* The loads the S3 tells of, every pass or so (bits: 1 the FPV picture, 2 its stream, 4 SDR, 8 frames
 * coming in, 16 the screen off): a change is a batt_quiet, and on the battery a change of
 * BATT_LS_BITS of them has its step taken, so the charge does not move with it. */
void batt_loads(batt_t *b, uint32_t now, uint8_t mask);
/* What to keep now, every pass or so (why BATT_EXT_NONE: on the battery, no cell, not known). */
void batt_keep(const batt_t *b, uint32_t now, batt_keep_t *k);
/* The display restarted on USB power (k as kept; after batt_init, batt_set_top and batt_set_load,
 * before any reading): no step will show a charger again, so the first cell reading takes it back
 * (BATT_EXT_RESUMED, full if it was, the charge shown and the top as they were: the restart taking no
 * time, so never ahead of the cell) unless it is BATT_WEAK_MV or more under the level kept on the
 * cell's scale (pulled meanwhile; the S3's first reading, of 4 passes, under by less than half their
 * spread: the next says). A host shows again; on the C5's port its first line is waited for. */
void batt_resume(batt_t *b, const batt_keep_t *k);

/* The fast path for `bat`: the level now and before, and the highest of late on the battery (0 none);
 * false while it is not judging (no passes, the chargers hunting, the S3 disagreeing). */
bool batt_fast(const batt_t *b, uint32_t now, int *lvl, int *base, int *ceil);
/* The passes' own scatter now (about one sigma, mV) and the steps they judge from it: weak (held)
 * and fast (2 passes), as fast_pass takes them (bat log). */
void batt_marks(const batt_t *b, int *sigma, int *weak, int *fast);
/* What it said, oldest first: i 0 .. batt_log_n() - 1. */
int batt_log_n(const batt_t *b);
const batt_ev_t *batt_log_get(const batt_t *b, int i);

int batt_lipo_pct(int mv);                 /* the LiPo curve, 0 .. 100 */
const char *batt_state_name(batt_state_t s);   /* "unknown" "battery" "charging" "full" "no cell" */
const char *batt_ext_name(int why);        /* "" "usb host on the display" ... */
const char *batt_mode_name(int mode);      /* "auto" "fitted" "none" */
const char *batt_src_name(int src);        /* "" "s3" "c5" */

#ifdef __cplusplus
}
#endif
