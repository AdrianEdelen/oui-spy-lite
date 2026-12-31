#pragma once
/**
 * sensors.h - the Grove port's units, as the C5 finds and reads them (sky-spy-c5's
 * grove.cpp): kept here for the SENSORS screen (app_sensors.cpp), and every line echoed
 * on the console as SENSOR {...}, over USB and Bluetooth, for the phone app and tools.
 *
 * The C5's lines (link_proto.h LINE SENSOR; the keys a reading can carry: sky-spy-c5/src/grove.h):
 *   {"port":"i2c","sda":8,"scl":9,"unit":"ENV III","list":"sht30@44,qmp6988@70"}
 *   {"port":"i2c",...,"unit":"PAHUB","list":"pahub@70","hub":[0,3]}   (M5Stack's PaHub, units on two channels,
 *   {"port":"hub","ch":0,"unit":"TOF","list":"vl53l0x@29"}             each on a line of its own)
 *   {"port":"uart","rx":8,"tx":9,"baud":38400,"unit":"MESHTASTIC"}   (a serial unit: "SERIAL" until it
 *                                                                      sends a "Name: text" line; "UNITV2")
 *   {"port":"none"}
 *   {"s":"sht30","a":68,"t":23.41,"h":44.2}   (one reading of one chip; "ch":N behind the PaHub)
 *   {"s":"vl53l0x","a":41,"mm":523}           (a distance; -1: nothing in range)
 *   {"s":"sgp30","a":88,"warmup":12}          (no reading yet: the seconds until one; the TVOC unit's first
 *                                              15 s after the C5 sets it up, sensors_warmup)
 *   {"s":"uart","sent":12,"id":3}  {"s":"uart","err":"not sent","id":3}   (a message to the serial unit:
 *                                                                          gone, or not)
 *   {"s":"unitv2","fn":"Object Recognition","n":2,"o":[["person",94,179,186,330,273],...]}
 *                                             (the UnitV2 camera's findings, unitv2_core.h)
 *   {"s":"scales","tare":1}                   (the weight unit zeroed: sensors_tare)
 *   {"port":"synth","pin":8,"unit":"SYNTH","list":"synth"}                (M5Stack's Unit Synth, found by its wiring)
 *   {"port":"uart","rx":9,"tx":8,"baud":31250,"unit":"MIDI"}              (its Unit MIDI, once a note was played into it)
 *   {"s":"synth","a":0,"prog":1,"vol":60,"rev":0,"thru":1}                (what is set on either: sensors_midi)
 *   {"s":"midi","a":0,"n":12,"mch":1,"msg":"C4 ON 100","keys":[60,64],"bpm":120}   (played into the Unit MIDI)
 * and LINE GROVE_TEXT, a line the serial unit sent, raw UTF-8 (sensors_text): on the console as
 *   SENSOR {"s":"uart","from":"ABCD","text":"..."}   ("from" only when the line had a sender)
 * and each message sent to it from here (the screen's SEND, the console's `grove send`), as it goes:
 *   SENSOR {"s":"uart","mine":1,"id":3,"text":"..."}   (the C5's answer above names its id)
 * and with the radar kit on the port (lib/oui_mesh/src/grove_radar.h), unit "MR60BHA2", up to five a second:
 *   {"s":"mr60","a":110,"id":"198D1C","pres":1,"dist":0.84,"hr":72,"br":14,"n":2,"lux":38,
 *    "tg":[[0.31,0.80,0.05],[-0.50,1.90,0.00]],"rng":6.0,"fov":120,"vr":1.5}
 * Its readings go to the card once every 10 s, not five a second; so do the camera's and the MIDI units'. A
 * serial unit's lines do not go to the card: they are someone's messages.
 * A thermal camera's frames come as LINE THERMAL pieces instead (thermal_img.h), up to 16 a second:
 * put back together here, each one on the screen (sensors_image), their readings kept like any
 * chip's once a second (the screen's tiles, the card, MCP), and a frame sent to the app as one
 * SENSOR line with its picture in it at most every 250 ms, when the Bluetooth link has room for it:
 *   SENSOR {"s":"mlx90640","a":51,"tmax":34.80,"tmin":21.45,"tc":29.10,"amb":24.30,"cols":32,"rows":24,"px":"<base64>"}
 * The C5's own count of its camera reads, every 10 s, is kept for `grove thermal` and goes nowhere
 * else (not the app, not the card):
 *   {"s":"thermal_stat","unit":"THERMAL","set":16,"subs":16.0,"lost":0,"mixed":0,"read":40.1,...}
 */
