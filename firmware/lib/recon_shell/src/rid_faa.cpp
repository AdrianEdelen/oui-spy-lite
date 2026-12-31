/**
 * rid_faa.cpp - the FAA Remote ID lookup on the Recon (rid_faa.h).
 */
#include "rid_faa.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <string.h>
#include <esp_heap_caps.h>

#include "map_tiles.h"
#include "rb_dash.h"
#include "rb_pace.h"
#include "shell.h"
#include "rb_ble.h"
/* Last: Serial here is the console (USB through the room check, the phone's link, MCP),
 * so the FAA lines reach the phone they are meant for and faaput's reply goes back on
 * the link the phone asked on. */
#include "rb_out_redirect.h"

#define SD_FAA "/sd/faa.txt"            /* every answer, one per line: serial|state|make|model|status */

#define RECS 64
#define RETRY_MS 600000UL

/* The records: PSRAM, allocated once by load() (about 8 KB that sat in internal RAM,
 * which Bluetooth and Wi-Fi need). Only the shell loop touches them. */
static FaaRec *s_r;                     /* [RECS] */
static int s_cur = -1;                  /* the one the network job works on */
static int s_auto = -1;                 /* -1: not read from NVS yet */
static bool s_loaded;

/* The answers kept: slot k in "r<k>" as serial|state|make|model|status. */
static void save(int k)
{
    const FaaRec &r = s_r[k];
    char key[6], v[128];
    snprintf(key, sizeof key, "r%d", k);
    snprintf(v, sizeof v, "%s|%d|%s|%s|%s", r.serial, r.state, r.make, r.model, r.status);
    Preferences p;
    if (p.begin("ridfaa", false)) {
        p.putString(key, v);
        p.end();
    }
}

/* serial|state|make|model|status into r; false when it is not an answer. */
static bool parseRec(const char *line, FaaRec &r)
{
    char b[128];
    strlcpy(b, line, sizeof b);
    b[strcspn(b, "\r\n")] = 0;
    char *f[5] = {};
    int n = 0;
    for (char *c = b, *st = b; n < 5; ++c)
        if (*c == '|' || !*c) {
            bool end = !*c;
            *c = 0;
            f[n++] = st;
            st = c + 1;
            if (end) break;
        }
    if (n < 5 || !f[0][0]) return false;
    int state = atoi(f[1]);
    if (state != FAA_FOUND && state != FAA_MISSING) return false;
    memset(&r, 0, sizeof r);
    strlcpy(r.serial, f[0], sizeof r.serial);
    r.state = (uint8_t)state;
    strlcpy(r.make, f[2], sizeof r.make);
    strlcpy(r.model, f[3], sizeof r.model);
    strlcpy(r.status, f[4], sizeof r.status);
    return true;
}

/* The card keeps every answer (the 64 in NVS are only the latest): appended, the last
 * line for a serial wins. */
static void sdAppend(const FaaRec &r)
{
    if (!map_sd_ready()) return;
    shell_spi_lock();
    if (FILE *f = fopen(SD_FAA, "a")) {
        fprintf(f, "%s|%d|%s|%s|%s\n", r.serial, r.state, r.make, r.model, r.status);
        fclose(f);
    }
    shell_spi_unlock();
}

static bool sdFind(const char *serial, FaaRec &out)
{
    if (!map_sd_ready()) return false;
    bool got = false;
    size_t n = strlen(serial);
    shell_spi_lock();
    if (FILE *f = fopen(SD_FAA, "r")) {
        char line[128];
        FaaRec r;
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, serial, n) && line[n] == '|' && parseRec(line, r)) {
                out = r;
                got = true;
            }
        fclose(f);
    }
    shell_spi_unlock();
    return got;
}

