// test/host/back_walk: stand-ins for what the Grove port's units say (SENSORS: a unit, its readings, a
// thermal frame, a PaHub, a radar, a UnitV2, a serial unit) and the mesh's radars (PRESENCE), set with the
// d_* calls (world.cpp). Out of a world every one reads as nothing heard, nothing plugged in.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "sense_store.h"
#include "sensors.h"
#include "shell.h"

/* ---------------------------------------------------------------- the Grove port */
static bool g_heard, g_hub, g_uart, g_mesh, g_camOn, g_radarOn, g_haveImg, g_tareOk;
static char g_unit[24], g_list[96], g_hubUnit[SENSORS_HUB_CHS][16], g_hubList[SENSORS_HUB_CHS][32];
static uint32_t g_gen = 1, g_unitAt, g_tareAt;
static sensor_val_t g_vals[48];
static int g_nvals;
static int g_warm[SENSORS_HUB_CHS + 1];          /* [0] the port's own, [1 + ch] a PaHub channel's */
static sensors_image_t g_img;
static uint8_t g_imgPx[32 * 24];
static sensors_cam_t g_cam;
static sensors_msg_t g_msgs[SENSORS_MSGS];
static int g_nmsgs;
static sensors_radar_t g_radar;
static sensors_midi_t g_midi;
static bool g_midiOn, g_midiAway;
static int g_portMode = SENSORS_PORT_AUTO;
std::vector<std::string> g_grove_cmds;           /* what the screens sent the units (sensors_set), and the port's modes picked */

void d_sensors_reset(void)
{
    g_heard = g_hub = g_uart = g_mesh = g_camOn = g_radarOn = g_haveImg = g_tareOk = false;
    g_unit[0] = g_list[0] = 0;
    memset(g_hubUnit, 0, sizeof g_hubUnit);
    memset(g_hubList, 0, sizeof g_hubList);
    memset(g_vals, 0, sizeof g_vals);
    g_nvals = 0;
    memset(g_warm, 0, sizeof g_warm);
    memset(&g_cam, 0, sizeof g_cam);
    memset(g_msgs, 0, sizeof g_msgs);
    g_nmsgs = 0;
    memset(&g_radar, 0, sizeof g_radar);
    memset(&g_midi, 0, sizeof g_midi);
    g_midiOn = g_midiAway = false;
    g_portMode = SENSORS_PORT_AUTO;
    g_tareAt = 0;
    g_unitAt = millis();
    ++g_gen;
}

void d_sensors_bump(void) { ++g_gen; }

/* The port heard, with unit on it (its chips list). */
void d_sensors_unit(const char *unit, const char *list)
{
    g_heard = true;
    strlcpy(g_unit, unit, sizeof g_unit);
    strlcpy(g_list, list ? list : "", sizeof g_list);
    g_unitAt = millis() - 60000;                  /* long enough ago: its chips no longer READING */
    ++g_gen;
}

void d_sensors_heard(bool heard)
{
    g_heard = heard;
    ++g_gen;
}

void d_sensors_unit_new(void) { g_unitAt = millis(); }   /* just plugged in: its chips READING */

/* A reading: its key, text, number (NAN text), channel; its history a gentle wave around num (amp). */
void d_sensors_val(const char *key, const char *val, float num, int ch, float amp)
{
    if (g_nvals >= 48) return;
    sensor_val_t *v = &g_vals[g_nvals++];
    memset(v, 0, sizeof *v);
    strlcpy(v->key, key, sizeof v->key);
    strlcpy(v->val, val, sizeof v->val);
    strlcpy(v->chip, "chip", sizeof v->chip);
    v->ch = (int8_t)ch;
    v->num = num;
    v->at = millis() - 200;
    v->lo = v->hi = NAN;
    if (!isnan(num)) {
        v->lo = num;
        v->hi = num;
        for (int i = 0; i < SENSORS_HIST; i++) {
            float x = num + amp * sinf((float)i * 0.31f) + amp * 0.4f * sinf((float)i * 1.7f) - amp * (float)(SENSORS_HIST - 1 - i) / SENSORS_HIST;
            if (i == SENSORS_HIST - 1) x = num;
            v->hist[i] = x;
            if (x < v->lo) v->lo = x;
            if (x > v->hi) v->hi = x;
        }
        v->nh = SENSORS_HIST;
        v->hh = 0;
    }
    ++g_gen;
}

