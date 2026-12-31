/**
 * sensors.cpp - the Grove port's units for the SENSORS screen and the console. See
 * sensors.h. The state is small and lives in PSRAM (the S3's internal RAM is tight).
 */
#include "sensors.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "grove_uart_core.h"
#include "grove_warm_core.h"
#include "launcher.h"
#include "link_proto.h"
#include "loop_prof.h"
#include "midi_core.h"
#include "rb_mesh.h"
#include "rb_pace.h"
#include "rb_piezo.h"
#include <Preferences.h>
#include "sd_log.h"
#include "shell.h"
#include "thermal_img.h"
#include "thermal_opts.h"
#include "unitv2_core.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console: the app reads these lines */
#include "ms_time.h"

#define MAXV      48
#define HEARD_MS  25000UL      /* the C5 says what is there every 10 s */
#define RADAR_UNIT "MR60BHA2"  /* lib/oui_mesh/src/grove_radar.h GROVE_RADAR_UNIT */
#define CAM_UNIT  "UNITV2"     /* sky-spy-c5 grove.cpp: a serial unit that sent a UnitV2's line */
#define SYNTH_UNIT "SYNTH"     /* ... M5Stack's Unit Synth, and its Unit MIDI (a serial unit that sent MIDI) */
#define MIDI_UNIT "MIDI"
#define CHATTY_LOG_MS 10000UL  /* the radar's, the camera's and the MIDI units' readings to the card this often, not
                                  five a second and more */
#define GOING_MS  20000UL      /* a message to the serial unit with no answer this long: not sent */
#define IMAGE_MS  5000UL       /* a thermal frame is shown this long after the last one */
#define TAKE_MS   1000UL       /* a thermal frame's readings kept (tiles, card, MCP) once a second, not 16 times */
#define APP_MS    250UL        /* its picture to the app at most this often */
#define TH_SET_MS 5000UL       /* Thermal2's refresh and noise filter (thermal_opts.h) to the C5 again this often while
                                  its frames come: a C5 started again since has them back within this */
#define TH_WIN_MS 10000UL      /* `grove thermal` counts this long a time */

static_assert(SENSORS_SEND_MAX == GU_SEND_MAX && SENSORS_TEXT_MAX == GU_LINE_MAX, "as the C5 has them");
static_assert(SENSORS_CAM_OBJ == UV2_MAX_OBJ, "as the C5 sends them");

/* `grove thermal`: the thermal frames in, drawn and sent over one window */
struct ThWin {
    uint32_t from, ms;         /* when it began; how long it ran (a closed one; 0 none yet) */
    uint32_t in, gaps, lost, maxGap;   /* whole frames in; frames the C5 numbered that never came; frames
                                          given up (a piece missing); the longest wait between two, ms */
    uint32_t drawn, drawUs, drawMax, pushUs, pushMax;   /* on the screen: frames, canvas and push times (us) */
    uint32_t ageUs, ageMax;    /* a frame's age once on the glass: from its last piece in to its push done (us) */
    uint32_t over, late;       /* frames over the draw budget (SENSORS_TH_DRAW_BUDGET_US), late to the glass (_GLASS_) */
    uint32_t app, skipped;     /* to the phone: lines sent; lines left out (its link backed up) */
    uint32_t crc;              /* the link's packets with a bad CRC (any kind: bytes lost on the way) */
    uint32_t lit;              /* the lights' new colours sent with the pictures */
};

struct State {
    char unit[32];
    char list[160];
    int sda, scl;
    bool uart, mesh;
    uint32_t baud;
    int rx, tx;                /* a serial unit's; tx: a unit on one pin (a laser, the Unit Synth), that pin */
    uint32_t heardAt;
    uint32_t unitAt;           /* millis() the unit on the port last changed */
    uint8_t hubMask;           /* the PaHub's channels with a unit, as its last line said */
    char hubUnit[SENSORS_HUB_CHS][24];
    char hubList[SENSORS_HUB_CHS][96];
    sensor_val_t v[MAXV];
    int nv;
    gw_warm_t warm[1 + SENSORS_HUB_CHS];   /* a chip warming up (grove_warm_core.h): the port's own unit's [0], channel ch's [1 + ch] */
    uint32_t gen;
    sensors_radar_t radar;
    uint32_t radarLogAt, camLogAt, synthLogAt, midiLogAt;
    sensors_cam_t cam;
    uint32_t tareAt;
    bool tareOk;
    thermal_asm_t *img;        /* the thermal camera's frames, put back together (PSRAM, made on its first piece) */
    char *imgLine;             /* the app's line for a frame */
    uint32_t imgAt, imgSkipped, imgUs;
    uint32_t takeAt, appAt;    /* a frame's readings last kept (once a second); a picture last sent the app */
    ThWin thCur, thLast;       /* `grove thermal`: this window and the last whole one */
    uint32_t thLost0;          /* the assembler's lost frames when thCur began */
    uint32_t thCrc0;           /* the link's bad packets when thCur began */
    uint32_t thPrevAt;         /* the last whole frame's millis() */
    uint8_t thPrevSeq;
    char thC5[LINK_PAYLOAD_MAX + 1];   /* the C5's last thermal_stat line */
    uint32_t thSetAt;          /* Thermal2's settings last sent the C5 */
    uint32_t thC5At;
    sensors_asr_t asr;         /* the ASR unit's commands heard */
    sensors_laser_t laser;     /* the Laser RX's breaks */
    sensors_midi_t midi;       /* a MIDI unit: what is set on it, what is played into it */
    bool away;                 /* ... one picked by hand, with nothing plugged in */
    uint32_t modeAt;           /* the port's mode last sent the C5 */
    char setErr[48];           /* the C5's last {"s":"grove","err":...}: a command it could not do */
    uint32_t setErrAt;
    uint32_t lcdSpanAt;
    bool lcdMaps;
    char shown[96];            /* the small screens: what they were last given ("show"), and when */
    char clock[16];            /* ... the Digi-Clock ("clock") */
    uint32_t shownAt, clockAt;
    sensors_msg_t msg[SENSORS_MSGS];
    int nmsg;
    uint8_t nextId;
    char line[1700];           /* a text line as JSON (252 tabs, escaped, at most) */
    char out[1720];            /* one console line, built whole */
    char sendLine[1300];       /* a message sent from here as JSON (200 bytes, escaped, at most) */
    char sendOut[1320];        /* ... its console line: buffers of its own, whoever sends */
};
static State *s;

