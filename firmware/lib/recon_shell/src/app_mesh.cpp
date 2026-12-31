/**
 * app_mesh.cpp - the OUI-SPY Mesh on the Recon, all of it in one module: its
 * status, its fleet, setup and fleet actions (rb_mesh.h). The main menu's MESH
 * opens it. Pages, left to right (a swipe, or the top button):
 *   STATUS    state, node ID + alias, role + channel, key fingerprint, peers
 *   FLEET     every node: tap one for its card (status, signal, audio) and its
 *             actions (identify, locate, mute, alias, reboot); DASH's fleet, here
 *             a page (app_dash.cpp dash_embed_*), the bottom button pages it
 *   LINK      TX rate + encryption, frames, detection delivery, duty, last event
 *   SETUP     mesh on/off, role, channel, apply (reboots)
 *   SECURITY  fleet key (keyboard), a new random key, clear key, alias (keyboard), USB feed, and
 *             SOUND KEY: the key given to or taken from the board held next to this one (app_skey.cpp)
 *   ALL NODES home only: status / mute / unmute / identify the whole fleet
 * The key and alias apply at once. On/off, role and channel are edited here
 * and saved by APPLY, which reboots (the radio is set up at boot).
 */
#include "shell.h"

#include <stdio.h>
#include <string.h>

#include <esp_random.h>

#include "apps.h"
#include "fleet_key.h"
#include "launcher.h"
#include "rb_mesh.h"
#include "skey_link.h"
#include "ui_pages.h"

static bool s_pendOn, s_pendHome;
static uint8_t s_pendCh;

static bool pending(void)
{
    return s_pendOn != rbmesh_enabled() || s_pendHome != rbmesh_home() || s_pendCh != rbmesh_channel();
}

/* ---------------------------------------------------------------- STATUS */
static void v_state(char *o, size_t n)
{
    const char *t;
    switch (rbmesh_state()) {
        case RBM_OFF: t = "OFF"; break;
        case RBM_PAUSED: t = "PAUSED: PCAP"; break;
        case RBM_STARTING: t = "STARTING"; break;
        case RBM_UP: t = "UP"; break;
        case RBM_NOKEY: t = "NO FLEET KEY"; break;
        default: t = "FAILED"; break;
    }
    snprintf(o, n, "%s", t);
}
static void v_node(char *o, size_t n)
{
    char id[7];
    rbmesh_self_id(id);
    String a = rbmesh_alias();
    snprintf(o, n, "%s%s%s", id, a.length() ? " " : "", a.c_str());
}
static void v_role(char *o, size_t n)
{
    snprintf(o, n, "%s  CH %u", rbmesh_enabled() ? (rbmesh_home() ? "HOME" : "REMOTE") : "SOLO", rbmesh_channel());
}
static void v_kfp(char *o, size_t n)
{
    char fp[9];
    rbmesh_key_fp(fp);
    snprintf(o, n, "%s%s", rbmesh_key_set() ? fp : "NO KEY", rbmesh_key_weak() ? " WEAK" : "");
}
static void v_peers(char *o, size_t n)
{
    RbMeshStats s;
    rbmesh_stats(s);
    snprintf(o, n, "%u  RSSI %d", s.peers, s.lrssi);
}

static const ui_row_t k_status[] = {
    { "MESH", v_state, NULL },
    { "NODE", v_node, NULL },
    { "ROLE", v_role, NULL },
    { "KEY FP", v_kfp, NULL },
    { "PEERS", v_peers, NULL },
};

/* ------------------------------------------------------------------ LINK */
static void v_rate(char *o, size_t n)
{
    RbMeshStats s;
    rbmesh_stats(s);
    snprintf(o, n, "%s  %s", rbmesh_rate(), s.enc ? "SEALED" : "PLAIN");
}
static void v_frames(char *o, size_t n)
{
    RbMeshStats s;
    rbmesh_stats(s);
    snprintf(o, n, "RX %lu TX %lu/%lu", (unsigned long)s.rx, (unsigned long)s.tx, (unsigned long)s.txFail);
}
static void v_deliv(char *o, size_t n)
{
    RbMeshStats s;
    rbmesh_stats(s);
    snprintf(o, n, "%lu SENT %lu ACK %lu LOST", (unsigned long)s.detSent, (unsigned long)s.detAcked, (unsigned long)s.detLost);
}
static void v_seen(char *o, size_t n)
{
    RbMeshStats s;
    rbmesh_stats(s);
    snprintf(o, n, "%lu OWN %lu MESH %lu RID", (unsigned long)s.localDet, (unsigned long)s.meshDet, (unsigned long)s.drones);
}
static void v_event(char *o, size_t n)
{
    uint32_t ms;
    const char *e = rbmesh_last_event(ms);
    if (!ms) snprintf(o, n, "-");
    else snprintf(o, n, "%s %luS", e, (unsigned long)((millis() - ms) / 1000));
}