/* A yes / no reading (TMOS PIR): its history on and off, yes now or not, when it last was. */
void d_sensors_yesno(const char *key, bool yes, uint32_t onAgoMs, int ch)
{
    if (g_nvals >= 48) return;
    sensor_val_t *v = &g_vals[g_nvals++];
    memset(v, 0, sizeof *v);
    strlcpy(v->key, key, sizeof v->key);
    strlcpy(v->val, yes ? "YES" : "NO", sizeof v->val);
    v->ch = (int8_t)ch;
    v->num = yes ? 1.0f : 0.0f;
    v->lo = 0;
    v->hi = 1;
    v->at = millis() - 200;
    v->onAt = onAgoMs ? millis() - onAgoMs : 0;
    for (int i = 0; i < SENSORS_HIST; i++) v->hist[i] = ((i / 5) % 3 == 0 || (yes && i > SENSORS_HIST - 4)) ? 1.0f : 0.0f;
    v->nh = SENSORS_HIST;
    v->hh = 0;
    ++g_gen;
}

void d_sensors_warm(int ch, int secs)
{
    g_warm[ch + 1] = secs;
    ++g_gen;
}

void d_sensors_hub(int ch, const char *unit, const char *list)
{
    g_hub = true;
    strlcpy(g_hubUnit[ch], unit, sizeof g_hubUnit[ch]);
    strlcpy(g_hubList[ch], list, sizeof g_hubList[ch]);
    ++g_gen;
}

/* A thermal frame: a warm figure on a cool room. */
void d_sensors_thermal(bool have, int w, int h)
{
    g_haveImg = have;
    memset(&g_img, 0, sizeof g_img);
    g_img.w = w;
    g_img.h = h;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float dx = (x - w * 0.55f) / (w * 0.16f), dy = (y - h * 0.45f) / (h * 0.32f);
            float hot = expf(-(dx * dx + dy * dy));
            float cup = expf(-(((x - w * 0.2f) * (x - w * 0.2f)) + ((y - h * 0.75f) * (y - h * 0.75f))) / 4.0f);
            float v = 30.0f + 25.0f * (float)y / h + 190.0f * hot + 120.0f * cup;
            g_imgPx[y * w + x] = (uint8_t)(v > 255 ? 255 : v);
        }
    g_imgPx[3 * w + 2] = 0;
    g_img.px = g_imgPx;
    g_img.lo = 2145;
    g_img.hi = 3480;
    g_img.ctr = 2910;
    g_img.amb = 2430;
    g_img.at = millis();
    ++g_gen;
}

void d_sensors_tared(bool ok, uint32_t agoMs)
{
    g_tareOk = ok;
    g_tareAt = millis() - agoMs;
    ++g_gen;
}

/* A serial unit: mesh (it has sent Meshtastic lines) or not. */
void d_sensors_uart(bool mesh)
{
    g_uart = true;
    g_mesh = mesh;
    ++g_gen;
}

void d_sensors_msg(const char *from, const char *text, bool mine, int state, uint32_t agoMs)
{
    if (g_nmsgs >= SENSORS_MSGS) return;
    sensors_msg_t *m = &g_msgs[g_nmsgs++];
    memset(m, 0, sizeof *m);
    strlcpy(m->from, from ? from : "", sizeof m->from);
    strlcpy(m->text, text, sizeof m->text);
    m->mine = mine;
    m->state = (uint8_t)state;
    m->at = millis() - agoMs;
    m->id = (uint8_t)g_nmsgs;
    ++g_gen;
}

sensors_cam_t *d_sensors_cam(bool on)
{
    g_camOn = on;
    g_uart = on || g_uart;
    ++g_gen;
    return &g_cam;
}

