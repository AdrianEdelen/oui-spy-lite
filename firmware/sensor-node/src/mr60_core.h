/*
 * mr60_core.h - the Seeed MR60BHA2 60 GHz mmWave radar's UART frames, as plain C for the host tests.
 *
 * The radar on Seeed's XIAO kit talks to the XIAO ESP32-C6 at 115200 8N1 (its RX on GPIO17, TX on
 * GPIO16). It sends, unasked, frames of this shape (Seeed's own Arduino library and ESPHome
 * component, Seeed-Projects/Seeed-mmWave-library and limengdu/MR60BHA2_ESPHome_external_components):
 *
 *   SOF 0x01 | ID u16 be | LEN u16 be | TYPE u16 be | head cksum | DATA[LEN] | data cksum
 *
 * Each checksum is the inverted XOR of the bytes it covers (the first 7, then DATA). Numbers inside
 * DATA are little-endian; the floats are IEEE 754.
 *
 *   0x0F09  someone there: u8 (0 nobody)
 *   0x0A14  breathing rate: f32, per minute (0 = no reading)
 *   0x0A15  heart rate: f32, beats per minute (0 = no reading)
 *   0x0A16  distance to the person: u32 flag (0 = none), f32 centimetres
 *   0x0A04  the people it tracks: u32 count, then per person f32 x, f32 y (metres: x across the
 *           radar's face, y out from it), i32 Doppler index (x 17.28 cm/s), i32 cluster
 *   0x0A13  the phases behind the rates: f32 total, breath, heart
 *   0xFFFF  its firmware: u32
 *
 * As Seeed's component does, nothing but presence is taken while the radar says nobody is there,
 * and nobody clears the rates, the distance and the people.
 */
#ifndef MR60_CORE_H
#define MR60_CORE_H

#include <stddef.h>
#include <stdint.h>

#include "grove_radar.h"   /* lib/oui_mesh/src: the block it fills for the Grove port */
#include "sense_core.h"    /* lib/oui_mesh/src: its TRACK frames (sense_track_t) */