#include <stddef.h>
#include <stdint.h>

void sensors_line(const char *text, int len);    /* c5_coscan.cpp: a LINE SENSOR packet */
void sensors_text(const char *text, int len);    /* c5_coscan.cpp: a LINE GROVE_TEXT packet */
void sensors_thermal(const uint8_t *b, int len); /* c5_coscan.cpp: a LINE THERMAL piece */

/* One value on the screen: what it is, as text and as a number, from which chip (and which of the
 * PaHub's channels), when, and its last readings for a trace. */
#define SENSORS_HIST 48
typedef struct {
    char key[6];        /* the line's key: t, h, p, co2, eco2, tvoc, lux, obj, amb, hdg, ax, ay, az, rgb, mm, jx,
                           jy, btn, time, date, v, i, adc, tmax, tmin, tc, wt, tp, probe, pres, mot */
    char val[24];       /* formatted, with its unit (the ID unit's serial number, 18 characters, whole) */
    char chip[12];
    int8_t ch;          /* -1: a unit on the port itself; 0-5: behind the PaHub, on that channel */
    float num;          /* the value as a number; NAN for text (time, date, rgb, probe) */
    float lo, hi;       /* the lowest and the highest since the unit came; NAN: none yet */
    uint32_t at;
    uint32_t onAt;      /* a yes / no value (pres, mot): when it last read yes; 0 never */
    float hist[SENSORS_HIST];   /* its last readings, a ring (sensors_hist) */
    uint8_t nh, hh;     /* how many there, where the next goes */
} sensor_val_t;

bool sensors_heard(void);                       /* the C5 said what is on the port lately */
const char *sensors_unit(void);                 /* "ENV III", ... ; "" when nothing is plugged in */
uint32_t sensors_unit_age(void);                /* ms since that changed (a unit plugged in or pulled out) */
const char *sensors_list(void);                 /* "sht30@44,qmp6988@70" */
int sensors_sda(void);
int sensors_scl(void);
int sensors_vals(const sensor_val_t **out);     /* the readings, one per key and channel, merged across chips */
const sensor_val_t *sensors_val(const char *key, int ch);   /* key's on channel ch (-1 the port's own); NULL none */
int sensors_hist(const sensor_val_t *v, float *out, int max);   /* its last readings, oldest first: how many */
const char *sensors_label(const char *key);     /* "TEMP", "HUMIDITY", ... */
const char *sensors_fmt(const char *key);       /* how a number of key is shown ("%.1f C"); NULL text, "" yes / no */
bool sensors_is_temp(const char *key);          /* a temperature, in C (t, obj, amb, tmax, tmin, tc, tp) */
uint32_t sensors_gen(void);                     /* changes whenever anything shown changes, but for a thermal
                                                   camera's next picture (sensors_image_t n) */

/* A chip on channel ch (-1 the port's own) warming up, with no reading until then (the TVOC unit's
 * SGP30 its first 15 s after the C5 sets it up, and again whenever it sets it up again): the seconds
 * until a reading (1 at least); 0 when none is. *chip (chip may be NULL): its name. */
int sensors_warmup(int ch, const char **chip);

/* M5Stack's PaHub on the port: each of its channels' unit, found and read on its own. */
#define SENSORS_HUB_CHS 6
bool sensors_hub(void);                         /* the unit on the port is a PaHub */
const char *sensors_hub_unit(int ch);           /* the unit on channel ch: "TOF", ...; "" none */
const char *sensors_hub_list(int ch);           /* its chips: "vl53l0x@29" */

/* The last thermal frame while frames keep coming; false when there is none. */
typedef struct {
    const uint8_t *px;  /* w x h bytes, row by row from the top left as the scene is seen behind the camera
                           (thermal_img.h's thermal_orient): 0 at lo, 255 at hi */
    int w, h;
    int16_t lo, hi, ctr, amb;   /* hundredths of a degree C: the coldest, the hottest, the centre, the
                                   surroundings (INT16_MIN: the camera gives none) */
    uint8_t chip, seq;  /* link_proto.h LINK_THERMAL_*; the frame's number */
    uint32_t at;        /* millis() it came */
    uint32_t atUs;      /* micros() it came: its age on the glass (`grove thermal`) */
    uint32_t n;         /* frames put together so far: another n, another picture */
} sensors_image_t;
bool sensors_image(sensors_image_t *out);
/* The SENSORS screen drew a frame: its canvas, its push to the panel, and the frame's age once pushed
 * (from its last piece in), microseconds (`grove thermal`). */