static State *st(void)
{
    if (!s) s = (State *)heap_caps_calloc(1, sizeof(State), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s;
}

/* A console line in one write: the Bluetooth console sends each write as it comes, so a line
 * written in pieces could reach the app with another between them. */
static void console_in(char *out, int cap, const char *line, int n)
{
    static const char k_pre[] = "SENSOR ";
    const int pre = (int)sizeof(k_pre) - 1;
    if (n < 0 || pre + n + 1 > cap) return;
    memcpy(out, k_pre, (size_t)pre);
    memcpy(out + pre, line, (size_t)n);
    out[pre + n] = '\n';
    Serial.write((const uint8_t *)out, (size_t)(pre + n + 1));
}

static void console(State *x, const char *line, int n)
{
    if (x) console_in(x->out, (int)sizeof(x->out), line, n);
}

/* The keys a reading can carry, how each is shown. A key two chips of one unit both send (the ENV
 * units' temperature, on the humidity chip and the pressure chip) is shown once, from the chip that
 * sent it first. fmt NULL: a string, as it comes; "": yes / no. */
static const struct { const char *key, *label, *fmt; } k_keys[] = {
    { "t", "TEMP", "%.1f C" },        { "h", "HUMIDITY", "%.0f %%" },   { "p", "PRESSURE", "%.0f HPA" },
    { "co2", "CO2", "%.0f PPM" },     { "eco2", "ECO2", "%.0f PPM" },   { "tvoc", "TVOC", "%.0f PPB" },
    { "lux", "LIGHT", "%.0f LX" },    { "obj", "OBJECT", "%.1f C" },    { "amb", "AMBIENT", "%.1f C" },
    { "tmax", "HOTTEST", "%.1f C" },  { "tmin", "COLDEST", "%.1f C" },  { "tc", "CENTER", "%.1f C" },
    { "tp", "PROBE", "%.1f C" },      { "probe", "PROBE", NULL },       { "hdg", "HEADING", "%.0f DEG" },
    { "ax", "ACCEL X", "%.2f G" },    { "ay", "ACCEL Y", "%.2f G" },    { "az", "ACCEL Z", "%.2f G" },
    { "rgb", "COLOR", "#%s" },        { "mm", "DISTANCE", "%.0f MM" },  { "wt", "WEIGHT", "%.1f G" },
    { "pres", "PRESENCE", "" },       { "mot", "MOTION", "" },          { "jx", "STICK X", "%.0f" },
    { "jy", "STICK Y", "%.0f" },      { "btn", "BUTTON", "%.0f" },      { "time", "TIME", NULL },
    { "date", "DATE", NULL },         { "v", "VOLTS", "%.3f V" },       { "i", "CURRENT", "%.3f A" },
    { "adc", "ADC", "%.0f" },
    { "pm1", "PM1.0", "%.0f UG/M3" }, { "pm25", "PM2.5", "%.0f UG/M3" }, { "pm10", "PM10", "%.0f UG/M3" },
    { "vo", "OUTPUT", "%.2f V" },     { "vo2", "OUTPUT 2", "%.2f V" },  { "rl", "RELAY MASK", "%.0f" },
    { "s1", "SERVO 1", "%.0f DEG" },  { "s2", "SERVO 2", "%.0f DEG" },  { "s3", "SERVO 3", "%.0f DEG" },
    { "s4", "SERVO 4", "%.0f DEG" },  { "s5", "SERVO 5", "%.0f DEG" },  { "s6", "SERVO 6", "%.0f DEG" },
    { "s7", "SERVO 7", "%.0f DEG" },  { "s8", "SERVO 8", "%.0f DEG" },  { "on", "MOTOR", "" },
    { "mode", "MODE", NULL },         { "rpm", "SPEED", "%.0f RPM" },   { "pos", "POSITION", "%.1f DEG" },
    { "vin", "SUPPLY", "%.1f V" },    { "sn", "SERIAL", NULL },         { "io", "PINS", "%.0f" },        { "dir", "INPUTS", "%.0f" },
    { "beam", "BEAM", "" },           { "brk", "BREAKS", "%.0f" },      { "brkms", "LAST BREAK", "%.0f MS" },
    { "laser", "LASER", "" },         { "blink", "BLINK", "%.0f MS" },  { "link", "LINK", "" },
    { "prog", "INSTRUMENT", "%.0f" }, { "vol", "VOLUME", "%.0f %%" },   { "rev", "REVERB", "%.0f" },
    { "thru", "THRU", "" },           { "msg", "PLAYED", NULL },        { "mch", "CHANNEL", "%.0f" },
    { "bpm", "TEMPO", "%.0f BPM" },
    { "pressed", "PRESSED", "%.0f" }, { "presses", "PRESSES", "%.0f" }, { "holdms", "LAST MS", "%.0f" },
    { "gest", "GESTURE", NULL },     { "gcnt", "GESTURES", "%.0f" },
};

const char *sensors_label(const char *key)
{
    for (auto &k : k_keys)
        if (!strcmp(k.key, key)) return k.label;
    return key;
}

const char *sensors_fmt(const char *key)
{
    for (auto &k : k_keys)
        if (!strcmp(k.key, key)) return k.fmt;
    return NULL;
}

bool sensors_is_temp(const char *key)
{
    for (auto &k : k_keys)
        if (!strcmp(k.key, key)) return k.fmt && !strcmp(k.fmt, "%.1f C");
    return false;
}

/* A number into a value: its range so far and its trace. */
static void take_num(sensor_val_t &v, float num, uint32_t now)
{
    v.num = num;
    if (isnan(num)) return;
    if (num != 0) v.onAt = now ? now : 1;
    if (isnan(v.lo) || num < v.lo) v.lo = num;
    if (isnan(v.hi) || num > v.hi) v.hi = num;
    v.hist[v.hh] = num;
    v.hh = (uint8_t)((v.hh + 1) % SENSORS_HIST);
    if (v.nh < SENSORS_HIST) v.nh++;
}

static void put(State *x, const char *key, const char *val, float num, const char *chip, int ch, uint32_t now)
{
    for (int i = 0; i < x->nv; i++) {
        sensor_val_t &v = x->v[i];
        if (strcmp(v.key, key) || v.ch != ch) continue;
        if (strcmp(v.chip, chip) && now - v.at < 10000) return;   /* another chip of the unit has this one */
        if (strcmp(v.val, val) || strcmp(v.chip, chip)) {
            strlcpy(v.val, val, sizeof(v.val));
            strlcpy(v.chip, chip, sizeof(v.chip));
            x->gen++;
        }
        take_num(v, num, now);
        v.at = now;
        return;
    }
    if (x->nv >= MAXV) return;
    sensor_val_t &v = x->v[x->nv++];
    memset(&v, 0, sizeof v);
    strlcpy(v.key, key, sizeof(v.key));
    strlcpy(v.val, val, sizeof(v.val));
    strlcpy(v.chip, chip, sizeof(v.chip));
    v.ch = (int8_t)ch;
    v.lo = v.hi = NAN;
    take_num(v, num, now);
    v.at = now;
    x->gen++;
}

/* The readings of the unit on a hub channel: gone with it (another unit's from here on). */
static void drop_ch(State *x, int ch)
{
    x->warm[ch + 1].at = 0;
    int w = 0;
    for (int i = 0; i < x->nv; i++)
        if (x->v[i].ch != ch) {
            if (w != i) x->v[w] = x->v[i];
            w++;
        }
    x->nv = w;
}

/* The radar kit's reading into its record (sensors_radar_t). */
static void radar_take(State *x, JsonObject o, uint32_t now)
{
    sensors_radar_t &r = x->radar;
    r.at = now ? now : 1;
    strlcpy(r.id, o["id"] | "", sizeof(r.id));
    r.pres = (int8_t)((o["pres"] | 0) ? 1 : 0);
    r.dist = o["dist"].isNull() ? NAN : o["dist"].as<float>();
    r.hr = o["hr"].isNull() ? NAN : o["hr"].as<float>();
    r.br = o["br"].isNull() ? NAN : o["br"].as<float>();
    r.n = o["n"] | -1;
    r.lux = o["lux"] | -1L;
    r.rng = o["rng"] | 6.0f;
    r.ntg = 0;
    for (JsonVariant v : o["tg"].as<JsonArray>()) {
        JsonArray p = v.as<JsonArray>();
        if (r.ntg >= SENSORS_RADAR_TG || p.size() < 3) break;
        for (int k = 0; k < 3; k++) r.tg[r.ntg][k] = p[k].as<float>();
        r.ntg++;
    }
}

/* The UnitV2's findings, or its answer to a switch, into its record (sensors_cam_t). */
static void cam_take(State *x, JsonObject o, uint32_t now)
{
    sensors_cam_t &c = x->cam;
    const char *msg = o["msg"] | (const char *)nullptr, *err = o["err"] | (const char *)nullptr;
    if (msg || err) {
        strlcpy(c.reply, msg ? msg : err, sizeof c.reply);
        c.replyErr = !msg;
        c.replyAt = now ? now : 1;
        if (err) c.want[0] = 0;                 /* it did not take it */
        /* "function switched to Camera Stream.": it runs now, findings or not (VIDEO ONLY prints none) */
        static const char k_sw[] = "function switched to ";
        if (msg && !strncmp(msg, k_sw, sizeof k_sw - 1)) {
            const char *f = msg + sizeof k_sw - 1;
            size_t n = strlen(f);
            if (n && f[n - 1] == '.') n--;
            if (n && n < sizeof c.fn) {
                memcpy(c.fn, f, n);
                c.fn[n] = 0;
                c.want[0] = 0;
                c.nobj = 0;
                c.n = -1;
                c.txt[0] = 0;
                c.lane = false;
            }
        }
        x->gen++;
        return;
    }
    const char *fn = o["fn"] | "";
    if (!fn[0]) return;
    strlcpy(c.fn, fn, sizeof c.fn);
    if (c.want[0] && !strcmp(c.want, fn)) c.want[0] = 0;   /* it runs */
    c.at = now ? now : 1;
    c.n = o["n"] | -1;
    c.sc = o["sc"] | -1;
    c.lane = !o["lx"].isNull();
    c.lx = o["lx"] | 0;
    c.ly = o["ly"] | 0;
    c.lk = o["lk"] | 0.0f;
    strlcpy(c.txt, o["txt"] | "", sizeof c.txt);
    c.more = (o["more"] | 0) != 0;
    c.nobj = 0;
    for (JsonVariant b : o["o"].as<JsonArray>()) {
        JsonArray a = b.as<JsonArray>();
        if (c.nobj >= SENSORS_CAM_OBJ || a.size() < 6) break;
        sensors_box_t &k = c.obj[c.nobj++];
        strlcpy(k.type, a[0] | "", sizeof k.type);
        k.p = a[1] | -1;
        k.x = a[2] | 0;
        k.y = a[3] | 0;
        k.w = a[4] | 0;
        k.h = a[5] | 0;
    }
    x->gen++;
}

/* The ASR unit's command into its record (sensors_asr_t): the one before it kept among the last. */
static void asr_take(State *x, JsonObject o, uint32_t now)
{
    sensors_asr_t &a = x->asr;
    const char *cmd = o["cmd"] | "";
    int id = o["cid"] | -1;
    uint32_t n = o["hn"] | 0UL;
    if (n == a.n && a.at) return;               /* the same command said again (the C5 repeats its line) */
    if (a.at && a.cmd[0]) {
        memmove(&a.last[1], &a.last[0], sizeof(a.last[0]) * (SENSORS_ASR_KEEP - 1));
        strlcpy(a.last[0], a.cmd, sizeof a.last[0]);
    }
    if (cmd[0]) strlcpy(a.cmd, cmd, sizeof a.cmd);
    else snprintf(a.cmd, sizeof a.cmd, "COMMAND %d", id);
    a.id = id;
    a.n = n;
    a.at = now ? now : 1;
    x->gen++;
}

/* The Laser RX's line: a break counted is an alert (a beep, a toast), its time kept. */
static void laser_take(State *x, JsonObject o, uint32_t now)
{
    sensors_laser_t &l = x->laser;
    l.beam = (o["beam"] | 0) == 1;
    l.lastMs = o["brkms"] | 0UL;
    uint32_t n = o["brk"] | 0UL;
    if (l.seen && n > l.n) {
        memmove(&l.at[1], &l.at[0], sizeof(l.at[0]) * (SENSORS_LASER_KEEP - 1));
        l.at[0] = now ? now : 1;
        shell_beep(RB_PIEZO_HZ, 120);
        shell_toast("BEAM BROKEN", C_RED, 2000);
    }
    if (n != l.n || !l.seen) x->gen++;
    l.n = n;
    l.seen = true;
}

/* What is set on a MIDI unit (the C5 keeps it: the synthesizer never answers). */
static void synth_take(State *x, JsonObject o, uint32_t now)
{
    sensors_midi_t &m = x->midi;
    int prog = o["prog"] | 1, vol = o["vol"] | 0, rev = o["rev"] | 0, thru = o["thru"] | -1;
    if (!m.setAt || prog != m.prog || vol != m.vol || rev != m.rev || thru != m.thru) x->gen++;
    m.prog = prog;
    m.vol = vol;
    m.rev = rev;
    m.thru = thru;
    m.setAt = now ? now : 1;
}

/* What is played into the Unit MIDI: the newest message, the keys held, the tempo. */
static void midi_take(State *x, JsonObject o, uint32_t now)
{
    sensors_midi_t &m = x->midi;
    m.n = o["n"] | 0UL;
    m.ch = o["mch"] | 0;
    strlcpy(m.msg, o["msg"] | "", sizeof m.msg);
    m.bpm = o["bpm"] | 0;
    m.nkeys = 0;
    for (JsonVariant k : o["keys"].as<JsonArray>()) {
        int note = k | -1;
        if (note < 0 || note > 127) continue;
        if (m.nkeys >= SENSORS_MIDI_KEYS) break;
        m.keys[m.nkeys++] = (uint8_t)note;
    }
    m.inAt = now ? now : 1;
    x->gen++;                                   /* the C5 sends one on a change, and one every 2 s */
}

/* ------------------------------------------------------------- a serial unit's messages */
static sensors_msg_t &msg_new(State *x)
{
    if (x->nmsg == SENSORS_MSGS) {              /* the oldest goes */
        memmove(&x->msg[0], &x->msg[1], sizeof(sensors_msg_t) * (SENSORS_MSGS - 1));
        x->nmsg--;
    }
    sensors_msg_t &m = x->msg[x->nmsg++];
    memset(&m, 0, sizeof(m));
    uint32_t now = millis();
    m.at = now ? now : 1;
    x->gen++;
    return m;
}

/* t[0..n) as a JSON string, quotes and all, at o: its length, or -1 when it would not fit. */
static int json_str(char *o, int cap, const char *t, int n)
{
    int k = 0;
    if (cap < 2) return -1;
    o[k++] = '"';
    for (int i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)t[i];
        if (ch == '"' || ch == '\\') {
            if (k + 3 > cap) return -1;
            o[k++] = '\\';
            o[k++] = (char)ch;
        } else if (ch < 0x20) {
            if (k + 7 > cap) return -1;
            k += snprintf(o + k, (size_t)(cap - k), "\\u%04x", ch);
        } else {
            if (k + 2 > cap) return -1;
            o[k++] = (char)ch;
        }
    }
    if (k + 2 > cap) return -1;
    o[k++] = '"';
    return k;
}