/* M5Stack's Unit Synth, or its Unit MIDI (in): away, the MIDI unit picked by hand with nothing plugged in. What is
 * set on it and played into it is the caller's to fill. */
sensors_midi_t *d_sensors_midi(bool in, bool away)
{
    d_sensors_unit(in ? "MIDI" : "SYNTH", in ? "" : "synth");
    g_midiOn = true;
    g_midiAway = away;
    g_uart = in;
    g_midi.setAt = millis();
    g_midi.prog = 1;
    g_midi.vol = 60;
    g_midi.thru = in ? 1 : -1;
    ++g_gen;
    return &g_midi;
}

void d_sensors_port_mode(int m) { g_portMode = m; }

sensors_radar_t *d_sensors_radar(bool on)
{
    g_radarOn = on;
    ++g_gen;
    return &g_radar;
}

bool sensors_heard(void) { return g_heard; }
const char *sensors_unit(void) { return g_unit; }
uint32_t sensors_unit_age(void) { return millis() - g_unitAt; }
const char *sensors_list(void) { return g_list; }
int sensors_sda(void) { return 8; }
int sensors_scl(void) { return 9; }
int sensors_vals(const sensor_val_t **out)
{
    *out = g_vals;
    return g_nvals;
}
const sensor_val_t *sensors_val(const char *key, int ch)
{
    for (int i = 0; i < g_nvals; i++)
        if (g_vals[i].ch == ch && !strcmp(g_vals[i].key, key)) return &g_vals[i];
    return NULL;
}
int sensors_hist(const sensor_val_t *v, float *out, int max)
{
    if (!v) return 0;
    int n = v->nh < max ? v->nh : max;
    for (int i = 0; i < n; i++) out[i] = v->hist[(v->hh + SENSORS_HIST - n + i) % SENSORS_HIST];
    return n;
}
const char *sensors_label(const char *key)
{
    static const struct { const char *k, *l; } t[] = {
        { "t", "TEMP" },   { "h", "HUMIDITY" }, { "p", "PRESSURE" }, { "co2", "CO2" }, { "eco2", "ECO2" },  { "tvoc", "TVOC" },
        { "lux", "LIGHT" }, { "obj", "OBJECT" }, { "amb", "AMBIENT" }, { "hdg", "HEADING" }, { "v", "VOLTS" }, { "i", "CURRENT" },
        { "adc", "ADC" },  { "gas", "GAS" },     { "uv", "UV INDEX" }, { "alt", "ALTITUDE" }, { "pm25", "PM2.5" }, { "pm10", "PM10" },
    };
    for (auto &e : t)
        if (!strcmp(e.k, key)) return e.l;
    return key;
}
uint32_t sensors_gen(void) { return g_gen; }
int sensors_warmup(int ch, const char **chip)
{
    if (chip) *chip = "sgp30";
    return ch >= -1 && ch < SENSORS_HUB_CHS ? g_warm[ch + 1] : 0;
}
bool sensors_hub(void) { return g_hub; }
const char *sensors_hub_unit(int ch) { return ch >= 0 && ch < SENSORS_HUB_CHS ? g_hubUnit[ch] : ""; }
const char *sensors_hub_list(int ch) { return ch >= 0 && ch < SENSORS_HUB_CHS ? g_hubList[ch] : ""; }
bool sensors_image(sensors_image_t *out)
{
    if (!g_haveImg) return false;
    *out = g_img;
    return true;
}
bool sensors_cam_on(void) { return g_camOn; }
const sensors_cam_t *sensors_cam(void) { return &g_cam; }
const char *sensors_cam_run(const char *fn)
{
    strlcpy(g_cam.want, fn, sizeof g_cam.want);
    g_cam.wantAt = millis();
    ++g_gen;
    return NULL;
}
const char *sensors_tare(void) { return NULL; }
bool sensors_tared(uint32_t *at)
{
    *at = g_tareAt;
    return g_tareOk;
}
bool sensors_uart(void) { return g_uart; }
bool sensors_midi_on(void) { return g_heard && g_midiOn; }
bool sensors_midi_in(void) { return g_heard && g_midiOn && g_uart; }
bool sensors_midi_here(void) { return g_heard && g_midiOn && !g_midiAway; }
const sensors_midi_t *sensors_midi(void) { return &g_midi; }
bool sensors_serial_reads(void) { return sensors_midi_in(); }
const char *sensors_set(const char *cmd)
{
    g_grove_cmds.push_back(cmd);
    return NULL;
}
static const char *const k_modes[SENSORS_PORT_MODES] = { "auto", "laser-rx", "laser-tx", "synth", "midi", "key" };
int sensors_port_mode(void) { return g_portMode; }
const char *sensors_port_mode_name(int m) { return m >= 0 && m < SENSORS_PORT_MODES ? k_modes[m] : "auto"; }
void sensors_set_port_mode(int m)
{
    g_portMode = m;
    g_grove_cmds.push_back(std::string("mode ") + sensors_port_mode_name(m));
    ++g_gen;
}
bool sensors_mesh(void) { return g_mesh; }
uint32_t sensors_baud(void) { return 115200; }
int sensors_rx(void) { return 8; }
int sensors_tx(void) { return 9; }
int sensors_msgs(const sensors_msg_t **out)
{
    *out = g_msgs;
    return g_nmsgs;
}
const char *sensors_send(const char *text, int len)
{
    (void)len;
    d_sensors_msg("", text, true, SENSORS_MSG_GOING, 0);
    return NULL;
}
void sensors_ascii(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 1 < n; ++p) {
        if (*p < 0x80) out[o++] = (char)*p;
        else if ((*p & 0xC0) != 0x80) out[o++] = '?';
    }
    if (n) out[o] = 0;
}
bool sensors_radar_on(void) { return g_radarOn; }
const sensors_radar_t *sensors_radar(void) { return &g_radar; }