void sensors_thermal_drawn(uint32_t canvasUs, uint32_t pushUs, uint32_t ageUs);
/* A frame's draw, canvas and push, over this is over the budget (`grove thermal` counts them): part 1's
 * (8c55994f) as measured on a Recon, the normal view, canvas 8.9 ms and push 15.2 ms. Every view since (MAX,
 * each option) is to keep under it. */
#define SENSORS_TH_DRAW_BUDGET_US 24000u
/* A frame's age on the glass over this is late (`grove thermal` counts them). */
#define SENSORS_TH_GLASS_BUDGET_US 40000u
/* The lights took a new colour with a picture drawn (LIGHTS on the crosshair's): counted for `grove thermal`. */
void sensors_thermal_lit(void);
/* Thermal2's refresh and noise filter as thermal_opts.h has them, to the C5 now (LINK_CMD_GROVE_CTL "thermal");
 * again every few seconds while its frames come, by itself. */
void sensors_thermal_opts(void);

/* M5Stack's UnitV2 camera on the port (a serial unit, unitv2_core.h): what its function finds. */
#define SENSORS_CAM_OBJ 6
typedef struct {
    char type[16];      /* "person", "face", "QR/DM/Maxi", a shape's name ... */
    int p;              /* the camera's confidence, percent; -1 none given */
    int x, y, w, h;     /* pixels of its 640 x 480 picture */
} sensors_box_t;
typedef struct {
    uint32_t at;        /* millis() of its newest findings; 0 none yet */
    char fn[24];        /* the function running */
    int n;              /* how many it found; -1 not said */
    int nobj;
    sensors_box_t obj[SENSORS_CAM_OBJ];
    char txt[124];      /* a code's content, the best match's name ("" none) */
    bool more;          /* txt was longer */
    int sc;             /* that match's score, percent; -1 none */
    bool lane;          /* a lane line: a point on it, its slope */
    int lx, ly;
    float lk;
    char reply[64];     /* its last answer to a switch ("function switched to ...", or its error) */
    bool replyErr;
    uint32_t replyAt;
    char want[24];      /* the function asked for from here, until it runs ("" none) */
    uint32_t wantAt;
} sensors_cam_t;
bool sensors_cam_on(void);                      /* the unit on the port is a UnitV2, or a UnitV (V-Function) */
bool sensors_cam_fixed(void);                   /* ... a UnitV: its function is its firmware, not switched from here */
const sensors_cam_t *sensors_cam(void);
/* Switch the serial unit on the port to a UnitV2 function (unitv2_core.h k_uv2_fns[].fn): its rate set
 * to the camera's (115200) first, so a camera not yet heard starts too. NULL: asked (its answer comes
 * as a reply); else why not: "no serial unit", "unknown function". */
const char *sensors_cam_run(const char *fn);

/* The weight unit: what is on it now reads 0. NULL: asked ({"s":"scales","tare":1} answers); else why not. */
const char *sensors_tare(void);
bool sensors_tared(uint32_t *at);               /* the last tare's answer: true done; *at when (0 none) */

/* A serial unit on the port (the C5's grove_uart.cpp): M5Stack's Unit C6L with Meshtastic's serial
 * module in TEXTMSG mode, above all. The newest SENSORS_MSGS lines it sent are kept, with the ones
 * sent to it from here. */
#define SENSORS_MSGS     8
#define SENSORS_SEND_MAX 200    /* a message to it, bytes (grove_uart_core.h GU_SEND_MAX) */
#define SENSORS_TEXT_MAX 252    /* a line from it (GU_LINE_MAX) */
enum { SENSORS_MSG_GOING, SENSORS_MSG_GONE, SENSORS_MSG_NOT_SENT };
typedef struct {
    uint32_t at;                        /* millis() it came, or was sent */
    char from[18];                      /* its sender ("" when the line had none, and for ours) */
    char text[SENSORS_TEXT_MAX + 1];    /* UTF-8, as it came */
    uint8_t mine;                       /* 1: sent from here */
    uint8_t state;                      /* ours: SENSORS_MSG_* */
    uint8_t id;
} sensors_msg_t;