void sensors_text(const char *text, int len)
{
    State *x = st();
    if (!x || len <= 0) return;
    if (len > SENSORS_TEXT_MAX) len = SENSORS_TEXT_MAX;
    if (!gu_line_text(text, len)) return;       /* the C5 sends only text; anything else is noise */
    int fl = 0, at = 0;
    bool named = gu_mesh_split(text, len, &fl, &at);
    sensors_msg_t &m = msg_new(x);
    m.state = SENSORS_MSG_GONE;
    if (named) {
        memcpy(m.from, text, (size_t)fl);
        m.from[fl] = 0;
        memcpy(m.text, text + at, (size_t)(len - at));
        m.text[len - at] = 0;
    } else {
        memcpy(m.text, text, (size_t)len);
        m.text[len] = 0;
    }
    /* SENSOR {"s":"uart","from":"ABCD","text":"..."}: for the app's list (not the card's log) */
    char *line = x->line;
    const int cap = (int)sizeof(x->line);
    int n = snprintf(line, (size_t)cap, "{\"s\":\"uart\"");
    if (named) {
        n += snprintf(line + n, (size_t)(cap - n), ",\"from\":");
        int k = json_str(line + n, cap - n, m.from, fl);
        if (k < 0) return;
        n += k;
    }
    n += snprintf(line + n, (size_t)(cap - n), ",\"text\":");
    int k = json_str(line + n, cap - n, m.text, (int)strlen(m.text));
    if (k < 0 || n + k + 1 >= cap) return;
    n += k;
    line[n++] = '}';
    console(x, line, n);
}