/* ---------------------------------------------------------------- the mesh's radars (PRESENCE) */
static sense_rec_t g_recs[SENSE_STORE_MAX];
static int g_nrecs;
static uint32_t g_sgen = 1;

void d_presence_reset(void)
{
    memset(g_recs, 0, sizeof g_recs);
    g_nrecs = 0;
    ++g_sgen;
}

void d_presence_bump(void) { ++g_sgen; }

/* A radar, heard agoMs ago, someone there (pres 1) or not (0); its readings NAN when not said. */
sense_rec_t *d_presence_add(uint8_t a, uint8_t b, uint8_t c, int pres, uint32_t agoMs)
{
    if (g_nrecs >= SENSE_STORE_MAX) return NULL;
    sense_rec_t *r = &g_recs[g_nrecs++];
    memset(r, 0, sizeof *r);
    r->id[0] = a;
    r->id[1] = b;
    r->id[2] = c;
    strlcpy(r->kind, "radar", sizeof r->kind);
    uint32_t now = millis();
    r->heard_ms = now - agoMs;
    r->seq = 7;
    r->pres = (int8_t)pres;
    r->since_ms = now - agoMs - 95000;
    r->seen_ms = pres == 1 ? now - agoMs : now - 600000;
    r->hr = r->br = r->dist = NAN;
    r->n = -1;
    r->lux = -1;
    r->fov = 120;
    r->rng = 6;
    r->vr = 1.5f;
    ++g_sgen;
    return r;
}

int sense_store_count(void) { return g_nrecs; }
const sense_rec_t *sense_store_at(int i) { return i >= 0 && i < g_nrecs ? &g_recs[i] : NULL; }
uint32_t sense_store_gen(void) { return g_sgen; }
int sense_store_live(const sense_rec_t *r, uint32_t now) { return r && now - r->heard_ms <= SENSE_LIVE_MS; }
/* its people current: someone there and placed (the arrays' dots, the cones' people) */
int sense_store_people(const sense_rec_t *r, uint32_t now) { return r && r->pres == 1 && r->ntg > 0 && now - r->heard_ms <= SENSE_PEOPLE_MS; }