static const ui_row_t k_link[] = {
    { "RATE", v_rate, NULL },
    { "FRAMES", v_frames, NULL },
    { "DELIVERY", v_deliv, NULL },
    { "SEEN", v_seen, NULL },
    { "LAST", v_event, NULL },
};

/* ----------------------------------------------------------------- SETUP */
static void v_on(char *o, size_t n) { snprintf(o, n, "%s", s_pendOn ? "ON" : "OFF"); }
static void t_on(void) { s_pendOn = !s_pendOn; }
static void v_home(char *o, size_t n) { snprintf(o, n, "%s", s_pendHome ? "HOME" : "REMOTE"); }
static void t_home(void) { s_pendHome = !s_pendHome; }
static void v_ch(char *o, size_t n) { snprintf(o, n, "%u", s_pendCh); }
static void t_ch(void) { s_pendCh = (uint8_t)(s_pendCh % 11 + 1); }
static void v_apply(char *o, size_t n) { snprintf(o, n, "%s", pending() ? "REBOOT TO APPLY" : "SAVED"); }
static void t_apply(void)
{
    if (!pending()) { shell_toast("NOTHING TO APPLY", C_DIM, 1200); return; }
    if (!ui_confirm("SAVE AND REBOOT")) return;
    rbmesh_set_config(s_pendOn, s_pendHome, s_pendCh);
    shell_toast("SAVED, REBOOTING", C_ACCENT, 2000);
    delay(400);
    ESP.restart();
}

static const ui_row_t k_setup[] = {
    { "MESH", v_on, t_on },
    { "ROLE", v_home, t_home },
    { "CHANNEL", v_ch, t_ch },
    { "APPLY", v_apply, t_apply },
};

/* -------------------------------------------------------------- SECURITY */
static void redraw(void);

static void key_done(const char *text, bool ok)
{
    if (ok) {
        if (strlen(text) == 0) shell_toast("EMPTY: KEY UNCHANGED (USE CLEAR KEY)", C_TITLE, 2500);
        else if (!rbmesh_set_key(text)) shell_toast("KEY: 8-63 CHARACTERS, NO SPACES", C_RED, 2500);
        else if (rbmesh_key_weak()) shell_toast("FLEET KEY SET: WEAK (NEW KEY MAKES A STRONG ONE)", C_TITLE, 2500);
        else shell_toast("FLEET KEY SET", C_ACCENT, 1500);
    }
    redraw();
}
static void t_key(void) { ui_kb_open("FLEET KEY FOR EVERY NODE (8-63)", "", 63, key_done); }
/* A key made at random (fleet_key.h: 250 bits, the hardware's random numbers), shown large to be
 * typed into the other nodes (or the app's), set only on SET KEY. */