const char *sensors_send(const char *text, int len)
{
    State *x = st();
    /* a Laser TX lent to its link sends too (the C5 answers "laser link off" when it is not) */
    if (!x || (!sensors_uart() && !(sensors_heard() && !strcmp(x->unit, "LASER TX")))) return "no serial unit";
    if (sensors_midi_on()) return "a MIDI unit takes no text";
    if (len <= 0) return "empty";
    if (len > SENSORS_SEND_MAX) return "too long";
    uint8_t id = ++x->nextId;
    if (!id) id = ++x->nextId;                  /* 0 is no message's */
    sensors_msg_t &m = msg_new(x);
    m.mine = 1;
    m.state = SENSORS_MSG_GOING;
    m.id = id;
    memcpy(m.text, text, (size_t)len);
    m.text[len] = 0;
    shell_link_send(LINK_T_CMD, LINK_CMD_GROVE_TX, id, (const uint8_t *)text, len);
    /* SENSOR {"s":"uart","mine":1,"id":3,"text":"..."}: the app's list has it, sent from the screen
     * or the console; the C5's answer names the id */
    char *line = x->sendLine;
    const int cap = (int)sizeof(x->sendLine);
    int n = snprintf(line, (size_t)cap, "{\"s\":\"uart\",\"mine\":1,\"id\":%u,\"text\":", (unsigned)id);
    int k = json_str(line + n, cap - n, m.text, len);
    if (k >= 0 && n + k + 1 < cap) {
        n += k;
        line[n++] = '}';
        console_in(x->sendOut, (int)sizeof(x->sendOut), line, n);
    }
    return nullptr;
}

/* The C5's answer for a message sent from here: gone, or not. */
static void msg_answer(State *x, JsonObject o)
{
    int id = o["id"] | -1;
    bool gone = !o["sent"].isNull();
    for (int i = x->nmsg - 1; i >= 0; i--) {
        sensors_msg_t &m = x->msg[i];
        if (!m.mine || m.id != id || m.state != SENSORS_MSG_GOING) continue;
        m.state = gone ? SENSORS_MSG_GONE : SENSORS_MSG_NOT_SENT;
        x->gen++;
        return;
    }
}

/* ------------------------------------------------------------- the camera, the scales */
const char *sensors_cam_run(const char *fn)
{
    State *x = st();
    if (!x || !sensors_uart()) return "no serial unit";
    if (sensors_midi_on()) return "a MIDI unit, no camera";
    if (sensors_cam_fixed()) return "a UnitV: its function is its firmware (M5Burner)";
    bool known = false;
    for (int i = 0; i < UV2_NFNS; i++) known |= !strcmp(k_uv2_fns[i].fn, fn);
    char line[96];
    int n = known ? uv2_cmd(fn, line, sizeof line) : 0;
    if (n <= 0) return "unknown function";
    /* the camera's rate first: a UnitV2 still quiet has not been heard at it yet */
    static const char k_baud[] = "baud 115200";
    shell_link_send(LINK_T_CMD, LINK_CMD_GROVE_CTL, 0, (const uint8_t *)k_baud, (int)sizeof k_baud - 1);
    shell_link_send(LINK_T_CMD, LINK_CMD_GROVE_TX, 0, (const uint8_t *)line, n);   /* id 0: no message's */
    strlcpy(x->cam.want, fn, sizeof x->cam.want);
    uint32_t now = millis();
    x->cam.wantAt = now ? now : 1;
    x->gen++;
    return nullptr;
}

bool sensors_cam_on(void) { return sensors_heard() && sensors_uart() && (!strcmp(s->unit, CAM_UNIT) || !strcmp(s->unit, "UNITV")); }
bool sensors_cam_fixed(void) { return sensors_cam_on() && !strcmp(s->unit, "UNITV"); }

const sensors_cam_t *sensors_cam(void)
{
    static sensors_cam_t none;
    State *x = st();
    return x ? &x->cam : &none;
}

void sensors_thermal_opts(void)
{
    State *x = st();
    if (!x) return;
    const thermal_opts_t *o = thermal_opts();
    char k[24];
    int n = snprintf(k, sizeof k, "thermal %u %u", (unsigned)o->rate, (unsigned)o->noise);
    if (n <= 0 || n >= (int)sizeof k) return;
    x->thSetAt = ms_stamp(millis());
    shell_link_send(LINK_T_CMD, LINK_CMD_GROVE_CTL, 0, (const uint8_t *)k, n);
}

const char *sensors_tare(void)
{
    if (!sensors_heard()) return "the C5 is not reading the port";
    static const char k[] = "tare";
    shell_link_send(LINK_T_CMD, LINK_CMD_GROVE_CTL, 0, (const uint8_t *)k, (int)sizeof k - 1);
    return nullptr;
}

const char *sensors_set(const char *cmd)
{
    State *x = st();
    if (!x || !sensors_heard()) return "the C5 is not reading the port";
    int n = (int)strlen(cmd);
    if (n <= 0 || n > 120) return "empty or too long";
    shell_link_send(LINK_T_CMD, LINK_CMD_GROVE_CTL, 0, (const uint8_t *)cmd, n);
    return nullptr;
}

const char *sensors_set_err(uint32_t *at)
{
    State *x = st();
    *at = x ? x->setErrAt : 0;
    return x ? x->setErr : "";
}

/* ------------------------------------------------------------- the port's mode (M5Stack's Laser RX / TX, its MIDI units) */
static const char *const k_modes[SENSORS_PORT_MODES] = { "auto", "laser-rx", "laser-tx", "synth", "midi", "key" };
static int s_mode = -1;                    /* -1: not read from flash yet */

int sensors_port_mode(void)
{
    if (s_mode < 0) {
        s_mode = SENSORS_PORT_AUTO;
        Preferences p;
        if (p.begin("recon-ui", true)) {
            int m = p.getUChar("gmode", SENSORS_PORT_AUTO);
            if (m >= 0 && m < SENSORS_PORT_MODES) s_mode = m;
            p.end();
        }
    }
    return s_mode;
}

const char *sensors_port_mode_name(int m) { return m >= 0 && m < SENSORS_PORT_MODES ? k_modes[m] : "auto"; }

static void mode_send(State *x)
{
    char k[24];
    int n = snprintf(k, sizeof k, "mode %s", k_modes[sensors_port_mode()]);
    shell_link_send(LINK_T_CMD, LINK_CMD_GROVE_CTL, 0, (const uint8_t *)k, n);
    uint32_t t = millis();
    if (x) x->modeAt = t ? t : 1;
}

void sensors_set_port_mode(int m)
{
    if (m < 0 || m >= SENSORS_PORT_MODES) return;
    if (m != sensors_port_mode()) {
        s_mode = m;
        Preferences p;
        if (p.begin("recon-ui", false)) {
            p.putUChar("gmode", (uint8_t)m);
            p.end();
        }
    }
    mode_send(st());
}

const sensors_laser_t *sensors_laser(void)
{
    static sensors_laser_t none;
    State *x = st();
    return x ? &x->laser : &none;
}

static const char *const k_screens[] = { "OLED", "MINI OLED", "GLASS", "GLASS2", "MINI / GLASS2", "LCD", "DIGI-CLOCK" };
bool sensors_is_screen(const char *unit)
{
    for (const char *u : k_screens)
        if (!strcmp(u, unit)) return true;
    return false;
}

bool sensors_serial_reads(void)
{
    return sensors_uart() && (!strcmp(s->unit, "PM2.5") || !strcmp(s->unit, "ASR") || !strcmp(s->unit, MIDI_UNIT));
}

bool sensors_midi_in(void) { return sensors_uart() && !strcmp(s->unit, MIDI_UNIT); }
bool sensors_midi_on(void) { return sensors_midi_in() || (sensors_heard() && !s->uart && !strcmp(s->unit, SYNTH_UNIT)); }
bool sensors_midi_here(void) { return sensors_midi_on() && !s->away; }

const sensors_midi_t *sensors_midi(void)
{
    static sensors_midi_t none;
    State *x = st();
    return x ? &x->midi : &none;
}

const sensors_asr_t *sensors_asr(void)
{
    static sensors_asr_t none;
    State *x = st();
    return x ? &x->asr : &none;
}