bool sensors_uart(void);                        /* a serial unit is on the port */
bool sensors_mesh(void);                        /* ... and it has sent a Meshtastic line */
uint32_t sensors_baud(void);
int sensors_rx(void);                           /* the C5's pins for it */
int sensors_tx(void);
int sensors_msgs(const sensors_msg_t **out);    /* oldest first */
/* A message to the serial unit (as it is: no line end, a Meshtastic node sends each to the mesh as
 * it reads it). NULL: on its way, its answer (gone, or not) comes from the C5 as SENSOR
 * {"s":"uart",...}; else why not: "no serial unit", "a MIDI unit takes no text", "empty", "too long". */
const char *sensors_send(const char *text, int len);
/* UTF-8 for the screen's font: each character past ASCII one '?'. */
void sensors_ascii(const char *in, char *out, size_t n);

/* The radar kit on the port: its newest reading, for the motion tracker (app_sensors.cpp). */
#define SENSORS_RADAR_TG 3
typedef struct {
    uint32_t at;          /* millis() of its newest reading; 0: none yet */
    char id[8];           /* its mesh node id */
    int8_t pres;          /* someone there 1, nobody 0 */
    float dist, hr, br;   /* metres, per minute, per minute; NAN: not in its newest reading */
    int n;                /* people it tracks; -1 not said */
    long lux;             /* -1 not said */
    int ntg;              /* people it placed */
    float tg[SENSORS_RADAR_TG][3];   /* each: metres across its face (+ to its right), metres out, m/s (+ away) */
    float rng;            /* how far it sees, metres */
} sensors_radar_t;

bool sensors_radar_on(void);                    /* the unit on the port is the radar kit */
const sensors_radar_t *sensors_radar(void);

/* The port's mode: AUTO finds I2C and serial units by themselves; M5Stack's Laser RX (its output on white)
 * and Laser TX (its input on yellow) cannot be found that way and are picked here (PORT MODE on the SENSORS
 * screen, `grove mode`, the app). So can its Unit Synth, on a lead it is not found on, and its Unit MIDI,
 * which is found only once something is played into it: to play its synthesizer with nothing plugged into its
 * MIDI IN. Kept in flash, sent the C5 (GROVE_CTL "mode <name>") at once and every 5 s.
 * In a laser mode the C5 reports {"port":"laser","pin":9,"unit":"LASER RX","list":"laserrx"} and the unit's
 * lines: {"s":"laserrx","a":0,"beam":1,"brk":3,"brkms":420} (beam received now, breaks counted, the last
 * one's length) and {"s":"lasertx","a":0,"laser":1,"blink":0,"link":0}. The Laser TX takes
 * "laser on|off|blink <ms>|link on|off" through sensors_set. The MIDI units' lines: sensors_midi. */
enum { SENSORS_PORT_AUTO, SENSORS_PORT_LASER_RX, SENSORS_PORT_LASER_TX, SENSORS_PORT_SYNTH, SENSORS_PORT_MIDI, SENSORS_PORT_KEY, SENSORS_PORT_MODES };
int sensors_port_mode(void);
void sensors_set_port_mode(int m);
const char *sensors_port_mode_name(int m);
#define SENSORS_LASER_KEEP 4
typedef struct {
    bool seen;            /* a line from it yet */
    bool beam;            /* its beam received now */
    uint32_t n;           /* breaks the C5 has counted */
    uint32_t lastMs;      /* the last one's length (0 until one has ended) */
    uint32_t at[SENSORS_LASER_KEEP];   /* millis() of the newest breaks heard here, newest first (0 none) */
} sensors_laser_t;
const sensors_laser_t *sensors_laser(void);

/* The units the Recon drives rather than reads (sky-spy-c5 grove.cpp grove_ctl; link_proto.h LINK_CMD_GROVE_CTL):
 *   4RELAY   "relay [@ch] <mask>"           its four relays (bit 0 relay 1), each one's light with it
 *   DAC      "dac [@ch] <mV>"               its output, 0-3300 mV (MCP4725)
 *   DAC2     "dac [@ch] <mV> [<mV2>]"       its two outputs, 0-10000 mV (GP8413, its 0-10 V range)
 *   8SERVOS  "servo [@ch] <n> <deg>"        servo n (1-8) to deg (0-180)
 *   ROLLER   "roller [@ch] off|spd <rpm>|pos <deg>"   Roller485 / RollerCAN: off, a speed, a position
 *   SYNTH, MIDI   "synth ..."               M5Stack's MIDI units (sensors_midi)
 * @ch: the unit on that PaHub channel; without it, the first such unit found. Each is answered by the
 * unit's line with what it is set to now (a note struck or let go is not: nothing is set by it), or
 * {"s":"grove","err":"..."}. NULL: sent; else why not. */