static void newkey_done(const char *text, bool ok)
{
    if (ok) {
        if (rbmesh_set_key(text)) shell_toast("FLEET KEY SET: THE SAME ON EVERY NODE", C_ACCENT, 2500);
        else shell_toast("KEY NOT SET", C_RED, 2000);
    }
    redraw();
}
static void t_newkey(void)
{
    uint8_t r[32];
    esp_fill_random(r, sizeof r);
    char k[FLEET_KEY_LEN + 1];
    fleet_key_make(k, r);
    memset(r, 0, sizeof r);
    ui_key_card("NEW FLEET KEY: TYPE IT ON EVERY NODE", k, "SET KEY", newkey_done);
    memset(k, 0, sizeof k);
}
static void t_clearkey(void)
{
    if (!rbmesh_key_set()) { shell_toast("NO KEY SET", C_DIM, 1200); return; }
    if (!ui_confirm("CLEAR THE FLEET KEY")) return;
    rbmesh_set_key("");
    shell_toast("FLEET KEY CLEARED", C_TITLE, 1500);
}
static void alias_done(const char *text, bool ok)
{
    if (ok && !rbmesh_set_alias(String(text))) shell_toast("ALIAS: UP TO 32 CHARACTERS", C_RED, 2000);
    redraw();
}
static void t_alias(void) { ui_kb_open("NODE ALIAS FOR THE DASHBOARD", rbmesh_alias().c_str(), 32, alias_done); }
static void v_alias(char *o, size_t n)
{
    String a = rbmesh_alias();
    snprintf(o, n, "%s", a.length() ? a.c_str() : "NONE");
}
static void v_feed(char *o, size_t n) { snprintf(o, n, "%s", rbmesh_feed_always() ? "ALWAYS" : "WITH MESH"); }
static void t_feed(void) { rbmesh_set_feed_always(!rbmesh_feed_always()); }
/* SOUND KEY (app_skey.cpp): this key given to the Recon held next to this one, or one taken from it
 * (or from an OUI SPY), by the buzzer and the radio. */
static void t_skey(void) { skey_open(); }

static const ui_row_t k_security[] = {
    { "FLEET KEY", v_kfp, t_key },
    { "NEW KEY", NULL, t_newkey },
    { "CLEAR KEY", NULL, t_clearkey },
    { "ALIAS", v_alias, t_alias },
    { "USB FEED", v_feed, t_feed },
    { "SOUND KEY", NULL, t_skey },
};

/* ----------------------------------------------------------------- FLEET */
/* DASH's fleet as this module's page (launcher.h dash_embed_*): while it shows, DASH draws
 * the screen (MESH's name, these pages' dots) and takes its taps, the bottom button and the
 * tick; a swipe and the top button are the pager's. */
#define FLEET_PAGE 1
#define N_PAGES    6
static bool s_inFleet;
static int s_pager_page(void);
static void draw_fleet(void)
{
    if (!s_inFleet) {
        s_inFleet = true;
        dash_embed_open("MESH", N_PAGES, FLEET_PAGE);
    } else {
        dash_embed_redraw();                 /* a theme, the keyboard closing: as it was, its card kept */
    }
}
static void fleet_left(void)                 /* after the pager moved: off FLEET, DASH lets go */
{
    if (s_inFleet && s_pager_page() != FLEET_PAGE) {
        s_inFleet = false;
        dash_embed_close();
    }
}

/* ----------------------------------------------------------------- FLEET */
static void fleet_result(bool ok, const char *what)
{
    char t[40];
    snprintf(t, sizeof(t), ok ? "%s SENT" : "MESH BUSY OR DOWN", what);
    shell_toast(t, ok ? C_ACCENT : C_RED, 2000);
}
static bool fleet_ok(void)
{
    if (rbmesh_state() == RBM_UP && rbmesh_home()) return true;
    shell_toast(rbmesh_state() != RBM_UP ? "MESH NOT RUNNING" : "FLEET ACTIONS: HOME NODE ONLY", C_TITLE, 2000);
    return false;
}
static void t_fstatus(void) { if (fleet_ok()) fleet_result(rbmesh_fleet_status(), "STATUS"); }
static void t_fmute(void) { if (fleet_ok() && ui_confirm("MUTE THE FLEET")) fleet_result(rbmesh_fleet_audio(false, true), "MUTE"); }
static void t_funmute(void) { if (fleet_ok()) fleet_result(rbmesh_fleet_audio(true, true), "UNMUTE"); }
static void t_fident(void) { if (fleet_ok()) fleet_result(rbmesh_fleet_identify(), "IDENTIFY"); }
static void v_acks(char *o, size_t n)
{
    uint16_t id = rbmesh_last_cmd();
    if (!id) snprintf(o, n, "-");
    else snprintf(o, n, "%u NODE(S)", rbmesh_ack_count(id));
}

static const ui_row_t k_fleet[] = {
    { "STATUS ALL", NULL, t_fstatus },
    { "MUTE FLEET", NULL, t_fmute },
    { "UNMUTE FLEET", NULL, t_funmute },
    { "IDENTIFY ALL", NULL, t_fident },
    { "LAST ACKS", v_acks, NULL },
};