/* The records' memory (once), then what NVS kept of them (once). false: no memory. */
static bool load(void)
{
    if (!s_r) {
        s_r = (FaaRec *)heap_caps_calloc(RECS, sizeof(FaaRec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_r) s_r = (FaaRec *)heap_caps_calloc(RECS, sizeof(FaaRec), MALLOC_CAP_8BIT);
        if (!s_r) return false;
    }
    if (s_loaded) return true;
    s_loaded = true;
    Preferences p;
    if (!p.begin("ridfaa", true)) return true;
    for (int k = 0; k < RECS; ++k) {
        char key[6];
        snprintf(key, sizeof key, "r%d", k);
        String v = p.getString(key, "");
        if (!v.length() || !parseRec(v.c_str(), s_r[k])) s_r[k].serial[0] = 0;
    }
    p.end();
    return true;
}

static const char *stateName(uint8_t s)
{
    return s == FAA_FOUND ? "found" : s == FAA_MISSING ? "missing" : s == FAA_WAIT ? "wait" : s == FAA_FAIL ? "fail" : "none";
}

/* A record's FAA line, its text JSON-escaped (a maker's name can hold a quote). The list
 * (list: every state, and the drone's MAC) and a lookup's answer (found, missing or fail). */
static int recLine(char *out, size_t cap, const FaaRec &r, bool list)
{
    char mk[64], md[96], st[48];
    rb_json_esc(mk, sizeof mk, r.make);
    rb_json_esc(md, sizeof md, r.model);
    rb_json_esc(st, sizeof st, r.status);
    const char *state = list || r.state == FAA_FOUND || r.state == FAA_MISSING ? stateName(r.state) : "fail";
    int n = snprintf(out, cap, "FAA {\"serial\":\"%s\",\"state\":\"%s\",\"make\":\"%s\",\"model\":\"%s\",\"status\":\"%s\"",
                     r.serial, state, mk, md, st);
    if (list && n > 0 && n < (int)cap) n += snprintf(out + n, cap - n, ",\"mac\":\"%s\"", r.mac);
    if (n > 0 && n < (int)cap) n += snprintf(out + n, cap - n, "}\n");
    return n > 0 && n < (int)cap ? n : 0;
}

/* Told when someone hears it (a phone or USB): with no one linked it waits for the next time
 * the drone is heard, or for `faa list` when the phone links. */
static void tell(FaaRec &r)
{
    r.told = (bool)Serial;
    char l[300];
    int n = recLine(l, sizeof l, r, false);
    if (n) Serial.write((const uint8_t *)l, (size_t)n);
}

/* faa list: every record kept (the NVS's 64 at most), answered or not, to the link that asked,
 * paced (rb_pace.h): FAA {"serial","state","make","model","status","mac"} each, then
 * OK faa list <n>. The phone takes the found and missing ones as it takes any FAA line. */
static void listAll(void)
{
    rb_list_begin("faa list");
    for (int i = 0; s_r && i < RECS; ++i) {
        char l[300];
        if (s_r[i].serial[0] && recLine(l, sizeof l, s_r[i], true)) rb_list_printf("%s", l);
    }
    rb_list_end();
}

bool faa_auto(void)
{
    if (s_auto < 0) {
        Preferences p;
        s_auto = 1;
        if (p.begin("ridfaa", true)) {
            s_auto = p.getBool("auto", true) ? 1 : 0;
            p.end();
        }
    }
    return s_auto == 1;
}

void faa_set_auto(bool on)
{
    s_auto = on ? 1 : 0;
    Preferences p;
    if (p.begin("ridfaa", false)) {
        p.putBool("auto", on);
        p.end();
    }
    if (on) {                                         /* every drone already heard */
        DashDrone *d[DASH_DRONES];
        int n = dash_drones(d);
        for (int i = 0; i < n; ++i) faa_seen(d[i]->id, d[i]->mac);
    }
}

/* Only a CTA-2063-A style serial or a registration is worth asking about:
 * letters and digits, 6 to 23 of them. */
static bool lookable(const char *s)
{
    int n = 0;
    for (; s[n]; ++n)
        if (!isalnum((unsigned char)s[n]) && s[n] != '-') return false;
    return n >= 6 && n < 24;
}

const FaaRec *faa_get(const char *serial)
{
    if (!load()) return nullptr;
    for (int i = 0; i < RECS; ++i)
        if (s_r[i].serial[0] && !strcmp(s_r[i].serial, serial)) return &s_r[i];
    return nullptr;
}

int faa_count(int state)
{
    int n = 0;
    if (!s_r) return 0;
    for (int i = 0; i < RECS; ++i)
        if (s_r[i].serial[0] && s_r[i].state == state) n++;
    return n;
}

/* A slot for a new serial: a free one, else the oldest answered. Only after load(). */
static FaaRec *slot(void)
{
    FaaRec *old = &s_r[0];
    for (int i = 0; i < RECS; ++i) {
        FaaRec &x = s_r[i];
        if (!x.serial[0]) return &x;
        if (x.state != FAA_WAIT && (old->state == FAA_WAIT || (int32_t)(x.ms - old->ms) < 0)) old = &x;
    }
    return old;
}

/* An answer to keep (looked up here, from the card, or from the phone): in RAM, NVS
 * and (new ones) on the card. */
static FaaRec *keep(const FaaRec &a, bool toCard)
{
    FaaRec *r = (FaaRec *)faa_get(a.serial);
    if (!r) r = slot();
    bool told = r->told && !strcmp(r->serial, a.serial);
    char mac[18];
    strlcpy(mac, r->mac, sizeof mac);
    *r = a;
    if (!r->mac[0]) strlcpy(r->mac, mac, sizeof r->mac);
    r->told = told;
    r->ms = millis();
    save((int)(r - s_r));
    if (toCard) sdAppend(*r);
    return r;
}

void faa_request(const char *serial, const char *mac)
{
    if (!serial || !lookable(serial) || !load()) return;
    FaaRec *r = (FaaRec *)faa_get(serial);
    if (r) {
        if (r->state == FAA_FAIL || r->state == FAA_NONE) r->state = FAA_WAIT;
        return;
    }
    FaaRec *old = slot();
    memset(old, 0, sizeof *old);
    strlcpy(old->serial, serial, sizeof old->serial);
    if (mac) strlcpy(old->mac, mac, sizeof old->mac);
    old->state = FAA_WAIT;
    old->ms = millis();
}

void faa_seen(const char *serial, const char *mac)
{
    if (!serial || !serial[0] || !load()) return;
    FaaRec *r = (FaaRec *)faa_get(serial);
    if (!r && lookable(serial)) {                     /* asked before, older than the 64 kept: the card has it */
        FaaRec c;
        if (sdFind(serial, c)) r = keep(c, false);
    }
    if (r && (r->state == FAA_FOUND || r->state == FAA_MISSING) && !r->told) tell(*r);   /* known: the phone hears it */
    if (!faa_auto()) return;
    if (r && !(r->state == FAA_FAIL && millis() - r->ms > RETRY_MS)) return;
    faa_request(serial, mac);
}

/* The record from a reply: {data:{items:[...]}} or {items:[...]}. */
static bool takeItems(JsonVariantConst j, FaaRec &r)
{
    JsonArrayConst items = j["data"]["items"].as<JsonArrayConst>();
    if (items.isNull()) items = j["items"].as<JsonArrayConst>();
    if (items.isNull()) return false;
    if (!items.size()) {
        r.state = FAA_MISSING;
        return true;
    }
    JsonVariantConst i = items[0];
    strlcpy(r.make, i["makeName"] | "", sizeof r.make);
    strlcpy(r.model, i["modelName"] | "", sizeof r.model);
    strlcpy(r.status, i["status"] | "", sizeof r.status);
    r.state = FAA_FOUND;
    return true;
}

/* 1. the dashboard (plain HTTP on the LAN; it caches and shares the record) */
static bool viaDashboard(FaaRec &r)
{
    const char *host = map_tile_host();
    if (!host || !host[0] || !r.mac[0]) return false;
    char url[128];
    snprintf(url, sizeof url, "http://%s/api/drones/%s/faa", host, r.mac);
    WiFiClient c;
    HTTPClient h;
    h.setConnectTimeout(2500);
    h.setTimeout(20000);
    if (!h.begin(c, url)) return false;
    h.addHeader("Content-Type", "application/json");
    char body[64];
    snprintf(body, sizeof body, "{\"serial\":\"%s\"}", r.serial);
    int code = h.POST(body);
    bool ok = false;
    if (code == 200) {
        JsonDocument j;
        if (!deserializeJson(j, h.getString()) && j["ok"] == true) ok = takeItems(j["faa"], r);
    }
    h.end();
    return ok;
}

/* 2. the FAA itself */
static bool viaFaa(FaaRec &r)
{
    static const char *const ua = "Mozilla/5.0 (Macintosh; Intel Mac OS X 10.15; rv:137.0) Gecko/20100101 Firefox/137.0";
    WiFiClientSecure c;
    c.setInsecure();                                  /* no CA bundle on the Recon */
    String cookie;
    {
        HTTPClient h;
        h.setConnectTimeout(5000);
        h.setTimeout(10000);
        const char *keep[] = { "Set-Cookie" };
        if (h.begin(c, "https://uasdoc.faa.gov/listdocs")) {
            h.collectHeaders(keep, 1);
            h.addHeader("User-Agent", ua);
            if (h.GET() > 0) {
                String sc = h.header("Set-Cookie");
                int semi = sc.indexOf(';');
                cookie = semi > 0 ? sc.substring(0, semi) : sc;
            }
            h.end();
        }
    }
    char url[200];
    snprintf(url, sizeof url,
             "https://uasdoc.faa.gov/api/v1/serialNumbers?itemsPerPage=8&pageIndex=0&orderBy%%5B0%%5D=updatedAt&"
             "orderBy%%5B1%%5D=DESC&findBy=serialNumber&serialNumber=%s",
             r.serial);
    HTTPClient h;
    h.setConnectTimeout(5000);
    h.setTimeout(15000);
    if (!h.begin(c, url)) return false;
    h.addHeader("User-Agent", ua);
    h.addHeader("Accept", "application/json, text/plain, */*");
    h.addHeader("Referer", "https://uasdoc.faa.gov/listdocs");
    h.addHeader("client", "external");
    if (cookie.length()) h.addHeader("Cookie", cookie);
    int code = h.GET();
    bool ok = false;
    if (code == 200) {
        JsonDocument j;
        if (!deserializeJson(j, h.getString())) ok = takeItems(j, r);
    }
    h.end();
    return ok;
}

static void job(void)
{
    if (s_cur < 0 || s_cur >= RECS) return;
    FaaRec &r = s_r[s_cur];
    s_cur = -1;
    bool ok = viaDashboard(r) || viaFaa(r);
    if (!ok) r.state = FAA_FAIL;
    r.ms = millis();
    if (r.state == FAA_FOUND || r.state == FAA_MISSING) {   /* kept across restarts: NVS and the card */
        save((int)(&r - s_r));
        sdAppend(r);
    }
    tell(r);
}

void faa_service(void)
{
    if (!load()) return;
    static uint32_t s_scan;
    uint32_t now = millis();
    if (now - s_scan > 2000) {                        /* drones heard since (known ones told the phone) */
        s_scan = now;
        DashDrone *d[DASH_DRONES];
        int n = dash_drones(d);
        for (int i = 0; i < n; ++i) faa_seen(d[i]->id, d[i]->mac);
    }
    if (map_net_busy()) {                             /* a job waits for Wi-Fi: keep its burst going */
        map_tiles_service();
        return;
    }
    if (s_cur >= 0 || !map_wifi_ssid()[0]) return;
    /* a phone on Bluetooth looks drones up itself (it is online) and hands the answers
     * over (faaput): a Wi-Fi burst here would stall its link for seconds */
    if (rb_ble_ready()) return;
    for (int i = 0; i < RECS; ++i)
        if (s_r[i].serial[0] && s_r[i].state == FAA_WAIT) {
            s_cur = i;
            if (!map_net_job(job)) s_cur = -1;
            return;
        }
}

bool faa_console(const String &verb, const String &rest)
{
    if (verb == "faaput") {                           /* faaput <serial> found|missing [make|model|status]: the phone's answer */
        String r = rest;
        r.trim();
        int a = r.indexOf(' ');
        if (a <= 0) { Serial.println("ERR faaput <serial> found|missing [make|model|status]"); return true; }
        String serial = r.substring(0, a), more = r.substring(a + 1);
        more.trim();
        int b = more.indexOf(' ');
        String st = b < 0 ? more : more.substring(0, b), rec = b < 0 ? String("") : more.substring(b + 1);
        int state = st == "found" ? FAA_FOUND : st == "missing" ? FAA_MISSING : -1;
        if (!lookable(serial.c_str()) || state < 0) { Serial.println("ERR faaput <serial> found|missing [make|model|status]"); return true; }
        char line[128];
        snprintf(line, sizeof line, "%s|%d|%s", serial.c_str(), state, rec.c_str());
        int bars = 0;
        for (const char *c = line; *c; ++c) bars += *c == '|';
        while (bars++ < 4) strlcat(line, "|", sizeof line);
        FaaRec x;
        if (!parseRec(line, x)) { Serial.println("ERR faaput: bad record"); return true; }
        if (!load()) { Serial.println("ERR faaput: no memory"); return true; }
        const FaaRec *have = faa_get(x.serial);
        bool same = have && have->state == x.state && !strcmp(have->make, x.make) && !strcmp(have->model, x.model);
        FaaRec *k = same ? (FaaRec *)have : keep(x, true);
        k->told = true;                               /* the phone has it */
        Serial.printf("OK faaput %s\n", x.serial);
        return true;
    }
    if (verb != "faa") return false;
    if (rest == "list") {
        load();
        listAll();
        return true;
    }
    if (rest.startsWith("auto")) {
        String v = rest.substring(4);
        v.trim();
        if (v.length()) faa_set_auto(v != "0" && v != "off");
        Serial.printf("OK faa auto %d\n", faa_auto() ? 1 : 0);
        return true;
    }
    if (rest.length()) {
        String serial = rest, mac;
        int sp = rest.indexOf(' ');
        if (sp > 0) serial = rest.substring(0, sp), mac = rest.substring(sp + 1);
        serial.trim();
        mac.trim();
        if (!lookable(serial.c_str())) { Serial.println("ERR faa: serial 6-23 letters / digits"); return true; }
        faa_request(serial.c_str(), mac.c_str());
        Serial.printf("OK faa %s queued%s\n", serial.c_str(), map_wifi_ssid()[0] ? "" : " (no Wi-Fi set: SETTINGS > WI-FI)");
        return true;
    }
    Serial.printf("FAA {\"auto\":%d,\"found\":%d,\"missing\":%d,\"wait\":%d,\"fail\":%d}\n", faa_auto() ? 1 : 0,
                  faa_count(FAA_FOUND), faa_count(FAA_MISSING), faa_count(FAA_WAIT), faa_count(FAA_FAIL));
    return true;
}