bool sensors_lcd_maps(void) { return sensors_lcd_spans() && s->lcdMaps; }
bool sensors_lcd_spans(void) {
    return s && s->lcdSpanAt && millis()-s->lcdSpanAt<5000;
}
const char *sensors_shown(void) { return s ? s->shown : ""; }
const char *sensors_clock_shown(void) { return s ? s->clock : ""; }

/* What the small screens show: the first reading of a unit on the port that is no screen ("TEMP|23.4 C"; the
 * Digi-Clock its number), else the Recon's local clock, else its name. */
static void screen_text(State *x, char *show, size_t sn, char *clk, size_t cn)
{
    for (int i = 0; i < x->nv; i++) {
        const sensor_val_t &v = x->v[i];
        const char *unit = v.ch < 0 ? x->unit : x->hubUnit[v.ch];
        if (sensors_is_screen(unit) || !v.val[0]) continue;
        snprintf(show, sn, "%s|%s", sensors_label(v.key), v.val);
        if (isnan(v.num)) snprintf(clk, cn, "----");
        else if (fabsf(v.num) < 100) snprintf(clk, cn, "%.1f", v.num);
        else if (fabsf(v.num) < 10000) snprintf(clk, cn, "%.0f", v.num);
        else snprintf(clk, cn, "----");
        return;
    }
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    if (tv.tv_sec >= 1600000000) {
        time_t t = tv.tv_sec;
        struct tm g;
        localtime_r(&t, &g);
        strftime(show, sn, "RECON|%H:%M %Z", &g);
        snprintf(clk, cn, "%02d:%02d", g.tm_hour, g.tm_min);
        return;
    }
    snprintf(show, sn, "OUI SPY|RECON");
    snprintf(clk, cn, "----");
}

#define SHOW_MS  1000UL        /* a change to the small screens goes no sooner than this after the last */
#define SHOW_AGAIN_MS 5000UL   /* ... and the same again this often (a C5 started again has it back) */

#define MODE_AGAIN_MS 5000UL   /* the port's mode to the C5 again this often (a C5 started again is in AUTO) */

void sensors_screens_tick(void)
{
    State *x = s;
    if (x && sensors_port_mode() != SENSORS_PORT_AUTO && millis() - x->modeAt >= MODE_AGAIN_MS) mode_send(x);
    if (!x || !sensors_heard() || x->uart) return;
    bool screen = false, clock = false;
    for (int c = -1; c < SENSORS_HUB_CHS; c++) {
        const char *u = c < 0 ? x->unit : x->hubUnit[c];
        if (!sensors_is_screen(u)) continue;
        if (!strcmp(u, "DIGI-CLOCK")) clock = true;
        else screen = true;
    }
    if (!screen) x->shown[0] = 0;
    if (!clock) x->clock[0] = 0;
    if (!screen && !clock) return;
    uint32_t now = millis();
    char show[sizeof x->shown], clk[sizeof x->clock], cmd[sizeof x->shown + 8];
    screen_text(x, show, sizeof show, clk, sizeof clk);
    if (screen && ((strcmp(show, x->shown) && now - x->shownAt >= SHOW_MS) || now - x->shownAt >= SHOW_AGAIN_MS)) {
        int n = snprintf(cmd, sizeof cmd, "show %s", show);
        if (n > 0 && n < (int)sizeof cmd) shell_link_send(LINK_T_CMD, LINK_CMD_GROVE_CTL, 0, (const uint8_t *)cmd, n);
        if (strcmp(show, x->shown)) x->gen++;
        strlcpy(x->shown, show, sizeof x->shown);
        x->shownAt = now ? now : 1;
    }
    if (clock && ((strcmp(clk, x->clock) && now - x->clockAt >= SHOW_MS) || now - x->clockAt >= SHOW_AGAIN_MS)) {
        int n = snprintf(cmd, sizeof cmd, "clock %s", clk);
        if (n > 0 && n < (int)sizeof cmd) shell_link_send(LINK_T_CMD, LINK_CMD_GROVE_CTL, 0, (const uint8_t *)cmd, n);
        if (strcmp(clk, x->clock)) x->gen++;
        strlcpy(x->clock, clk, sizeof x->clock);
        x->clockAt = now ? now : 1;
    }
}

bool sensors_tared(uint32_t *at)
{
    State *x = st();
    *at = x ? x->tareAt : 0;
    return x && x->tareOk;
}

/* ------------------------------------------------------------- the C5's lines */
/* A line's readings (a chip's, the camera's, the thermal camera's) into what the screen shows. */
static void take(State *x, const char *text, int len)
{
    JsonDocument doc;
    if (deserializeJson(doc, text, (size_t)len)) return;
    uint32_t now = millis();
    if (!strcmp(doc["s"] | "", "unitlcd") && (doc["span"] | 0)==1) {
        x->lcdSpanAt=now ? now : 1;
        x->lcdMaps=doc["maps"].is<unsigned>();
    }
    const char *port = doc["port"] | (const char *)nullptr;
    if (port) {                                 /* what is plugged in */
        x->heardAt = now ? now : 1;
        if (!strcmp(port, "hub")) {             /* the unit on one of the PaHub's channels */
            int ch = doc["ch"] | -1;
            if (ch < 0 || ch >= SENSORS_HUB_CHS) return;
            const char *unit = doc["unit"] | "", *list = doc["list"] | "";
            if (strcmp(unit, x->hubUnit[ch]) || strcmp(list, x->hubList[ch])) {
                strlcpy(x->hubUnit[ch], unit, sizeof x->hubUnit[ch]);
                strlcpy(x->hubList[ch], list, sizeof x->hubList[ch]);
                drop_ch(x, ch);
                x->gen++;
            }
            x->hubMask |= (uint8_t)(1u << ch);
            return;
        }
        bool none = !strcmp(port, "none"), uart = !strcmp(port, "uart");
        const char *unit = none ? "" : (doc["unit"] | "");
        const char *list = none || uart ? "" : (doc["list"] | "");
        if (strcmp(unit, x->unit) || strcmp(list, x->list) || uart != x->uart) {
            strlcpy(x->unit, unit, sizeof(x->unit));
            strlcpy(x->list, list, sizeof(x->list));
            x->nv = 0;                          /* another unit: its own readings from here on */
            memset(x->warm, 0, sizeof x->warm);
            x->lcdSpanAt=0;
            x->unitAt = now ? now : 1;
            x->imgAt = 0;                       /* and no picture until its own */
            memset(&x->cam, 0, sizeof x->cam);
            memset(&x->asr, 0, sizeof x->asr);
            memset(&x->laser, 0, sizeof x->laser);
            memset(&x->midi, 0, sizeof x->midi);
            x->tareAt = 0;
            x->gen++;
        }
        bool away = (doc["here"] | 1) == 0;     /* a MIDI unit picked by hand: plugged in or not */
        if (away != x->away) {
            x->away = away;
            x->gen++;
        }
        uint8_t mask = 0;                       /* a PaHub's channels with a unit: the others' units are gone */
        for (JsonVariant c : doc["hub"].as<JsonArray>()) {
            int k = c | -1;
            if (k >= 0 && k < SENSORS_HUB_CHS) mask |= (uint8_t)(1u << k);
        }
        for (int c = 0; c < SENSORS_HUB_CHS; c++)
            if (!(mask & (1u << c)) && (x->hubUnit[c][0] || x->hubList[c][0])) {
                x->hubUnit[c][0] = 0;
                x->hubList[c][0] = 0;
                drop_ch(x, c);
                x->gen++;
            }
        x->hubMask = mask;
        x->uart = uart;
        x->mesh = uart && !strcmp(unit, "MESHTASTIC");
        x->baud = uart ? (uint32_t)(doc["baud"] | 0UL) : 0;
        x->rx = uart ? (int)(doc["rx"] | -1) : -1;
        x->tx = uart ? (int)(doc["tx"] | -1) : (int)(doc["pin"] | -1);
        x->sda = doc["sda"] | -1;
        x->scl = doc["scl"] | -1;
        return;
    }
    const char *chip = doc["s"] | "";
    if (!chip[0]) return;
    JsonObject o = doc.as<JsonObject>();
    if (!strcmp(chip, "uart")) {                /* a message sent from here: gone, or not */
        msg_answer(x, o);
        return;
    }
    if (!strcmp(chip, "unitv2")) {
        cam_take(x, o, now);
        return;
    }
    if (!strcmp(chip, "grove")) {               /* a command the C5 did not know, or could not do */
        strlcpy(x->setErr, o["err"] | "", sizeof x->setErr);
        x->setErrAt = now ? now : 1;
        x->gen++;
        return;
    }
    if (!strcmp(chip, "laserrx")) laser_take(x, o, now);   /* and its readings, below */
    if (!strcmp(chip, "synth")) synth_take(x, o, now);
    if (!strcmp(chip, "midi")) midi_take(x, o, now);
    if (!strcmp(chip, "asr")) {                 /* a voice command heard: its own record, the words whole */
        asr_take(x, o, now);
        return;
    }
    if (!strcmp(chip, "scales") && (!o["tare"].isNull() || !o["err"].isNull())) {   /* a tare's answer */
        x->tareAt = now ? now : 1;
        x->tareOk = (o["tare"] | 0) == 1;
        x->gen++;
        return;
    }
    int ch = o["ch"] | -1;
    if (ch < -1 || ch >= SENSORS_HUB_CHS) ch = -1;
    JsonVariant wu = o["warmup"];               /* warming up: no reading in this line, the seconds until one */
    if (gw_take(&x->warm[ch + 1], chip, wu.isNull() ? -1 : (int)(wu | 0), now)) x->gen++;
    if (!strcmp(chip, "mr60")) radar_take(x, o, now);
    for (auto &k : k_keys) {
        JsonVariant v = o[k.key];
        if (v.isNull()) continue;
        char val[24];
        float num = NAN;
        if (!k.fmt) snprintf(val, sizeof(val), "%s", v.as<const char *>() ? v.as<const char *>() : "");
        else if (!strcmp(k.key, "rgb")) snprintf(val, sizeof(val), k.fmt, v.as<const char *>() ? v.as<const char *>() : "");
        else if (!strcmp(k.key, "mm") && v.as<float>() < 0) snprintf(val, sizeof(val), "FAR");   /* nothing in range */
        else if (!k.fmt[0]) {                   /* yes / no */
            num = v.as<int>() ? 1.0f : 0.0f;
            snprintf(val, sizeof(val), "%s", num > 0 ? "YES" : "NO");
        } else {
            num = v.as<float>();
            if (!strcmp(k.key, "prog")) snprintf(val, sizeof(val), "%d %s", v.as<int>(), midi_prog_name(v.as<int>()));
            else if (!strcmp(k.key, "rev")) snprintf(val, sizeof(val), "%s", midi_reverb_name(v.as<int>()));
            else snprintf(val, sizeof(val), k.fmt, num);
        }
        put(x, k.key, val, num, chip, ch, now);
    }
}