#ifdef __cplusplus
extern "C" {
#endif

/* The MR60BHA2's cone (Seeed: presence to 6 m, breathing and heart rate to 1.5 m, 120 deg across). */
#define MR60_FOV_DEG  120
#define MR60_RANGE_M  6.0f
#define MR60_VITALS_M 1.5f
#define MR60_DATA_MAX 512   /* the longest DATA taken (Seeed's FRAME_BUFFER_SIZE) */
#define MR60_TG_MAX   3     /* people kept per report (the MR60BHA2 tracks up to 3) */

#define MR60_T_PRESENCE 0x0F09
#define MR60_T_BREATH   0x0A14
#define MR60_T_HEART    0x0A15
#define MR60_T_DISTANCE 0x0A16
#define MR60_T_TARGETS  0x0A04
#define MR60_T_CLOUD    0x0A08
#define MR60_T_PHASES   0x0A13
#define MR60_T_FIRMWARE 0xFFFF

/* A reading this old is no longer reported (ms). */
#define MR60_RATE_FRESH_MS 10000
#define MR60_DIST_FRESH_MS 5000
#define MR60_TG_FRESH_MS   3000
/* Its people and its distance go sooner, at the radar's own pace (mr60_fresh_tg_ms, mr60_fresh_dist_ms):
 * three of its own gaps between them (MR60_PACE_GAPS), a second at least (MR60_PACE_MIN_MS), the limits
 * above at most. A radar that placed someone ten times a second and stops: they are gone within a second,
 * not three, and the trackers stop with them (the user: "i walked away and the alien one kept on
 * beeping"). */
#define MR60_PACE_GAPS   3
#define MR60_PACE_MIN_MS 1000
/* Nothing at all from the radar for this long (its wires out, the radar hung): nobody counts as there,
 * whatever its last word was. While someone is there it says something several times a second. A
 * backstop now: an agreed person goes MR60_LOSE_MS after it last placed them, and MR60_LOST_MS of
 * silence starts it afresh (the agreement, below). */
#define MR60_QUIET_MS    10000
/* Its word "someone" is held this long after the radar last said so (ms): it says nobody for a second
 * at a time with someone sitting still in front of it. No longer than that: the user wants it
 * "more realtime, instant", gone the moment the radar stops seeing them. Its word is only one of what
 * must agree (below). */
#define MR60_PRES_HOLD_MS  1500
/* The gate on someone there (mr60_set_gate), set per radar from the apps: someone agreed (below)
 * counts once the radar has said so for the gate's time without a break longer than MR60_PRES_HOLD_MS,
 * and placed them within the gate's range: where they agreed, their track, their distance, their vitals
 * while they sit close by (a reading never brings someone far off within it). Placed only beyond the
 * range for MR60_FAR_MS, they are gone. A range of MR60_RANGE_M or more: anywhere it sees. By default open (the user: "We want more
 * realtime, instant"): no time or range past the agreement below, which no gate turns off; a spot that
 * calls too easily is gated from its page. */
#define MR60_GATE_RANGE_M    6.0f
#define MR60_GATE_CONFIRM_MS 0
#define MR60_FAR_MS          2000   /* instant too: two of its placings a second beyond, gone */

/* The agreement (mr60_present). The user: "we can have no false positives on mmwave detection", then
 * "important". The radar's own word ("someone") comes from anything that moves: a fan, a curtain in a
 * draught, a plant, its own start; Seeed's datasheet and wiki say as much (swaying curtains and plants,
 * vibration, metal and mirrors). So someone comes only when three things agree:
 *
 *   its word: "someone", held MR60_AGREE_MS at least (and the gate's time);
 *   time: never in the first MR60_WARM_MS after its first frame, nor after it was silent MR60_LOST_MS
 *     (wires, its own restart: what it said before is dropped, and its first seconds count for nothing);
 *   where it places them, one of:
 *     MOVED   a person followed from placing to placing (each step within MR60_STEP_M plus MR60_SPEED_MAX
 *             a second, inside its cone and range, placed in MR60_DENSE of its people frames, MR60_WALK_NEAR
 *             of them within MR60_HOLD_NEAR_M of where it was going: a ghost that hops from frame to
 *             frame never is) whose last MR60_FIT_MS fit a straight walk, MR60_WALK_K
 *             placings in a row: at least MR60_FIT_N placings over MR60_FIT_MIN_MS, keeping within
 *             MR60_FIT_SCATTER_M of it, MR60_MOVE_M or more covered at MR60_WALK_MIN to MR60_SPEED_MAX,
 *             MR60_FIT_T times its own scatter (a jittering fan never fits one), its Doppler no more
 *             than that walk explains (MR60_DOP_SLACK), and gone MR60_MOVE_M from where it began (a
 *             curtain swaying in place never is, however its sway fits);
 *             with no people frames at all, its distance fit the same way;
 *     VITALS  close and still (someone sitting there since before it started): placed within MR60_VITALS_M
 *             (MR60_VIT_NEAR_LO..HI m) by a track that holds still with a quiet Doppler (a fan's never is;
 *             with no people frames at all, a distance), a heart rate in MR60_HR_LO..HI and a breathing
 *             rate in MR60_BR_LO..HI each read MR60_VIT_N times in a row without a jump, the heart at
 *             least twice the breathing (a person's always is), its word held MR60_VIT_HOLD_MS; never the
 *             rates alone (that still track is theirs from then);
 *     SAME    back where an agreed person was last placed (MR60_SAME_M) within MR60_RESUME_MS, placed
 *             there MR60_FIT_N times as densely as a walk: the same person after the radar lost them a
 *             moment (no new person is made of it, only one held; a stray placing there is nobody).
 *
 * Once agreed, they stay while it says so and places them: their own track, each placing within
 * MR60_HOLD_NEAR_M of where it was going and so in MR60_HOLD_DENSE of its people frames over the last
 * MR60_HOLD_WIN_MS at least (a track led about by stray placings after they left holds nobody);
 * last placed still, its distance within MR60_STILL_M of their range or their vitals close by (it may
 * stop placing someone who holds still); with no people frames at all, its distance there; each within
 * MR60_LOSE_MS. Its word alone never holds
 * anyone (it says "someone" a long while after they walk out). Its word back after a "nobody" longer
 * than its hold, with them placed within MR60_LOSE_MS: the same person, agreed still. A track still for
 * MR60_FAN_MS with a fan's Doppler (MR60_FAN_DOP or more in four of five placings, under MR60_FAN_SPEED)
 * is a fan, not a person, whatever it was. Only people that agree are reported: in the SENSE frames,
 * TRACK frames, the Grove block, the detection and the LED.
 *
 * Following them: each placing goes to the track whose smoothed place (MR60_TRK_A, MR60_TRK_B: where it
 * was and how it went) it is nearest, within a step; two tracks on one spot (MR60_STEP_M) are one person
 * (the one that agrees kept). A stray placing never takes a person over from their own track. Frames the
 * kit reads in one go (its loop held up, the radar's frames waiting in its UART buffer) are one moment:
 * they place whoever they place, but when each came is not known, so none of them times a walk.
 *
 * What it costs, after the radar's own word, as the host replays measure it (100 runs each: typical,
 * slowest): walking in at 1 m/s 0.7 s (0.8), at 0.5 m/s 1.2 s (1.4), at 0.3 m/s 1.9 s (2.3); crossing
 * it at 3 m 0.7 s; placings 15 cm out 0.7 s (1.9); through a room of ghosts 1.0 s (1.5); beside a
 * running fan 1.0 s; its slower pace 1.3 s; the kit's loop held up 0.3 s in every 2, 1.1 s; held up
 * 2.5 s as they come, 3.8 s. Someone sitting still within 1.5 m since before it started: 7 s after the
 * radar starts reading their heart and breathing (MR60_VIT_N readings; Seeed says that start can take a
 * minute). Someone still farther off since before it started: 1.5 s after they move MR60_MOVE_M (the
 * radar cannot tell them from a swaying curtain until then). Gone: MR60_LOSE_MS after it last placed
 * them (4.0 s; 4.5 at most in a room of ghosts), however long its word stays on. Before this its word
 * alone was someone at once; these times are the price of no false someone.
 * The host tests replay each case and print the times: test/host/mr60_agree_test.cpp (rooms with nobody
 * in them, people, the kit held up), test/host/sense_test.cpp (its frames, the gate, what goes out). */
#define MR60_WARM_MS       5000
#define MR60_LOST_MS       3000
#define MR60_AGREE_MS      500
#define MR60_NEAR_M        0.15f   /* nearer than this: on its face, not a person */
#define MR60_REACH_M       (MR60_RANGE_M + 0.5f)
#define MR60_CONE_DEG      70      /* half its cone (60) and a margin */
#define MR60_TRK_MAX       4       /* people followed at once: its three and a spare */
#define MR60_TRK_PTS       32      /* each one's last placings (3 s at its ten a second) */
#define MR60_TRK_GAP_MS    1500    /* unplaced this long: that track is over */
#define MR60_TRK_DT_MS     300     /* a step is let grow with the time since its last placing, this long at most */
#define MR60_TRK_A         0.5f    /* how far a track's smoothed place moves to each placing */
#define MR60_TRK_B         0.15f   /* and its way (m/s) */
#define MR60_DENSE         0.75f   /* placed in this share of its people frames at least (a ghost hops between) */
#define MR60_HOLD_DENSE    0.4f    /* an agreed person's track holds them placed this densely */
#define MR60_HOLD_WIN_MS   600     /* over this long (a ghost where they were heading holds them no longer) */
#define MR60_HOLD_NEAR_M   0.45f   /* each within this of where it was going */
#define MR60_WALK_K        3       /* a walk fit this many placings in a row */
#define MR60_WALK_NEAR     0.6f    /* its people frames that placed a walk where it was going, at least */
#define MR60_STEP_M        0.35f
#define MR60_SPEED_MAX     2.5f    /* m/s */
#define MR60_FIT_MS        2500
#define MR60_FIT_MIN_MS    800
#define MR60_FIT_N         6
#define MR60_MOVE_M        0.5f
#define MR60_WALK_MIN      0.25f   /* m/s */
#define MR60_FIT_T         4.0f
#define MR60_FIT_SIGMA_M   0.03f   /* the least scatter a fit is held to (its placings are never closer) */
#define MR60_FIT_SCATTER_M 0.3f    /* the most: a person's placings keep to their path; a ghost's hop about */
#define MR60_DOP_SLACK     1.0f    /* m/s over twice the walk's own speed toward or away from it */
#define MR60_FAN_MS        5000
#define MR60_FAN_SPEED     0.15f   /* m/s */
#define MR60_FAN_DOP       0.6f    /* m/s */
#define MR60_VIT_NEAR_LO   0.3f
#define MR60_VIT_NEAR_HI   (MR60_VITALS_M + 0.3f)
#define MR60_VIT_STILL     0.35f   /* m/s: Doppler this low is still (two of its steps) */
#define MR60_VIT_QUIET     0.1f    /* a still placing's track has more Doppler than that in this share at most */
#define MR60_HR_LO         40
#define MR60_HR_HI         150
#define MR60_BR_LO         6
#define MR60_BR_HI         35
#define MR60_HR_JUMP       15      /* a heart rate this far from the last one starts its count again */
#define MR60_BR_JUMP       5
#define MR60_VIT_N         8
#define MR60_VIT_HOLD_MS   10000
#define MR60_LOSE_MS       4000
#define MR60_RESUME_MS     10000
#define MR60_SAME_M        0.6f
#define MR60_STILL_M       0.3f    /* its distance this near the range of someone last placed still holds them */
/* how someone came to agree (mr60_t ok_how, the console) */
#define MR60_OK_NONE   0
#define MR60_OK_MOVED  1
#define MR60_OK_VITALS 2
#define MR60_OK_SAME   3

/* Its people in TRACK frames of their own (sense_core.h), as fast as it places them (the user: "for the
 * alien style and any motion trackers, it has to be realtime"): on each new placing that says something
 * new (someone came or went at once; a person MR60_TRACK_MOVE_M or more moved, one more or fewer, the
 * distance as much), at most every MR60_TRACK_MIN_MS, and while someone is there at least every
 * MR60_TRACK_KEEP_MS whatever it says (a board takes their people from these while they come). */
#define MR60_TRACK_MIN_MS  100
#define MR60_TRACK_KEEP_MS 500
#define MR60_TRACK_MOVE_M  0.03f

/* Its frames by kind, counted for the console (mr60_kind): presence, breathing, heart rate, distance,
 * people, point cloud, phases, firmware, any other. */
#define MR60_KINDS 9

/* One person followed from placing to placing (the agreement, above): their last MR60_TRK_PTS placings
 * (metres across, metres out, its Doppler in m/s, when), a ring; when first and last placed; whether they
 * agree (moved like a person, or came back where one was); the fan check's run (since when, its placings,
 * those with a fan's Doppler); where it is smoothed, for the next placing. */
typedef struct {
    uint8_t used, human, np, head;
    uint8_t how;                        /* MR60_OK_MOVED, MR60_OK_SAME or MR60_OK_VITALS once human */
    uint8_t walk_n;                     /* its placings in a row that fit a walk */
    uint8_t same;                       /* begun where an agreed person was (SAME once placed so) */
    float px[MR60_TRK_PTS], py[MR60_TRK_PTS], pv[MR60_TRK_PTS];
    uint32_t pt[MR60_TRK_PTS];
    uint32_t t0, t;
    uint32_t t_fan;
    uint16_t fan_n, fan_hit;
    float sx, sy, ux, uy;               /* its smoothed place (m) and way (m/s), at t */
    uint8_t pc[MR60_TRK_PTS];           /* each placing within MR60_HOLD_NEAR_M of where it was going */
    uint8_t has_o;                      /* where it began (its first MR60_FIT_N placings, mean) known */
    uint8_t late[MR60_TRK_PTS];         /* read in one go with another (the kit's loop held up): untimed */
    float ox, oy;
} mr60_trk_t;

typedef struct {
    /* the frame being read */
    uint8_t buf[8 + MR60_DATA_MAX + 1];
    uint16_t at, len;
    /* what came: frames taken, frames with a bad checksum or length, bytes skipped between frames */
    uint32_t frames, bad, skipped;
    uint16_t last_type;
    /* what the radar says: -1 not said yet; its last presence word, and how many said each */
    int8_t pres;
    uint16_t pres_raw;
    uint32_t pres_on, pres_off;
    float hr, br;          /* per minute, 0 none */
    float dist;            /* metres, 0 none */
    uint8_t n;             /* people tracked (the count it sent, maybe more than kept) */
    uint8_t kept;          /* of them in tx/ty/tv */
    float tx[MR60_TG_MAX], ty[MR60_TG_MAX], tv[MR60_TG_MAX];   /* metres, metres, metres a second */
    float phase[3];        /* total, breath, heart */
    uint32_t fw;           /* 0 not said */
    /* when each last came (the caller's clock, ms; 0 never); t_pres_on, the last "someone" */
    uint32_t t_pres, t_pres_on, t_hr, t_br, t_dist, t_tg, t_any;
    /* the gate (mr60_set_gate): its range and time; when the current run of "someone" began, when it
     * last placed someone within the range, since when it has placed them only beyond it (0: none) */
    float gate_m;
    uint32_t gate_ms;
    uint32_t t_run, t_near, t_far;
    /* frames taken of each kind (mr60_kind); the gaps between its people frames since mr60_gaps last
     * read them (ms: their sum, how many, the longest) and when the last came */
    uint32_t by_kind[MR60_KINDS];
    uint32_t gap_sum, gap_n, gap_max, t_tgf;
    /* its own pace (ms; 0 not known yet): the gap between its people frames, and between its distances,
     * each smoothed over its last few (a gap of the limit or more is a pause, not its pace) */
    uint32_t tg_every, dist_every;
    /* the agreement (above): when its frames (re)started (warm until MR60_WARM_MS on); when this run
     * agreed (0 not yet) and how; the last placing that held the agreed person; where an agreed person
     * was last placed (ax, ay NAN when only a range was) and when (0 none); this run's vitals that agree
     * (how many of each in a row, the last of each) and when it last placed someone close and still */
    uint32_t t_up, t_ok, t_sup, t_anchor, t_vnear;
    uint8_t ok_how, run_ok;
    float ax, ay, ar;
    uint8_t n_hr, n_br;
    float vit_hr, vit_br;
    float vn_x, vn_y, vn_r;   /* that close, still placing (vn_x, vn_y NAN: a distance) */
    /* the newest thing that agrees this run (how, where, when; 0 none): the run agrees on it */
    uint8_t ev_how;
    float ev_x, ev_y, ev_r;
    uint32_t t_ev;
    mr60_trk_t trk[MR60_TRK_MAX];
    /* its distances while it sends no people frames, fit as a track's placings are (MOVED) */
    float dd[MR60_TRK_PTS];
    uint32_t dt[MR60_TRK_PTS];
    uint8_t dl[MR60_TRK_PTS];   /* read in one go with another: untimed (as a track's late) */
    uint8_t dn, dhead;
    uint8_t d_same;   /* its distances in a row back where an agreed person was (SAME, no people frames) */
    uint8_t a_still;  /* the agreed person was last placed holding still */
    uint8_t vn_k;     /* the track of the close, still placing (index + 1; 0 none) */
    /* when its last people frames came (how densely a track was placed) */
    uint32_t tgf[MR60_TRK_PTS];
    uint8_t tgn, tghead;
    /* for the console: runs agreed by each way (MR60_OK_*), runs of "someone" that never agreed, times it
     * went silent and warmed again, fans found, people let go with nothing placing them */
    uint32_t n_ok[4], n_unagreed, n_lost, n_fan, n_lose;
} mr60_t;

/* A frame type's kind, 0..MR60_KINDS-1, and its name ("pres", "br", "hr", "dist", "tg", "cloud", "phase",
 * "fw", "other"). */
int mr60_kind(uint16_t type);
const char *mr60_kind_name(int kind);

/* The gaps between its people frames since the last call: their mean and the longest (ms; 0 with none)
 * and how many; counted afresh from here. */
void mr60_gaps(mr60_t *m, uint32_t *mean_ms, uint32_t *max_ms, uint32_t *n);

void mr60_init(mr60_t *m);

/* One byte from the radar. A frame it completes, checked and taken: its type; else 0. */
uint16_t mr60_feed(mr60_t *m, uint8_t byte, uint32_t now_ms);

/* Someone there: the radar's word ("someone", held MR60_PRES_HOLD_MS after its last), agreed (above),
 * still placed within MR60_LOSE_MS, through the gate (above). Never before it has said so, nor in its
 * first MR60_WARM_MS after a start or after MR60_LOST_MS silent, nor with nothing from it for
 * MR60_QUIET_MS. */
int mr60_present(const mr60_t *m, uint32_t now_ms);

/* The people that agree, placed within its people freshness (mr60_fresh_tg_ms): up to max of them, the
 * nearest first, each metres across, metres out, m/s (out). How many. */
int mr60_people(const mr60_t *m, uint32_t now_ms, float (*out)[3], int max);

/* The distance to the person that agrees (metres; NAN none): the radar's own when it is theirs (fresh,
 * and within MR60_SAME_M plus a little of where one is placed), else the nearest one's range. */
float mr60_distance(const mr60_t *m, uint32_t now_ms);

/* How long its people, and its distance, stay fresh after they came (ms): at its own pace (above). */
uint32_t mr60_fresh_tg_ms(const mr60_t *m);
uint32_t mr60_fresh_dist_ms(const mr60_t *m);

/* The gate on someone there: within range_m (MR60_RANGE_M or more: anywhere it sees), after
 * confirm_ms. mr60_init sets MR60_GATE_RANGE_M and MR60_GATE_CONFIRM_MS. */
void mr60_set_gate(mr60_t *m, float range_m, uint32_t confirm_ms);

/* "gate <metres> <seconds>", as the radar's console and the apps over the mesh set it: 1 taken (range
 * 0.5 to 6 m, 6 anywhere it sees; 0 to 30 s), 0 not a gate line, -1 one that does not parse (nothing
 * set). */
int mr60_gate_verb(const char *line, float *range_m, uint32_t *confirm_ms);

/* What the radar says now, as SENSE text members (sense_core.h): kind, presence, the fresh rates,
 * distance and people, then lux (when >= 0) and the cone (field of view, presence range, vitals
 * range). Its length, or 0 when it would not fit cap (with its NUL). */
size_t mr60_text(const mr60_t *m, uint32_t now_ms, int lux, char *out, size_t cap);

/* What the radar says now, for the Grove port (grove_radar.h): the same as mr60_text, the same freshness;
 * its id and sequence are the caller's. */
void mr60_grove(const mr60_t *m, uint32_t now_ms, int lux, grove_radar_t *g);

/* Its people now, for a TRACK frame (sense_core.h): as mr60_text says them (the same freshness, the same
 * someone there). Its id and sequence are the caller's (left as they were). */
void mr60_track(const mr60_t *m, uint32_t now_ms, sense_track_t *t);

/* Whether cur goes out as a TRACK frame at now, the one sent last being last at last_ms (last NULL: none
 * yet): see MR60_TRACK_MIN_MS. */
int mr60_track_due(const sense_track_t *cur, const sense_track_t *last, uint32_t last_ms, uint32_t now_ms);

/* A frame as the radar would send it (tests, and a bench feed): its length, 0 when it does not fit. */
size_t mr60_frame(uint8_t *out, size_t cap, uint16_t id, uint16_t type, const uint8_t *data, uint16_t len);

#ifdef __cplusplus
}
#endif

#endif