#define N(a) (int)(sizeof(a) / sizeof(a[0]))
static const ui_page_t k_pages[] = {
    { "STATUS", k_status, N(k_status), NULL },
    { "FLEET", NULL, 0, draw_fleet },
    { "LINK", k_link, N(k_link), NULL },
    { "SETUP", k_setup, N(k_setup), NULL },
    { "SECURITY", k_security, N(k_security), NULL },
    { "ALL NODES", k_fleet, N(k_fleet), NULL },
};
static_assert(N(k_pages) == N_PAGES, "N_PAGES: the pages DASH's fleet counts in its dots");
static ui_pager_t s_pager = { "MESH", k_pages, N(k_pages), 0 };
static int s_pager_page(void) { return s_pager.page; }
void (*mesh_redraw_hook)(void);   /* SETTINGS > MESH: redraw its menu after the keyboard */
static void redraw(void)
{
    if (mesh_redraw_hook) mesh_redraw_hook();
    else ui_pager_draw(&s_pager);
}

/* SETTINGS > MESH shows these pages' rows as its own menus. */
void mesh_settings_load(void)
{
    s_pendOn = rbmesh_enabled();
    s_pendHome = rbmesh_home();
    s_pendCh = rbmesh_channel();
}
const ui_row_t *mesh_settings_rows(int which, int *n)
{
    switch (which) {
        case 0: *n = N(k_status); return k_status;
        case 1: *n = N(k_link); return k_link;
        case 2: *n = N(k_setup); return k_setup;
        case 3: *n = N(k_security); return k_security;
        default: *n = N(k_fleet); return k_fleet;
    }
}

static void mesh_enter(void)
{
    mesh_redraw_hook = NULL;
    if (!ui_theme_redrawing()) {          /* a new theme only draws again: SETUP keeps what is not applied yet */
        s_pendOn = rbmesh_enabled();
        s_pendHome = rbmesh_home();
        s_pendCh = rbmesh_channel();
    }
    ui_pager_draw(&s_pager);
}
static void mesh_exit(void)
{
    ui_kb_abort();
    if (s_inFleet) {
        s_inFleet = false;
        dash_embed_close();
    }
}
static void mesh_tick(void)
{
    if (s_pager.page == FLEET_PAGE) dash_embed_tick();   /* its own redraws, status asks, zoom */
    else if (!ui_kb_active()) ui_pager_tick(&s_pager);
}
static bool mesh_touch(touch_event_t ev, int x, int y)
{
    if (ui_kb_active()) return ui_kb_touch(ev, x, y);
    if (s_pager.page == FLEET_PAGE && dash_embed_touch(ev, x, y)) return true;
    bool r = ui_pager_touch(&s_pager, ev, x, y);
    fleet_left();
    return r;
}
static bool mesh_button(int btn, bool long_press)
{
    (void)long_press;
    if (ui_kb_active()) return true;
    if (s_pager.page == FLEET_PAGE && dash_embed_button(btn)) return true;
    bool r = ui_pager_button(&s_pager, btn);
    fleet_left();
    return r;
}

/* Back one level: a node's card on FLEET to the list (DASH's); the pages are MESH's top, side by side. */
static bool mesh_back(void) { return s_pager.page == FLEET_PAGE && dash_embed_back(); }

const App k_app_mesh = { "MESH", mesh_enter, mesh_exit, mesh_tick, mesh_touch, mesh_button, false, false, NULL, mesh_back };

#include "glass_list.h"
#include "rb_dash.h"
bool mesh_glass_list(GlassList &out)
{
    if (s_pager.page == FLEET_PAGE) return dash_glass_list(out);
    if (s_pager.page) return false;
    DashNode *nodes[DASH_NODES];
    int n=dash_nodes(nodes);
    out.title=rbmesh_state()==RBM_UP ? "MESH" : "MESH OFF";
    out.count=n;
    int row=0;
    for (int i=0;i<n && row<2;++i) {
        if (nodes[i]->self && n>1) continue;
        glass_node_row(out.rows[row++],*nodes[i]);
    }
    return true;
}