void sensors_line(const char *text, int len)
{
    if (len <= 0) return;
    State *x = st();
    static const char k_stat[] = "{\"s\":\"thermal_stat\"";
    if (len > (int)sizeof k_stat - 1 && !memcmp(text, k_stat, sizeof k_stat - 1)) {   /* the C5's count: kept for `grove thermal` */
        if (x) {
            int n = len < (int)sizeof x->thC5 - 1 ? len : (int)sizeof x->thC5 - 1;
            memcpy(x->thC5, text, (size_t)n);
            x->thC5[n] = 0;
            uint32_t t = millis();
            x->thC5At = t ? t : 1;
        }
        return;
    }
    if (x) console(x, text, len);               /* for the app (Bluetooth) and the tools (USB) */
    auto from = [&](const char *chip) {         /* a line of that chip's */
        const int n = (int)strlen(chip);
        return len > 6 + n && !memcmp(text, "{\"s\":\"", 6) && !memcmp(text + 6, chip, (size_t)n) && text[6 + n] == '"';
    };
    uint32_t t = millis();
    uint32_t *logAt = !x ? nullptr : from("mr60") ? &x->radarLogAt : from("unitv2") ? &x->camLogAt
                      : from("synth") ? &x->synthLogAt : from("midi") ? &x->midiLogAt : nullptr;
    if (!logAt || !*logAt || t - *logAt >= CHATTY_LOG_MS) {
        if (logAt) *logAt = t ? t : 1;
        sdlog_sensor(text, len);                /* the card log (sensors.jsonl) */
    }
    if (x) take(x, text, len);
}

/* `grove thermal`'s window: closed after TH_WIN_MS, a new one begun. */
static void th_roll(State *x, uint32_t now)
{
    uint32_t lost = x->img ? x->img->lost : 0;
    if (x->thCur.from && now - x->thCur.from < TH_WIN_MS) return;
    uint32_t crc = shell_link_crc_errors();
    if (x->thCur.from) {
        x->thCur.lost = lost - x->thLost0;
        x->thCur.crc = crc - x->thCrc0;
        x->thCur.ms = now - x->thCur.from;
        x->thLast = x->thCur;
    }
    memset(&x->thCur, 0, sizeof x->thCur);
    x->thCur.from = now ? now : 1;
    x->thLost0 = lost;
    x->thCrc0 = crc;
}

