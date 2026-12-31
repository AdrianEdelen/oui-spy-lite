// test/host/back_walk: the worlds, what the screens are fed for a start (the fake_*.cpp knobs). A screen
// that only shows with data (a unit on the Grove port, a radar heard, a session running, the fleet's
// detections and drones) is only walked in a world that has it.
//   "fleet"    every start of the walk again, with detections, drones, nodes, a wardrive, frames
//   the others one app each, in the state named
#include "shell.h"
#include "apps.h"
#include "freedriver.h"
#include "sensors.h"
#include "sense_store.h"
#include "radar_array_core.h"
#include "skey_link.h"
#include "sdr_link.h"
#include "mic.h"
#include "talk_core.h"
#include "sd_fmt_core.h"
#include <cmath>
#include <cstring>

/* fake_grove.cpp */
void d_sensors_unit(const char *unit, const char *list);
void d_sensors_heard(bool heard);
void d_sensors_val(const char *key, const char *val, float num, int ch, float amp);
void d_sensors_hub(int ch, const char *unit, const char *list);
void d_sensors_thermal(bool have, int w, int h);
void d_sensors_tared(bool ok, uint32_t agoMs);
void d_sensors_uart(bool mesh);
void d_sensors_msg(const char *from, const char *text, bool mine, int state, uint32_t agoMs);
sensors_cam_t *d_sensors_cam(bool on);
sensors_radar_t *d_sensors_radar(bool on);
sensors_midi_t *d_sensors_midi(bool in, bool away);
void d_sensors_port_mode(int m);
sense_rec_t *d_presence_add(uint8_t a, uint8_t b, uint8_t c, int pres, uint32_t agoMs);
/* fake_blue.cpp */
extern bool b_on, b_fox, b_trk, b_tiles_none;
extern int b_near;
/* fake_fleet.cpp */
void e_wardrive(bool on, int n);
void e_dets(int n, uint8_t kind);
void e_drones(int n);
void e_nodes(int n);
void e_frames(int n, int capState);
/* fake_radio.cpp */
void c_fpv_info(int ch, bool video);
extern int c_sdr_phase, c_sdr_src, c_mic_state, c_talk_state;
extern unsigned c_sdr_mhz;
extern uint8_t c_sdr_rate;
extern bool c_sdr_watch;
/* fake_misc.cpp */
extern skl_status_t g_skl;
/* fake_card.cpp */
void card_set(bool in, int on, uint64_t bytes, bool mounted);
/* fake_freedriver.cpp */
void d_freedriver(int n);
void d_freedriver_old(void);
void d_freedriver_live(int at, int net, int tries);

static void radar_fill(sensors_radar_t *r, bool someone)
{
    memset(r, 0, sizeof *r);
    r->at = millis();
    strcpy(r->id, "198D1C");
    r->pres = someone ? 1 : 0;
    r->dist = someone ? 1.84f : NAN;
    r->hr = someone ? 72 : NAN;
    r->br = someone ? 14 : NAN;
    r->n = someone ? 2 : 0;
    r->lux = 38;
    r->ntg = someone ? 2 : 0;
    r->tg[0][0] = -0.9f, r->tg[0][1] = 2.4f, r->tg[0][2] = 0.05f;
    r->tg[1][0] = 1.1f, r->tg[1][1] = 3.9f, r->tg[1][2] = 0.0f;
    r->rng = 6.0f;
}

static void radar_rec(sense_rec_t *r, bool someone)
{
    if (!r) return;
    r->pres = someone ? 1 : 0;
    r->hr = someone ? 71 : NAN;
    r->br = someone ? 15 : NAN;
    r->dist = someone ? 2.1f : NAN;
    r->n = someone ? 2 : 0;
    r->lux = 120;
    r->ntg = someone ? 2 : 0;
    r->tg[0][0] = -0.8f, r->tg[0][1] = 2.2f;
    r->tg[1][0] = 1.0f, r->tg[1][1] = 3.6f;
}

static void skey(uint8_t phase, bool give)
{
    memset(&g_skl, 0, sizeof g_skl);
    g_skl.give = give;
    g_skl.phase = phase;
    g_skl.hears = true;
    g_skl.channel = 4;
    g_skl.leftS = 45;
    strcpy(g_skl.fp, "1A2B3C4D");
    g_skl.seq = 1;
}