const char *sensors_set(const char *cmd);
/* The last {"s":"grove","err":...} the C5 sent, and when (millis(); 0 none): a command it could not do. */
const char *sensors_set_err(uint32_t *at);

/* The small screens on the port (M5Stack's Unit OLED, Mini OLED, LCD; the Digi-Clock): the
 * Recon puts on them, about once a second, the first reading of another unit on the port ("TEMP|23.4 C"),
 * else its clock (selected city, synced by phone or GPS), else its name: GROVE_CTL "show <lines>" and
 * "clock <text>". Called from coscan_tick. */
void sensors_screens_tick(void);
bool sensors_lcd_spans(void);
bool sensors_lcd_maps(void);
const char *sensors_shown(void);                /* what the screens show now ("" none) */
const char *sensors_clock_shown(void);          /* ... and the Digi-Clock */
bool sensors_is_screen(const char *unit);       /* a unit that shows rather than reads */

/* A serial unit whose frames the C5 reads, not lines of text: M5Stack's PM2.5 unit (PMSA003, pms_core.h), its
 * ASR unit (offline voice commands, asr_core.h) and its MIDI unit. Their readings are a unit's like any other:
 * no messages. */
bool sensors_serial_reads(void);
#define SENSORS_ASR_KEEP 4
typedef struct {
    uint32_t at;          /* millis() of the newest command heard; 0 none yet */
    uint32_t n;           /* commands heard since the unit came */
    int id;               /* the newest one's number on the unit */
    char cmd[40];         /* ... its words ("TURN ON THE LIGHT"; its number when the unit's list lacks it) */
    char last[SENSORS_ASR_KEEP][40];   /* the ones before it, newest first ("" none) */
} sensors_asr_t;
const sensors_asr_t *sensors_asr(void);

/* M5Stack's MIDI units (midi_core.h: the names of notes, instruments, drums, reverbs): its Unit Synth (U178, a
 * General MIDI synthesizer with a speaker) and its Unit MIDI (U187, the same synthesizer on an audio jack, a
 * MIDI IN and a MIDI OUT). Either is played and set with sensors_set:
 *   "synth on <note> [vel]"  "synth off <note>"  "synth note <note> [vel] [ms]"   a key struck, let go, both
 *   "synth drum <note> [vel]"                a drum (General MIDI's channel 10)
 *   "synth prog <1-128>"  "synth vol <0-100>"  "synth reverb <0-8>"               its instrument, volume, reverb
 *   "synth stop"                             every sound stopped
 *   "synth thru on|off"                      the MIDI unit: what is played into it on to its synthesizer and OUT
 * notes 0-127 (60 is C4), velocities 1-127. */
#define SENSORS_MIDI_KEYS 16
typedef struct {
    uint32_t setAt;       /* millis() of the newest line with what is set; 0 none yet */
    int prog, vol, rev;   /* the instrument 1-128, the volume in %, the reverb 0-8 (0 none) */
    int thru;             /* 1 on, 0 off; -1: a Unit Synth, it has no MIDI IN */
    uint32_t inAt;        /* millis() of the newest line with what is played in; 0 none yet */
    uint32_t n;           /* messages heard since the unit came */
    int ch;               /* the newest one's channel 1-16; 0 none said */
    char msg[24];         /* the newest one in words: "C4 ON 100" */
    uint8_t keys[SENSORS_MIDI_KEYS];   /* the notes held now, or struck since the line before */
    int nkeys;
    int bpm;              /* the tempo of the clock that comes in; 0 none */
} sensors_midi_t;
bool sensors_midi_on(void);                     /* the unit on the port is one of the two */
bool sensors_midi_in(void);                     /* ... the Unit MIDI: it has a MIDI IN */
bool sensors_midi_here(void);                   /* ... and it is plugged in: no only for a MIDI unit picked by hand */
const sensors_midi_t *sensors_midi(void);