void sensors_thermal(const uint8_t *b, int len)
{
    State *x = st();
    if (!x) return;
    if (!x->img) x->img = (thermal_asm_t *)heap_caps_calloc(1, sizeof(thermal_asm_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!x->imgLine) x->imgLine = (char *)heap_caps_malloc(THERMAL_LINE_MAX + 16, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!x->img || !x->imgLine) return;
    x->img->orient = thermal_opts()->orient;    /* the scene as seen behind the camera, or as picked (OPTIONS) */
    if (thermal_asm_put(x->img, b, len) != 1) return;
    x->imgUs = micros();
    uint32_t now = millis();
    if (x->img->h.chip == LINK_THERMAL_THERMAL2 && (!x->thSetAt || now - x->thSetAt >= TH_SET_MS)) sensors_thermal_opts();
    th_roll(x, now);
    ThWin &w = x->thCur;
    w.in++;
    if (x->thPrevAt && now - x->thPrevAt < IMAGE_MS) {   /* the stream going on (not back after a pause) */
        if (now - x->thPrevAt > w.maxGap) w.maxGap = now - x->thPrevAt;
        uint8_t d = (uint8_t)(x->img->h.seq - x->thPrevSeq);
        if (d > 1 && d < 128) w.gaps += d - 1u;
    }
    x->thPrevAt = now ? now : 1;
    x->thPrevSeq = x->img->h.seq;
    if (!x->imgAt || now - x->imgAt > IMAGE_MS) x->gen++;   /* a picture where there was none: the screen drawn
                                                                  whole; the next ones it takes by their n */
    x->imgAt = now ? now : 1;
    /* its readings, as any chip's, once a second: the screen's tiles, the card's log, MCP */
    if (!x->takeAt || now - x->takeAt >= TAKE_MS) {
        x->takeAt = now ? now : 1;
        char r[160];
        int n = thermal_json(&x->img->h, nullptr, r, sizeof r);
        if (n > 0) {
            sdlog_sensor(r, n);
            take(x, r, n);
        }
    }
    /* the app's line, the picture in it, in one write, at most every APP_MS: whole, or not at all while
     * the phone's link is backed up (its queue would cut the tail off; the next one comes soon) */
    if (x->appAt && now - x->appAt < APP_MS) return;
    char *l = x->imgLine;
    memcpy(l, "SENSOR ", 7);
    int m = thermal_json(&x->img->h, x->img->px, l + 7, THERMAL_LINE_MAX);
    if (m <= 0) return;
    l[7 + m] = '\n';
    size_t total = (size_t)m + 8;
    if (rb_pace_up(RBM_SRC_BLE) && !rb_pace_room(RBM_SRC_BLE, total)) {
        x->imgSkipped++;
        w.skipped++;
        return;
    }
    x->appAt = now ? now : 1;
    w.app++;
    Serial.write((const uint8_t *)l, total);
}

void sensors_thermal_drawn(uint32_t canvasUs, uint32_t pushUs, uint32_t ageUs)
{
    State *x = st();
    if (!x) return;
    th_roll(x, millis());
    ThWin &w = x->thCur;
    w.drawn++;
    w.drawUs += canvasUs;
    w.pushUs += pushUs;
    w.ageUs += ageUs;
    if (canvasUs > w.drawMax) w.drawMax = canvasUs;
    if (pushUs > w.pushMax) w.pushMax = pushUs;
    if (ageUs > w.ageMax) w.ageMax = ageUs;
    if (canvasUs + pushUs > SENSORS_TH_DRAW_BUDGET_US) w.over++;
    if (ageUs > SENSORS_TH_GLASS_BUDGET_US) w.late++;
}

void sensors_thermal_lit(void)
{
    State *x = st();
    if (!x) return;
    th_roll(x, millis());
    x->thCur.lit++;
}

bool sensors_image(sensors_image_t *out)
{
    State *x = st();
    if (!x || !x->img || !x->imgAt || millis() - x->imgAt > IMAGE_MS) return false;
    const link_thermal_t &h = x->img->h;
    if (!h.w || !h.h) return false;
    out->px = x->img->px;
    out->w = h.w;
    out->h = h.h;
    out->lo = h.lo;
    out->hi = h.hi;
    out->ctr = h.ctr;
    out->amb = h.amb;
    out->chip = h.chip;
    out->seq = h.seq;
    out->at = x->imgAt;
    out->atUs = x->imgUs;
    out->n = x->img->n;
    return true;
}

bool sensors_heard(void)
{
    State *x = st();
    return x && x->heardAt && millis() - x->heardAt < HEARD_MS;
}

const char *sensors_unit(void) { return st() ? s->unit : ""; }

uint32_t sensors_unit_age(void)
{
    State *x = st();
    return x && x->unitAt ? millis() - x->unitAt : 0xFFFFFFFFu;
}
const char *sensors_list(void) { return st() ? s->list : ""; }
int sensors_sda(void) { return st() ? s->sda : -1; }
int sensors_scl(void) { return st() ? s->scl : -1; }
bool sensors_uart(void) { return sensors_heard() && s->uart; }
bool sensors_mesh(void) { return sensors_uart() && s->mesh; }
uint32_t sensors_baud(void) { return st() ? s->baud : 0; }
int sensors_rx(void) { return st() ? s->rx : -1; }
int sensors_tx(void) { return st() ? s->tx : -1; }

bool sensors_hub(void) { return sensors_heard() && !s->uart && !strcmp(s->unit, "PAHUB"); }

const char *sensors_hub_unit(int ch)
{
    State *x = st();
    return x && ch >= 0 && ch < SENSORS_HUB_CHS ? x->hubUnit[ch] : "";
}

const char *sensors_hub_list(int ch)
{
    State *x = st();
    return x && ch >= 0 && ch < SENSORS_HUB_CHS ? x->hubList[ch] : "";
}

int sensors_msgs(const sensors_msg_t **out)
{
    State *x = st();
    *out = x ? x->msg : nullptr;
    if (!x) return 0;
    uint32_t now = millis();
    for (int i = 0; i < x->nmsg; i++) {         /* no answer for long: the C5 lost it (restarted, updated) */
        sensors_msg_t &m = x->msg[i];
        if (m.mine && m.state == SENSORS_MSG_GOING && now - m.at > GOING_MS) {
            m.state = SENSORS_MSG_NOT_SENT;
            x->gen++;
        }
    }
    return x->nmsg;
}

void sensors_ascii(const char *in, char *out, size_t n)
{
    if (!n) return;
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 1 < n; p++) {
        if (*p < 0x80) out[o++] = *p == '\t' ? ' ' : (char)*p;
        else if ((*p & 0xC0) != 0x80) out[o++] = '?';   /* a character's first byte: one '?' for all of it */
    }
    out[o] = 0;
}

int sensors_vals(const sensor_val_t **out)
{
    State *x = st();
    *out = x ? x->v : nullptr;
    return x ? x->nv : 0;
}

const sensor_val_t *sensors_val(const char *key, int ch)
{
    State *x = st();
    if (!x) return nullptr;
    for (int i = 0; i < x->nv; i++)
        if (x->v[i].ch == ch && !strcmp(x->v[i].key, key)) return &x->v[i];
    return nullptr;
}

int sensors_hist(const sensor_val_t *v, float *out, int max)
{
    if (!v || max <= 0) return 0;
    int k = v->nh < max ? v->nh : max;
    int start = (v->hh - k + SENSORS_HIST) % SENSORS_HIST;
    for (int i = 0; i < k; i++) out[i] = v->hist[(start + i) % SENSORS_HIST];
    return k;
}

bool sensors_radar_on(void) { return sensors_heard() && !strcmp(sensors_unit(), RADAR_UNIT); }

const sensors_radar_t *sensors_radar(void)
{
    static sensors_radar_t none;
    State *x = st();
    return x ? &x->radar : &none;
}

int sensors_warmup(int ch, const char **chip)
{
    if (chip) *chip = "";
    if (!st() || ch < -1 || ch >= SENSORS_HUB_CHS) return 0;
    const gw_warm_t *w = &s->warm[ch + 1];
    int left = gw_left(w, millis());
    if (left && chip) *chip = w->chip;
    return left;
}

uint32_t sensors_gen(void)
{
    State *x = st();
    return x ? x->gen + (sensors_heard() ? 0 : 0x80000000u) : 0;
}

/* ------------------------------------------------------------- the console */
/* A UnitV2 function by its name or its button label, any case ("Code Detector", "qr codes"). */
static const char *cam_fn(const String &want)
{
    for (int i = 0; i < UV2_NFNS; i++)
        if (want.equalsIgnoreCase(k_uv2_fns[i].fn) || want.equalsIgnoreCase(k_uv2_fns[i].label)) return k_uv2_fns[i].fn;
    return nullptr;
}

/* grove: what is on the port. grove send <text>: a message to its serial unit (a Meshtastic node
 * sends it to its mesh). grove cam [function]: the UnitV2's functions, or one started. grove tare:
 * the weight unit zeroed. grove thermal: a thermal camera's frames over the last 10 s, in, on the
 * screen and to the phone, and the C5's own count of its reads (its thermal_stat line). */