/* The worlds: a name, the app it is for (-1: every start of the walk again), what it sets up. */
typedef struct {
    const char *name;
    int app;
    void (*set)(void);
} world_t;
static const world_t k_worlds[] = {
    { "fleet", -1, [] {
         b_on = b_fox = b_trk = true;
         b_near = 7;
         e_dets(8, 0);
         e_drones(3);
         e_nodes(4);
         e_wardrive(true, 15);
         e_frames(10, 1);
     } },
    { "card not fat32", APP_IDX_dash, [] {
         b_on = b_tiles_none = true;                /* the MAP says so, with FORMAT CARD on it */
         card_set(true, SF_ON_EXFAT, 63864569856ull, false);
     } },
    { "sensors thermal", APP_IDX_sensors, [] {
         d_sensors_unit("THERMAL", "mlx90640@33");
         d_sensors_val("amb", "24.3 C", 24.3f, -1, 0.2f);
         d_sensors_thermal(true, 32, 24);
     } },
    { "sensors thermal 8x8", APP_IDX_sensors, [] {
         d_sensors_unit("THERMAL2", "amg8833@69");
         d_sensors_thermal(true, 8, 8);
     } },
    { "sensors radar", APP_IDX_sensors, [] {
         d_sensors_unit("MR60BHA2", "mr60@ae");
         radar_fill(d_sensors_radar(true), true);
     } },
    { "sensors hub", APP_IDX_sensors, [] {
         d_sensors_unit("PAHUB", "pca9548@70");
         d_sensors_hub(0, "ENV", "sht30@44,qmp6988@70");
         d_sensors_hub(2, "CO2", "scd40@62");
         d_sensors_val("t", "21.4 C", 21.4f, 0, 0.3f);
         d_sensors_val("h", "41 %", 41, 0, 1);
         d_sensors_val("co2", "612 PPM", 612, 2, 20);
     } },
    { "sensors unitv2", APP_IDX_sensors, [] {
         d_sensors_unit("UNITV2", "");
         d_sensors_cam(true);
     } },
    { "sensors serial", APP_IDX_sensors, [] {
         d_sensors_unit("SERIAL", "");
         d_sensors_uart(false);
     } },
    { "sensors meshtastic", APP_IDX_sensors, [] {
         d_sensors_unit("MESHTASTIC", "");
         d_sensors_uart(true);
         d_sensors_msg("RIDGE", "on the way", false, 0, 20000);
     } },
    { "sensors tof", APP_IDX_sensors, [] {
         d_sensors_unit("TOF", "vl53l0x@29");
         d_sensors_val("d", "812 MM", 812, -1, 30);
     } },
    { "sensors weight", APP_IDX_sensors, [] {
         d_sensors_unit("WEIGHT", "hx711@26");
         d_sensors_val("w", "1.24 KG", 1.24f, -1, 0.05f);
         d_sensors_tared(true, 5000);
     } },
    { "sensors co2", APP_IDX_sensors, [] {
         d_sensors_unit("CO2", "scd40@62");
         d_sensors_val("co2", "612 PPM", 612, -1, 20);
         d_sensors_val("t", "21 C", 21, -1, 0.2f);
     } },
    { "sensors empty port", APP_IDX_sensors, [] {
         d_sensors_heard(true);
     } },
    { "sensors synth", APP_IDX_sensors, [] {
         d_sensors_midi(false, false);
     } },
    { "sensors midi", APP_IDX_sensors, [] {
         sensors_midi_t *m = d_sensors_midi(true, false);
         m->inAt = millis();
         m->n = 214;
         m->ch = 1;
         strcpy(m->msg, "G4 ON 96");
         m->nkeys = 3;
         m->keys[0] = 60, m->keys[1] = 64, m->keys[2] = 67;
         m->bpm = 120;
     } },
    { "sensors midi by hand", APP_IDX_sensors, [] {
         d_sensors_midi(true, true);
         d_sensors_port_mode(SENSORS_PORT_MIDI);
     } },
    { "presence one", APP_IDX_presence, [] {
         radar_rec(d_presence_add(0x19, 0x8D, 0x1C, 1, 1500), true);
     } },
    { "presence three", APP_IDX_presence, [] {
         radar_rec(d_presence_add(0x19, 0x8D, 0x1C, 1, 1500), true);
         radar_rec(d_presence_add(0x3A, 0x07, 0xF2, 0, 4000), false);
         radar_rec(d_presence_add(0x77, 0xE0, 0xA5, 1, 900), true);
     } },
    { "presence arrays", APP_IDX_presence, [] {
         /* two arrays of the user's three radars: one person both front radars place (one dot), one only the
          * back one; the third array's radar never heard */
         sense_rec_t *a = d_presence_add(0x6B, 0xF5, 0x00, 1, 400), *b = d_presence_add(0x77, 0x09, 0x04, 1, 600),
                     *c = d_presence_add(0x6B, 0xBC, 0x88, 1, 800);
         radar_rec(a, true);
         radar_rec(b, true);
         radar_rec(c, true);
         a->ntg = 1, a->tg[0][0] = 0.8f, a->tg[0][1] = 2.2f;
         b->ntg = 1, b->tg[0][0] = -2.2f, b->tg[0][1] = 0.82f;   /* facing 90: the same person */
         c->ntg = 1, c->tg[0][0] = 0.3f, c->tg[0][1] = 3.1f;
         ra_array_t x;
         if (ra_parse("6BF500:0,770904:90,6BBC88:180 Back porch mount", &x)) ra_set(0, &x);
         if (ra_parse("6BF500:0,ABCDEF:120,123456:240 Shed", &x)) ra_set(1, &x);
     } },
    { "skey giving", APP_IDX_skey, [] {
         skey(SKL_G_BEEP, true);
     } },
    { "skey asking", APP_IDX_skey, [] {
         skey(SKL_T_ASK, false);
     } },
    { "skey listening", APP_IDX_skey, [] {
         skey(SKL_T_LISTEN, false);
     } },
    { "skey done", APP_IDX_skey, [] {
         skey(SKL_DONE, true);
     } },
    { "sdr watching", APP_IDX_sdr, [] {
         c_sdr_watch = true;
     } },
    { "sdr no image", APP_IDX_sdr, [] {
         c_sdr_phase = SDRP_NOIMAGE;
     } },
    { "sdr on usb", APP_IDX_sdr, [] {
         c_sdr_phase = SDRP_USB;
     } },
    { "sdr pluto", APP_IDX_sdr, [] {
         c_sdr_src = SDR_SRC_PLUTO;
         c_sdr_mhz = 5780;
     } },
    { "sdr no pluto", APP_IDX_sdr, [] {
         c_sdr_src = SDR_SRC_PLUTO;
         c_sdr_phase = SDRP_PLUG;
     } },
    { "talk hearing", APP_IDX_talk, [] {
         c_talk_state = TALK_RX;
     } },
    { "talk talking", APP_IDX_talk, [] {
         c_talk_state = TALK_TX;
     } },
    { "fpv tuned", APP_IDX_video, [] {
         c_fpv_info(2, false);
     } },
    { "mic failed", APP_IDX_mic, [] {
         c_mic_state = MIC_FAIL;
     } },
    { "freedriver nets", APP_IDX_freedriver, [] {
         d_freedriver(11);                          /* four pages: 2, 4, 4 and 1; ten of them on its map */
         b_on = true;                               /* the map's tiles and options, a drone and two nodes there too */
         e_drones(1);
         e_nodes(2);
     } },
    { "freedriver checking", APP_IDX_freedriver, [] {
         d_freedriver(3);                           /* the second being tried, a second time: the live part names it */
         d_freedriver_live(FDL_JOIN, 1, 2);
     } },
    { "freedriver older c5", APP_IDX_freedriver, [] {
         d_freedriver_old();                        /* its scanner has no FREEDRIVER: the screen says so */
     } },
};

int world_count(void) { return (int)(sizeof k_worlds / sizeof k_worlds[0]); }
const char *world_name(int i) { return k_worlds[i].name; }
int world_app(int i) { return k_worlds[i].app; }
/* World i set up in this process (i < 0: none, the screens as a board at rest shows them). */
void world_set(int i)
{
    if (i >= 0 && i < world_count()) k_worlds[i].set();
}