bool sensors_console(const String &verb, const String &rest)
{
    if (verb != "grove") return false;
    State *x = st();
    if (rest == "send" || rest.startsWith("send ")) {
        String t = rest.substring(4);
        t.trim();
        if (!t.length()) {
            Serial.println("ERR usage: grove send <text>");
            return true;
        }
        if ((int)t.length() > SENSORS_SEND_MAX) {
            Serial.printf("ERR grove send: %d bytes, %d at most\n", (int)t.length(), SENSORS_SEND_MAX);
            return true;
        }
        const char *why = sensors_send(t.c_str(), (int)t.length());
        if (why) Serial.printf("ERR grove send: %s\n", why);
        else Serial.printf("OK grove send %d bytes\n", (int)t.length());
        return true;
    }
    if (rest == "cam" || rest.startsWith("cam ")) {
        String f = rest.substring(3);
        f.trim();
        if (!f.length()) {
            String all;
            for (int i = 0; i < UV2_NFNS; i++) {
                if (i) all += ", ";
                all += k_uv2_fns[i].label;
            }
            const sensors_cam_t *c = sensors_cam();
            Serial.printf("OK grove cam: %s%s; functions: %s\n", sensors_cam_on() ? "running " : "no UnitV2 heard",
                          sensors_cam_on() ? (c->fn[0] ? c->fn : "nothing yet") : "", all.c_str());
            return true;
        }
        const char *fn = cam_fn(f);
        if (!fn) {
            Serial.println("ERR grove cam: unknown function (grove cam lists them)");
            return true;
        }
        const char *why = sensors_cam_run(fn);
        if (why) Serial.printf("ERR grove cam: %s\n", why);
        else Serial.printf("OK grove cam %s\n", fn);
        return true;
    }
    if (rest == "tare") {
        const char *why = sensors_tare();
        if (why) Serial.printf("ERR grove tare: %s\n", why);
        else Serial.println("OK grove tare (the weight unit answers SENSOR {\"s\":\"scales\",\"tare\":1})");
        return true;
    }
    if (rest == "mode" || rest.startsWith("mode ")) {
        String m = rest.substring(4);
        m.trim();
        int k = -1;
        for (int i = 0; i < SENSORS_PORT_MODES; i++)
            if (m == k_modes[i]) k = i;
        if (m.length() && k < 0) {
            Serial.println("ERR usage: grove mode [auto|laser-rx|laser-tx|synth|midi|key]");
            return true;
        }
        if (k >= 0) sensors_set_port_mode(k);
        Serial.printf("OK grove mode %s\n", k_modes[sensors_port_mode()]);
        return true;
    }
    if (rest.startsWith("set ")) {
        String c = rest.substring(4);
        c.trim();
        const char *why = c.length() ? sensors_set(c.c_str()) : "usage: grove set <relay|dac|servo|roller|laser|synth> ...";
        if (why) Serial.printf("ERR grove set: %s\n", why);
        else Serial.printf("OK grove set %s (the unit answers with a SENSOR line)\n", c.c_str());
        return true;
    }
    if (rest == "thermal") {
        uint32_t now = millis();
        if (x) th_roll(x, now);
        char c5[LINK_PAYLOAD_MAX + 40];
        if (x && x->thC5At) snprintf(c5, sizeof c5, "C5 %lu s ago %s", (unsigned long)((now - x->thC5At) / 1000), x->thC5);
        else snprintf(c5, sizeof c5, "C5 none heard");
        const ThWin *w = x ? &x->thLast : nullptr;
        if (!w || !w->ms) {
            unsigned long left = x ? (unsigned long)((TH_WIN_MS - (now - x->thCur.from) + 999) / 1000) : 10;
            Serial.printf("OK grove thermal: counting, ask again in %lu s; %s\n", left, c5);
            return true;
        }
        float sec = w->ms / 1000.0f;
        static const char *const k_lights[TH_LIGHTS_N] = { "THEME", "CROSS", "HOTTEST" };
        const uint8_t lm = thermal_opts()->lights;
        Serial.printf("OK grove thermal: over %.1f s: in %.1f/s, gaps %lu, lost %lu, longest wait %lu ms, link CRC errors %lu; "
                      "drawn %.1f/s, canvas %.1f ms (max %.1f), push %.1f ms (max %.1f), in to on the glass %.1f ms (max %.1f), "
                      "over the draw budget (%lu ms) %lu, late (over %lu ms) %lu; lights %s, %.1f new a second; "
                      "app %.1f/s, skipped %lu; %s\n",
                      sec, w->in / sec, (unsigned long)w->gaps, (unsigned long)w->lost, (unsigned long)w->maxGap,
                      (unsigned long)w->crc, w->drawn / sec, w->drawn ? w->drawUs / 1000.0f / w->drawn : 0.0f,
                      w->drawMax / 1000.0f, w->drawn ? w->pushUs / 1000.0f / w->drawn : 0.0f, w->pushMax / 1000.0f,
                      w->drawn ? w->ageUs / 1000.0f / w->drawn : 0.0f, w->ageMax / 1000.0f,
                      (unsigned long)(SENSORS_TH_DRAW_BUDGET_US / 1000), (unsigned long)w->over,
                      (unsigned long)(SENSORS_TH_GLASS_BUDGET_US / 1000), (unsigned long)w->late,
                      lm < TH_LIGHTS_N ? k_lights[lm] : "?", w->lit / sec, w->app / sec, (unsigned long)w->skipped, c5);
        /* the loop's own passes over its last whole window (loop_prof.h): how often the screen gets a turn, and
         * the steps that take its time (a mode's delay, a wait) */
        if (const loop_prof_t *p = loop_prof_last()) {
            int top[4];
            int n = loop_prof_top(p, top, 4);
            int m = blue_mode_running();
            char steps[200];
            int k = 0;
            steps[0] = 0;
            for (int i = 0; i < n && k < (int)sizeof steps; i++) {
                const loop_prof_step_t &st = p->step[top[i]];
                k += snprintf(steps + k, sizeof steps - k, "%s%s %.0f%% (max %.1f ms)", i ? ", " : "", st.what,
                              p->ms ? st.us / 10.0f / p->ms : 0.0f, st.max / 1000.0f);
            }
            Serial.printf("OK grove thermal loop: over %.1f s: %.1f passes a second, %.1f ms each (max %.1f); most of "
                          "the time: %s; mode %s\n",
                          p->ms / 1000.0f, p->ms ? p->passes * 1000.0f / p->ms : 0.0f,
                          p->passes ? p->passUs / 1000.0f / p->passes : 0.0f, p->passMax / 1000.0f, steps,
                          m >= 0 ? blue_mode_id(m) : "none");
        }
        return true;
    }
    if (rest.length()) {
        Serial.println("ERR usage: grove, grove send <text>, grove cam [function], grove tare, grove set <command>, grove mode [mode], grove thermal");
        return true;
    }
    if (!x || !sensors_heard()) Serial.println("OK grove: not heard from the C5 lately (it reads the port while it scans)");
    else if (sensors_midi_on()) {
        const sensors_midi_t &m = x->midi;
        char in[64] = "", set[96] = "nothing set yet";
        if (sensors_midi_in())
            snprintf(in, sizeof in, ", its MIDI IN on GPIO%d, %lu messages in%s", x->rx, (unsigned long)m.n,
                     sensors_midi_here() ? "" : ", not plugged in");
        if (m.setAt)
            snprintf(set, sizeof set, "instrument %d %s, volume %d %%, reverb %s%s", m.prog, midi_prog_name(m.prog), m.vol,
                     midi_reverb_name(m.rev), m.thru < 0 ? "" : m.thru ? ", thru on" : ", thru off");
        Serial.printf("OK grove: %s, its synthesizer on GPIO%d%s: %s\n", x->unit, x->tx, in, set);
    } else if (x->uart)
        Serial.printf("OK grove: serial unit %s, its TX on GPIO%d, its RX on GPIO%d, %lu baud, %d messages\n", x->unit, x->rx,
                      x->tx, (unsigned long)x->baud, x->nmsg);
    else if (!x->unit[0]) Serial.println("OK grove: nothing on the port");
    else if (sensors_hub()) {
        String chs;
        for (int c = 0; c < SENSORS_HUB_CHS; c++) {
            if (!x->hubUnit[c][0]) continue;
            if (chs.length()) chs += ", ";
            chs += String(c) + " " + x->hubUnit[c] + " (" + x->hubList[c] + ")";
            if (int w = sensors_warmup(c, nullptr)) chs += String(" warming up, a reading in ") + w + " s";
        }
        Serial.printf("OK grove: PaHub (%s), SDA GPIO%d, SCL GPIO%d, channels: %s, %d readings\n", x->list, x->sda, x->scl,
                      chs.length() ? chs.c_str() : "nothing on them", x->nv);
    } else {
        char wt[40] = "";
        if (int w = sensors_warmup(-1, nullptr)) snprintf(wt, sizeof wt, ", warming up, a reading in %d s", w);
        Serial.printf("OK grove: %s (%s), SDA GPIO%d, SCL GPIO%d, %d readings%s\n", x->unit, x->list, x->sda, x->scl, x->nv,
                      wt);
    }
    return true;
}
