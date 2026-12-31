/**
 * netcheck.cpp - FREEDRIVER on the C5 scanner (netcheck.h; link_proto.h LINK_SCAN_NET says what goes
 * over the link and when; netcheck_core.h holds the parts the host tests run).
 *
 * Listening: the promiscuous callback hands every beacon and probe response here while the display
 * asks; an open one (no Privacy bit, no RSN or WPA element) goes into a table of 64 with its name,
 * channel, loudness and Interworking element, and loop() tells the display of each named one once
 * every 10 s (NETSEEN).
 *
 * Checking, only while the display asks for it (LINK_NET_F_CHECK; LINK_NET_F_ONE: one network alone,
 * the one a person pressed, before any other) and the role and the radio allow:
 * a task of its own takes the next network due (netcheck_core.h nc_pick) and asks loop() for the radio.
 * The hop task stands still then and 802.15.4 sleeps, and that is all that stops for long: the sniffer
 * goes on with the management frames of the channel the check is on, and so does the BLE scan, with a
 * smaller window while joined; it is still only for the listen and the try to join themselves, NC_OFF_MS
 * at a time (net_loop). A wardrive, the Detector or Sky Spy beside the checks hears on. (Until 2026-12-12
 * all of it stopped for the whole of a check: a wardrive on the road had holes of 4 to 14 s.)
 * Each step has the time our speed leaves it (nc_limits), read anew as it goes on: the display says the
 * speed every second. In order, each step's answer kept:
 *   the network heard again, on its channel, before anything is sent: picked from what the scan heard
 *     seconds ago, on the road it is a street back. Not heard: nothing more is done, the radio is back
 *     within half a second and nothing of the station was touched;
 *   a fresh station address for this join alone (mac_privacy_fresh: locally administered, from the
 *     RNG), set in the driver and in the network interface (DHCP's client hardware address is the
 *     interface's) and read back from both: no join without it;
 *   a random DHCP host name for this join alone, of the kinds phones and laptops give (nc_join_name;
 *     Arduino names the station "esp32c5-" and three bytes of the chip's factory address), read back: no
 *     join without it, and none kept after; Arduino's reconnects off;
 *   the network by its BSSID and channel, open; the driver started if it is not (the scan's sniffer
 *     first runs with it stopped, and setting the address starts it: the driver stops and starts
 *     the station to take it, so the sniffer is set up again), never left stopped after, which froze the
 *     scan once (TALK);
 *   joined, standing in three tries of 2.7 s, 9 s in all (nc_join_again: one frame lost fails a try), or
 *     NO JOIN (the reason the driver gave); a lease in 9 s or NO DHCP;
 *   the lease's DNS server (then its second one) asked for example.com (a question of our own, so its
 *     wait is ours and a portal's answer with a local address can be told), then GET / with Host and
 *     Connection: close and nothing else: its page is the internet, another in its place a portal; if
 *     that says nothing (no DNS answer, no connection, an error status), connectivitycheck.gstatic.com
 *     /generate_204 the same way, and, as some portals let that one through, a 204 there is put to
 *     captive.apple.com/hotspot-detect.html (nc_probe_next);
 *   INTERNET, PORTAL (the host its redirect or page sends to) or NO UPLINK; a local DNS answer with
 *     nothing else working counts as a portal. On the move a silence is not a no: "drove past it" (nc_cut),
 *     and NO UPLINK only of one that answered and said so;
 *   the lease given back (DHCP release, while still joined), the station off the network, no network
 *     left in its configuration, its own address back (TALK sends from it).
 * Then loop() gives the radio back, the hop goes on where it was, and the scan has at least 4 s, and at least
 * as long as the check took, before the next; beside a wardrive or another module (LINK_NET_F_SIDE) at least
 * 8 s, and three times as long; 1 and 2 s after one that cost a moment alone (nc_gap).
 * TALK, an update, SIGGEN, a capture or the display's lease running out end a check at its next step
 * (a tenth of a second at most in every wait), and so does a person pressing another network's. A step
 * of our own that fails (no fresh address, the driver refusing) is never told as the network's: no result,
 * the failure said (NETST "e"), and no more checks for a minute. Nothing is ever sent to a portal but the
 * questions above; the page an answer brings is read for its status, Location and redirect host and wiped.
 *
 * The USB console says each check's times, with no names: [NET] inet in 2410 ms: heard 60, join 310 (1),
 * address 1180, web 640.
 *
 * NET_BENCH (never in an image that ships): now and then a network that is not there is put among those
 * heard, so that the listen and the join run with nobody to join. It is checked like any other, nothing of it
 * is told to the display, and the console says five times a second what is heard meanwhile.
 */
#include "netcheck.h"

#include <Arduino.h>
#include <WiFi.h>
#include <errno.h>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <fcntl.h>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <string.h>

#include "link_proto.h"
#include "mac_privacy.h"
#include "ms_time.h"
#include "netcheck_core.h"
#ifdef NET_BENCH
#include "ble_scan.h"
#endif

#define NET_LEASE_MS 3500u   /* the display asks every second */
#define NET_SEEN_N   64
#define NET_TELL_MS  10000u  /* NETSEEN: once per BSSID per 10 s */
#define NET_ONE_MS   15000u  /* one a person pressed was heard this lately (any other: nc_limits "fresh") */
#define NET_ONE_GAP  3000u   /* the same one asked for again this soon after: an ask sent before its result came */
#define NET_ST_MS    2000u
#define NET_FAINT_DB 6       /* on the move: heard again this far under MIN SIGNAL, it is behind us */
#define NET_TCP_MS   3000u
#define NET_HTTP_MS  4000u
#define NET_FAIL_MS  60000u  /* a step of our own failed (a fresh address refused, the driver): no checks for a minute */

enum { ST_OFF, ST_LISTEN, ST_IDLE, ST_JOIN, ST_DHCP, ST_DNS, ST_HTTP, ST_BUSY, ST_MAC, ST_FAULT };
static const char *const k_st[] = { "off", "listen", "idle", "join", "dhcp", "dns", "http", "busy", "mac", "fault" };

#define B_START 0x01u
#define B_CONN  0x02u
#define B_DISC  0x04u
#define B_IP    0x08u
#define B_ALL   0x0fu

struct ResLine {
    uint8_t n;
    char text[LINK_PAYLOAD_MAX + 1];
};

static nc_seen_t s_seen[NET_SEEN_N];
static nc_ck_t s_ck;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;   /* s_seen, s_ck, s_err */
static link_net_ask_t s_ask;
static volatile uint32_t s_askMs;
static volatile uint8_t s_st = ST_OFF;
static volatile bool s_want, s_have;     /* the check wants the radio; loop() has handed it over */
static volatile uint8_t s_ble = NET_BLE_ALL;   /* what the check leaves of the BLE scan (net_loop) */
static volatile bool s_abort;            /* give the radio back at the next step */
static volatile uint8_t s_reason;        /* the last disconnect's reason (wifi_err_reason_t) */
static volatile uint32_t s_nChecks;
static volatile uint32_t s_failMs;       /* when a step of our own last failed, 0 not lately */
static volatile bool s_failMac;          /* ... it was the fresh address */
static char s_err[24];                   /* what failed (NETST "e"), "" once a check got through again */
static volatile bool s_joining;          /* a join is under way: our own leaving (reason 8, 36) is not its failure */
static volatile uint8_t s_try;           /* which try to join it is, 0 not joining */
/* the net task's: */
static bool s_one;                       /* a person pressed the one being checked */
static uint32_t s_allMs, s_webMs;        /* when this check had the radio, and when its DNS and pages began */
static uint32_t s_took;                  /* how long the last one had it */
static uint32_t s_tHear, s_tJoin, s_tAddr, s_tWeb;   /* how long each step of this check took, ms */
static uint8_t s_oneB[6];                /* the net task's: the one a person pressed, checked last ... */
static uint32_t s_oneMs;                 /* ... and when that was over, 0 none */
static nc_seen_t s_cur;                  /* the network being checked */
static volatile bool s_curOn;
static EventGroupHandle_t s_ev;
static QueueHandle_t s_resq;
static char s_buf[1536];                 /* the net task's: an answer's head and the start of its page, wiped after */

struct Probe {
    const char *host, *path;
    int kind;
};
static const Probe k_probes[NC_PROBES] = { { "example.com", "/", NC_PROBE_E },
                                           { "connectivitycheck.gstatic.com", "/generate_204", NC_PROBE_G },
                                           { "captive.apple.com", "/hotspot-detect.html", NC_PROBE_A } };

/* ------------------------------------------------------------ the bench's network that is not there */
#ifdef NET_BENCH
static const uint8_t k_bench[4] = { 0x02, 0x00, 0x5e, 0x00 };
static uint8_t s_kind;                   /* of the check of one: 1 as if it were there, 2 as if we stood (else no speed known) */
static bool unreal(const nc_seen_t &c) { return !memcmp(c.b.bssid, k_bench, sizeof k_bench); }
static void bench_put(void)
{
    static uint32_t at, n;
    static const uint8_t ch[] = { 1, 6, 11, 36, 149 };
    if (at && millis() - at < 12000) return;
    at = ms_stamp(millis());
    ++n;
    nc_bss_t b;
    memset(&b, 0, sizeof b);
    memcpy(b.bssid, k_bench, 4);
    b.bssid[4] = (uint8_t)(n >> 8), b.bssid[5] = (uint8_t)n;
    memcpy(b.ssid, "bench", 5), b.ssid_len = 5;
    b.ch = ch[n / 2 % 5], b.open = 1, b.iw = -1;
    portENTER_CRITICAL(&s_mux);
    nc_seen_put(s_seen, NET_SEEN_N, &b, -35, b.ch, millis());
    portEXIT_CRITICAL(&s_mux);
}
/* What is heard, five times a second: the clock, BLE reports and Wi-Fi frames so far, the check's state, its share. */
static void bench_say(uint8_t share)
{
    static uint32_t at;
    const uint32_t now = millis();
    if (now - at < 200) return;
    at = now;
    Serial.printf("[BENCH] %lu %lu %lu %s %u %d\n", (unsigned long)now, (unsigned long)ble_scan_reports(),
                  (unsigned long)net_host_frames(), s_have ? k_st[s_st] : "-", share, ble_scan_running());
}
#else
static bool unreal(const nc_seen_t &) { return false; }
static void bench_say(uint8_t) {}
#endif

/* ------------------------------------------------------------ asking */
static bool asked(uint8_t f)
{
    return millis() - s_askMs < NET_LEASE_MS && (s_ask.flags & f);
}
bool net_listening(void) { return asked(LINK_NET_F_LIST | LINK_NET_F_CHECK | LINK_NET_F_ONE); }
static bool checking(void) { return asked(LINK_NET_F_CHECK | LINK_NET_F_ONE); }

/* The one network a person pressed, not checked yet since: its BSSID in b. */
static bool one_asked(uint8_t *b)
{
    if (!asked(LINK_NET_F_ONE)) return false;
    memcpy(b, s_ask.one, 6);
    return !(s_oneMs && millis() - s_oneMs < NET_ONE_GAP && !memcmp(b, s_oneB, 6));
}
bool net_radio_held(void) { return s_want || s_have; }   /* until loop() has given it back whole */

static uint32_t retry_ms(void)
{
    uint32_t m = s_ask.retry_min ? s_ask.retry_min : 30;
    return m * 60000u;
}

static void set_err(const char *e)
{
    portENTER_CRITICAL(&s_mux);
    strlcpy(s_err, e, sizeof s_err);
    portEXIT_CRITICAL(&s_mux);
}

void net_ask(const uint8_t *p, int len)
{
    link_net_ask_t a;
    memset(&a, 0, sizeof a);
    a.min_rssi = -75;
    a.retry_min = 30;
    a.speed = LINK_NET_SPEED_NONE;            /* (a display from before it says none) */
    memcpy(&a, p, len < (int)sizeof a ? (size_t)len : sizeof a);
    if (a.flags & (LINK_NET_F_FORGET | LINK_NET_F_FORGET1)) {
        portENTER_CRITICAL(&s_mux);
        if (a.flags & LINK_NET_F_FORGET) memset(&s_ck, 0, sizeof s_ck);
        else nc_ck_forget(&s_ck, a.forget);
        portEXIT_CRITICAL(&s_mux);
    }
    s_ask = a;
    s_askMs = millis();
}

void net_yield(void)
{
    if (!s_want && !s_have) return;
    s_abort = true;
    esp_wifi_disconnect();                    /* off the network now; the task's next step sees s_abort */
}

/* ------------------------------------------------------------ listening */
void net_beacon(const uint8_t *p, int len, int8_t rssi, uint8_t ch)
{
    nc_bss_t b;
    if (!nc_bss_parse(p, len, &b) || !b.open) return;
    uint32_t now = millis();
    portENTER_CRITICAL(&s_mux);
    nc_seen_put(s_seen, NET_SEEN_N, &b, rssi, ch, now);
    portEXIT_CRITICAL(&s_mux);
}

/* ------------------------------------------------------------ events */
static void on_event(void *, esp_event_base_t base, int32_t id, void *data)
{
    if (!s_ev) return;
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START) {
            xEventGroupSetBits(s_ev, B_START);
        } else if (id == WIFI_EVENT_STA_CONNECTED) {
            xEventGroupSetBits(s_ev, B_CONN);
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            uint8_t r = data ? ((wifi_event_sta_disconnected_t *)data)->reason : 0;
            /* the last try's end, as the next begins: 8 once it had us, 36 while the driver was still looking */
            if (s_joining && (r == WIFI_REASON_ASSOC_LEAVE || r == WIFI_REASON_STA_LEAVING)) return;
            s_reason = r;
            xEventGroupSetBits(s_ev, B_DISC);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(s_ev, B_IP);
    }
}

/* ------------------------------------------------------------ the check */
/* The pressed one's slot in what is heard, -1 not heard lately: there is nothing to check then. */
static int one_at(const uint8_t *b)
{
    const uint32_t now = millis();
    portENTER_CRITICAL(&s_mux);
    const int i = nc_one(s_seen, NET_SEEN_N, b, now, NET_ONE_MS);
    portEXIT_CRITICAL(&s_mux);
    return i;
}

static bool stop_now(void)
{
    uint8_t b[6];
    if (!checking() || !net_host_may_check()) s_abort = true;
    else if (one_asked(b) && memcmp(b, s_cur.b.bssid, 6) && one_at(b) >= 0) s_abort = true;   /* a person pressed another */
    return s_abort;
}

/* What this check may take, and how long its step begun at t0 has left: by how fast we move just now. */
static void limits(nc_limits_t *l)
{
    nc_limits(s_ask.speed, asked(LINK_NET_F_SIDE), s_one, l);
#ifdef NET_BENCH
    if (unreal(s_cur)) nc_limits(s_kind & 2 ? 0 : s_ask.speed, 1, 0, l);
#endif
}
static uint32_t left(int step, uint32_t t0)
{
    nc_limits_t l;
    limits(&l);
    return nc_left(&l, step, s_allMs, t0, millis());
}
static bool web_over(void) { return stop_now() || !left(NC_WEB, s_webMs); }

/* The short kind of check is over its time with nothing learned of the network: why says so. */
static bool cut(char *why, int wcap)
{
    nc_limits_t l;
    limits(&l);
    if (!l.cut[0]) return false;
    snprintf(why, (size_t)wcap, "%s", l.cut);
    return true;
}

/* Wait for any of bits while the step begun at t0 has time, a tenth of a second at a time; 0 on a timeout or a stop. */
static EventBits_t wait_bits(EventBits_t bits, int step, uint32_t t0)
{
    for (;;) {
        const uint32_t more = left(step, t0);
        EventBits_t b = xEventGroupWaitBits(s_ev, bits, pdFALSE, pdFALSE, pdMS_TO_TICKS(more < 100 ? more : 100));
        if (b & bits) return b & bits;
        if (stop_now() || !more) return 0;
    }
}

static esp_netif_t *sta_netif(void)
{
    esp_netif_t *n = WiFi.STA.netif();
    return n ? n : esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
}

/* The station's address, in the driver and in the interface, read back from both. */
static bool set_addr(esp_netif_t *nif, const uint8_t *mac, char *why, int wcap)
{
    esp_err_t e = esp_wifi_set_mac(WIFI_IF_STA, mac);
    uint8_t got[6] = { 0 };
    esp_wifi_get_mac(WIFI_IF_STA, got);
    if (e != ESP_OK || memcmp(got, mac, 6)) {
        snprintf(why, (size_t)wcap, "mac: %x", (unsigned)e);
        return false;
    }
    e = esp_netif_set_mac(nif, (uint8_t *)mac);
    uint8_t ni[6] = { 0 };
    esp_netif_get_mac(nif, ni);
    if (e != ESP_OK || memcmp(ni, mac, 6)) {
        snprintf(why, (size_t)wcap, "netif mac: %x", (unsigned)e);
        return false;
    }
    return true;
}

/* The DNS servers the lease named (network order), two at most, else its gateway; how many. */
static int dns_servers(esp_netif_t *nif, uint32_t out[2])
{
    int n = 0;
    for (esp_netif_dns_type_t t : { ESP_NETIF_DNS_MAIN, ESP_NETIF_DNS_BACKUP }) {
        esp_netif_dns_info_t d;
        if (esp_netif_get_dns_info(nif, t, &d) == ESP_OK && d.ip.type == ESP_IPADDR_TYPE_V4 && d.ip.u_addr.ip4.addr &&
            (!n || out[0] != d.ip.u_addr.ip4.addr))
            out[n++] = d.ip.u_addr.ip4.addr;
    }
    if (n) return n;
    esp_netif_ip_info_t ii;
    if (esp_netif_get_ip_info(nif, &ii) == ESP_OK && ii.gw.addr) out[n++] = ii.gw.addr;
    return n;
}

/* name's IPv4 addresses, asked of the first server, then of the second (or the first again): how many;
 * *rcode the answer's code, -1 none came. */
static int dns_a(const uint32_t *servers, int ns, const char *name, uint32_t *ip, int max, int *rcode)
{
    *rcode = -1;
    if (ns < 1) return 0;
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return 0;
    struct timeval tv = { 0, 100000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(53);
    uint8_t q[96], r[512];
    int got = 0;
    nc_limits_t l;
    limits(&l);
    for (int t = 0; t < 2 && *rcode < 0 && !web_over(); ++t) {
        const uint32_t server = servers[t % ns];
        a.sin_addr.s_addr = server;
        uint16_t id = (uint16_t)esp_random();
        int ql = nc_dns_query(q, sizeof q, id, name);
        if (ql <= 0) break;
        if (sendto(fd, q, (size_t)ql, 0, (struct sockaddr *)&a, sizeof a) != ql) {
            vTaskDelay(pdMS_TO_TICKS(100));       /* (no way to it, or no buffer just now: the other one, or again) */
            continue;
        }
        uint32_t t0 = millis();
        while (millis() - t0 < l.dns && !web_over()) {
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            int k = recvfrom(fd, r, sizeof r, 0, (struct sockaddr *)&from, &fl);
            if (k <= 0 || from.sin_addr.s_addr != server) continue;
            int rc;
            int n = nc_dns_answer(r, k, id, ip, max, &rc);
            if (rc < 0) continue;                 /* not the answer to this question */
            *rcode = rc;
            got = n;
            break;
        }
    }
    close(fd);
    return got;
}

/* A connection to ip (a.b.c.d as a << 24 ...) port 80 in NET_TCP_MS: the socket, or -1 (*err why). */
static int tcp_open(uint32_t ip, int *err)
{
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        *err = errno;
        return -1;
    }
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(80);
    a.sin_addr.s_addr = htonl(ip);
    int r = connect(fd, (struct sockaddr *)&a, sizeof a);
    if (r < 0 && errno != EINPROGRESS) {
        *err = errno;
        close(fd);
        return -1;
    }
    uint32_t t0 = millis();
    while (r < 0) {
        if (millis() - t0 >= NET_TCP_MS || web_over()) {
            *err = ETIMEDOUT;
            close(fd);
            return -1;
        }
        fd_set w;
        FD_ZERO(&w);
        FD_SET(fd, &w);
        struct timeval tv = { 0, 100000 };
        int s = select(fd + 1, NULL, &w, NULL, &tv);
        if (s < 0) {
            *err = errno;
            close(fd);
            return -1;
        }
        if (s == 0) continue;
        int e = 0;
        socklen_t el = sizeof e;
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el);
        if (e) {
            *err = e;
            close(fd);
            return -1;
        }
        r = 0;
    }
    fcntl(fd, F_SETFL, fl);
    struct timeval rt = { 0, 100000 }, st = { 2, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rt, sizeof rt);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &st, sizeof st);
    return fd;
}

/* One probe: NC_INET, NC_PORTAL (host: where it sends) or NC_NONE (why: the step that told nothing; *mute: nobody
 * answered it, which on the move is no answer of the network's). */
static int probe(const Probe &p, const uint32_t *dns, int ndns, char *host, int hcap, char *why, int wcap, bool *dh, bool *mute)
{
    s_st = ST_DNS;
    uint32_t ip[4];
    int rc = -1;
    int n = dns_a(dns, ndns, p.host, ip, 4, &rc);
    if (s_abort) return NC_NONE;
    if (n <= 0) {
        if (rc < 0) *mute = true, snprintf(why, (size_t)wcap, "DNS does not answer");
        else if (rc) snprintf(why, (size_t)wcap, "DNS error %d", rc);
        else snprintf(why, (size_t)wcap, "DNS has no address");
        return NC_NONE;
    }
    if (nc_ip_local(ip[0])) *dh = true;
    s_st = ST_HTTP;
    int err = 0;
    int fd = tcp_open(ip[0], &err);
    if (fd < 0) {
        *mute = err != ECONNREFUSED;
        if (err == ECONNREFUSED) snprintf(why, (size_t)wcap, "connection refused");
        else if (err == ETIMEDOUT) snprintf(why, (size_t)wcap, "web does not answer");
        else snprintf(why, (size_t)wcap, "no way out (%d)", err);
        return NC_NONE;
    }
    char req[128];
    int rl = snprintf(req, sizeof req, "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", p.path, p.host);
    if (send(fd, req, (size_t)rl, 0) != rl) {
        close(fd);
        *mute = true;
        snprintf(why, (size_t)wcap, "web request failed");
        return NC_NONE;
    }
    int got = 0;
    bool closed = false;
    nc_http_t h;
    memset(&h, 0, sizeof h);
    uint32_t t0 = millis();
    while (got < (int)sizeof s_buf - 1 && millis() - t0 < NET_HTTP_MS && !web_over()) {
        int k = recv(fd, s_buf + got, sizeof s_buf - 1 - (size_t)got, 0);
        if (k == 0) {
            closed = true;
            break;
        }
        if (k < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            break;
        }
        got += k;
        nc_http_parse(s_buf, got, &h);
        if (h.hdr_end) {                         /* a redirect's head is all it takes; a 200's page, its start */
            int body = got - h.hdr_end;
            if (h.code != 200 || (h.clen >= 0 && body >= h.clen) || body >= 1024) break;
            s_buf[got] = 0;
            if (nc_probe_verdict(p.kind, &h, s_buf + h.hdr_end, body, 0) == NC_INET) break;   /* the page itself: enough */
        }
    }
    close(fd);
    s_buf[got] = 0;
    nc_http_parse(s_buf, got, &h);
    int v = NC_NONE;
    if (!s_abort) {
        const char *body = h.hdr_end ? s_buf + h.hdr_end : "";
        int bl = h.hdr_end ? got - h.hdr_end : 0;
        v = nc_probe_verdict(p.kind, &h, body, bl, closed);
        if (v == NC_PORTAL) {
            if (h.loc[0]) nc_url_host(h.loc, host, hcap);
            if (!host[0]) nc_body_host(body, host, hcap);
        } else if (v == NC_NONE) {
            if (h.code && h.code != 200) snprintf(why, (size_t)wcap, "web error %d", h.code);
            else snprintf(why, (size_t)wcap, "%s", h.code ? "the page broke off" : got ? "not a web answer" : "no page came back");
            *mute = !got || h.code == 200;
        }
    }
    memset(s_buf, 0, sizeof s_buf);               /* nothing of the page is kept */
    return v;
}

/* The network heard again, before anything is sent: on its channel, the sniffer on and the BLE scan still, until a
 * beacon (or a probe response) of its own comes in. c: as it is heard now. false: none in the time it has (it is out
 * of reach, or on the move too faint by now to get anywhere), or a stop. */
static bool hear(nc_seen_t *c)
{
    nc_limits_t l;
    limits(&l);
    s_ble = NET_BLE_NONE;
    if (!net_host_tune(nc_seen_ch(c))) return false;
    const uint32_t t0 = millis();
    while (!stop_now()) {
        portENTER_CRITICAL(&s_mux);
        const int i = nc_heard_since(s_seen, NET_SEEN_N, c->b.bssid, t0);
        if (i >= 0) *c = s_seen[i];
        portEXIT_CRITICAL(&s_mux);
        if (i >= 0) return s_one || !l.whole || c->rssi >= s_ask.min_rssi - NET_FAINT_DB;
#ifdef NET_BENCH
        if (unreal(*c) && (s_kind & 1) && millis() - t0 > 100) return true;
#endif
        if (!left(NC_HEAR, t0)) return false;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return false;
}

/* A join begins with a look of the driver's own for the network: on the channel it is given, 120 ms unless told
 * otherwise, then on every other one for some 8 s. A beacon or two lost, and the rest of a try is spent elsewhere:
 * NC_JOIN_LOOK there instead (the look is over as soon as the network is heard). The driver refuses this while it is
 * stopped, or at a join. */
static void look_longer(void)
{
    wifi_scan_default_params_t p;
    memset(&p, 0, sizeof p);
    p.scan_time.active.max = NC_JOIN_LOOK;
    p.scan_time.passive = NC_JOIN_LOOK;
    const esp_err_t e = esp_wifi_set_scan_parameters(&p);
    if (e != ESP_OK && e != ESP_FAIL) Serial.printf("[NET] the look stays short: %x\n", (unsigned)e);   /* (_FAIL: stopped) */
}

/* A join to the network in wc begun; else false, and why names the step of our own that failed ("" a stop). clean: what is
 * under way is ended first. So is a join found under way here: the Arduino core answers the first failed join since
 * the start with one of its own (a silent try that we end counts as failed), and while it is at that the driver
 * takes no settings. */
static bool join_begin(wifi_config_t *wc, esp_netif_t *nif, const uint8_t *fresh, bool clean, char *why, int wcap)
{
    const char *step = "";
    esp_err_t e = ESP_FAIL;
    for (int k = clean ? 1 : 0; k < 4; ++k) {
        if (k) {
            esp_wifi_disconnect();
            vTaskDelay(pdMS_TO_TICKS(100));
            if (stop_now()) return false;
        }
        step = "radio setup";
        e = esp_wifi_set_config(WIFI_IF_STA, wc);
        if (e == ESP_ERR_WIFI_STATE) continue;
        if (e != ESP_OK) break;
        look_longer();
        s_reason = 0;
        xEventGroupClearBits(s_ev, B_ALL);
        step = "radio";
        e = esp_wifi_connect();
        if (e == ESP_ERR_WIFI_NOT_STARTED) {      /* the scan's sniffer runs with the driver stopped */
            step = "start";
            e = esp_wifi_start();
            if (e != ESP_OK) break;
            xEventGroupWaitBits(s_ev, B_START, pdFALSE, pdFALSE, pdMS_TO_TICKS(500));
            if (!set_addr(nif, fresh, why, wcap)) {   /* still this join's, as the interface started */
                s_failMac = true;
                return false;
            }
            net_host_listen();
            look_longer();
            xEventGroupClearBits(s_ev, B_CONN | B_DISC | B_IP);
            step = "radio";
            e = esp_wifi_connect();
        }
        if (e != ESP_ERR_WIFI_CONN) break;
    }
    if (e == ESP_OK) return true;
    snprintf(why, (size_t)wcap, "%s: %x", step, (unsigned)e);
    return false;
}

/* Onto the network in wc: true once it took us in, else false and why in words (nojoin: the network's doing, or
 * we drove past it; else a step of our own, or a stop). As many tries as the check has time for (nc_join_again). A
 * moment before each after the first: a try that failed at once may have the core's own join on its way (join_begin).
 * The BLE scan stands still as each try begins and is back once we are on, or after NC_OFF_MS (net_loop). */
static bool join(wifi_config_t *wc, esp_netif_t *nif, const uint8_t *fresh, char *why, int wcap, bool *nojoin)
{
    const uint32_t t0 = millis();
    *nojoin = false;
    for (;;) {
        s_try = s_try + 1;
        if (s_try > 1) {
            s_ble = NET_BLE_SMALL;
            vTaskDelay(pdMS_TO_TICKS(200));
        }
        s_ble = NET_BLE_NONE;
        if (!join_begin(wc, nif, fresh, s_try > 1, why, wcap)) return false;
        const EventBits_t b = wait_bits(B_CONN | B_DISC, NC_JOIN, millis());
        if (s_abort) return false;
        if (b & B_CONN) {
            s_ble = NET_BLE_SMALL;
            return true;
        }
        const unsigned reason = b & B_DISC ? s_reason : 0;
        nc_limits_t l;
        limits(&l);
        if (!nc_join_again(&l, reason, s_try, millis() - t0)) {
            if (nc_join_no(reason) || !cut(why, wcap)) nc_join_why(reason, why, wcap);
            *nojoin = true;
            return false;
        }
    }
}

/* Listen for c, join it and ask for the pages: the result, and what went wrong in words (why, 20 characters at
 * most: NETRES); NC_NONE: no result, why names the step of our own that failed ("" cut short). *did: what leave()
 * has to undo. */
enum { DID_NOTHING, DID_ADDR, DID_JOIN };
static int run(nc_seen_t &c, esp_netif_t *nif, char *why, int wcap, char *host, int hcap, bool *dh, int *did)
{
    *did = DID_NOTHING;
    if (stop_now()) return NC_NONE;
    const uint32_t th = millis();
    const bool heard = hear(&c);
    s_tHear = millis() - th;
    if (s_abort) return NC_NONE;
    if (!heard) {
        if (!cut(why, wcap)) nc_join_why(0, why, wcap);
        return NC_NOJOIN;
    }
    wifi_mode_t m = WIFI_MODE_NULL;
    esp_wifi_get_mode(&m);
    if (m != WIFI_MODE_STA && m != WIFI_MODE_APSTA) {
        esp_err_t e = esp_wifi_set_mode(WIFI_MODE_STA);
        if (e != ESP_OK) {
            snprintf(why, (size_t)wcap, "mode: %x", (unsigned)e);
            return NC_NONE;
        }
    }
    uint8_t fresh[6];
    mac_privacy_fresh(fresh);
    *did = DID_ADDR;
    if (!set_addr(nif, fresh, why, wcap)) {
        s_failMac = true;
        return NC_NONE;
    }
    net_host_listen();                            /* (the station was stopped and started to take it) */
    uint8_t rnd[18];
    char name[NC_NAME_CAP];
    esp_fill_random(rnd, sizeof rnd);
    nc_join_name(rnd, name);
    const char *hn = NULL;
    if (esp_netif_set_hostname(nif, name) != ESP_OK || esp_netif_get_hostname(nif, &hn) != ESP_OK || !hn || strcmp(hn, name)) {
        snprintf(why, (size_t)wcap, "hostname kept");
        return NC_NONE;
    }
    esp_netif_dhcpc_start(nif);                   /* (already started: fine) */
    wifi_config_t wc;
    memset(&wc, 0, sizeof wc);
    memcpy(wc.sta.ssid, c.b.ssid, c.b.ssid_len);
    memcpy(wc.sta.bssid, c.b.bssid, 6);
    wc.sta.bssid_set = true;
    wc.sta.channel = nc_seen_ch(&c);
    wc.sta.scan_method = WIFI_FAST_SCAN;
    wc.sta.threshold.authmode = WIFI_AUTH_OPEN;
    for (int round = 0;; ++round) {
        uint32_t t0 = millis();
        bool nojoin;
        s_st = ST_JOIN;
        s_joining = true;
        *did = DID_JOIN;                          /* (leave() ends whatever may be under way, the core's too) */
        const bool on = join(&wc, nif, fresh, why, wcap, &nojoin);
        s_joining = false;
        s_tJoin += millis() - t0;
        if (!on) return nojoin && !s_abort ? NC_NOJOIN : NC_NONE;
        s_st = ST_DHCP;
        t0 = millis();
        const EventBits_t b = wait_bits(B_IP | B_DISC, NC_ADDR, t0);
        s_tAddr += millis() - t0;
        if (s_abort) return NC_NONE;
        if (b & B_IP) break;
        if (cut(why, wcap)) return NC_NOJOIN;     /* on the move: it is behind us, whatever it was about to say */
        if (!(b & B_DISC)) {
            snprintf(why, (size_t)wcap, "gave no address");
            return NC_NODHCP;
        }
        if (round || s_try >= NC_JOIN_TRIES) {    /* put off again: it does not want us */
            snprintf(why, (size_t)wcap, "dropped us (%u)", (unsigned)s_reason);
            return NC_NODHCP;
        }
    }
    s_webMs = millis();
    uint32_t dns[2];
    const int ndns = dns_servers(nif, dns);
    int8_t got[NC_PROBES];
    memset(got, -1, sizeof got);
    char why1[24] = "";
    bool mute = false;
    for (int k; (k = nc_probe_next(got)) >= 0 && !web_over();) {
        char w[24] = "";
        got[k] = (int8_t)probe(k_probes[k], dns, ndns, host, hcap, w, sizeof w, dh, &mute);
        if (!why1[0]) strlcpy(why1, w, sizeof why1);
    }
    mute = mute || nc_probe_next(got) >= 0;       /* (the time was over with a page still to ask for) */
    s_tWeb = millis() - s_webMs;
    if (s_abort) return NC_NONE;
    const int v = nc_probes_say(got);
    if (v != NC_NONE) return v;
    if (*dh) {
        snprintf(why, (size_t)wcap, "sent no page");
        return NC_PORTAL;
    }
    const bool gone = xEventGroupGetBits(s_ev) & B_DISC;
    if ((mute || gone) && cut(why, wcap)) return NC_NOJOIN;   /* on the move a silence is no answer of the network's */
    if (gone) snprintf(why, (size_t)wcap, "dropped us (%u)", (unsigned)s_reason);
    else if (got[NC_PROBE_G] == NC_INET) snprintf(why, (size_t)wcap, "only google answers");
    else snprintf(why, (size_t)wcap, "%s", why1);
    return NC_NOUPLINK;
}

/* Off the network: the lease given back while still joined, no network left to join again (the
 * Arduino core retries a first failed join once by itself: it finds no name), its own address back. */
static void leave(esp_netif_t *nif, int did)
{
    if (did == DID_NOTHING) return;               /* (not heard any more: the station is as it was) */
    wifi_config_t z;
    memset(&z, 0, sizeof z);
    s_ble = NET_BLE_SMALL;
    if (did == DID_JOIN) {
        wifi_ap_record_t ap;
        bool up = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
        if (up && (xEventGroupGetBits(s_ev) & B_IP)) {
            esp_netif_dhcpc_stop(nif);            /* DHCPRELEASE */
            vTaskDelay(pdMS_TO_TICKS(30));
        }
        for (int t = 0; t < 3; ++t) {
            xEventGroupClearBits(s_ev, B_DISC | B_CONN);
            esp_wifi_disconnect();
            if (up) xEventGroupWaitBits(s_ev, B_DISC, pdFALSE, pdFALSE, pdMS_TO_TICKS(1000));
            esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &z);
            vTaskDelay(pdMS_TO_TICKS(t ? 300 : 150));
            up = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
            if (e == ESP_OK && !up && !(xEventGroupGetBits(s_ev) & B_CONN)) break;
        }
    } else {
        esp_wifi_set_config(WIFI_IF_STA, &z);
    }
    uint8_t own[6];
    mac_privacy_sta(own);
    char w[24];
    if (!set_addr(nif, own, w, sizeof w)) set_err(w);
    esp_netif_set_hostname(nif, "");              /* that name was this join's */
    esp_netif_dhcpc_start(nif);                   /* ready for the next join */
}

static void check(nc_seen_t c, bool one)
{
    uint32_t t0 = millis();
    s_abort = false;
    s_cur = c;
#ifdef NET_BENCH
    if (unreal(c)) s_kind = (uint8_t)(s_kind + 1) & 3;
#endif
    s_one = one;
    s_curOn = true;
    s_try = 0;
    s_took = 0;
    s_tHear = s_tJoin = s_tAddr = s_tWeb = 0;
    s_failMac = false;
    s_st = ST_JOIN;
    s_ble = NET_BLE_NONE;
    s_want = true;                                /* loop() stops the hop and hands the radio over */
    while (!s_have && millis() - t0 < 1500 && !stop_now()) vTaskDelay(pdMS_TO_TICKS(10));
    esp_netif_t *nif = sta_netif();
    if (!s_have || stop_now() || !nif) {
        s_want = false;
        s_curOn = false;
        s_st = ST_IDLE;
        if (!nif) {
            set_err("no station");
            s_failMs = ms_stamp(millis());
        }
        return;
    }
    s_allMs = millis();
    int res = NC_NONE, did = DID_NOTHING;
    char why[24] = "", host[65] = "";
    bool dh = false;
    res = run(c, nif, why, sizeof why, host, sizeof host, &dh, &did);
    leave(nif, did);
    s_want = false;                               /* loop() gives the radio back to the scan */
    const uint32_t took = s_took = millis() - s_allMs;
    const int tries = s_try;
    s_curOn = false;                              /* (before its result goes out: no NETST names it after that) */
    s_st = ST_IDLE;
    s_try = 0;
    if (s_abort) res = NC_NONE;                   /* cut short: tried again later, nothing said */
    else if (one) {                               /* the press is answered, with a result or our own failure */
        memcpy(s_oneB, c.b.bssid, 6);
        s_oneMs = ms_stamp(millis());
    }
    if (res != NC_NONE) {
        portENTER_CRITICAL(&s_mux);
        if (nc_cut(res, why)) nc_ck_past(&s_ck, &c.b, millis());
        else nc_ck_put(&s_ck, &c.b, millis(), res);
        s_err[0] = 0;
        portEXIT_CRITICAL(&s_mux);
        s_failMs = 0;
        s_nChecks = s_nChecks + 1;
        ResLine r;
        int n = nc_res_line(r.text, sizeof r.text, &c, res, host, took, why, dh, tries);
        r.n = (uint8_t)n;
        if (n && s_resq && !unreal(c)) xQueueSend(s_resq, &r, 0);
        Serial.printf("[NET] %s in %lu ms: heard %lu, join %lu (%d), address %lu, web %lu%s%s\n", nc_res_name(res),
                      (unsigned long)took, (unsigned long)s_tHear, (unsigned long)s_tJoin, tries, (unsigned long)s_tAddr,
                      (unsigned long)s_tWeb, why[0] ? ": " : "", why);
    } else if (!s_abort && why[0]) {              /* a step of our own: not the network's doing, and not told as that */
        set_err(why);
        s_failMs = ms_stamp(millis());
        Serial.printf("[NET] no check: %s\n", why);
    } else {
        Serial.printf("[NET] cut short after %lu ms\n", (unsigned long)took);
    }
}

static void net_task(void *)
{
    uint32_t endMs = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(200));
#ifdef NET_BENCH
        bench_put();
#endif
        uint32_t now = millis();
        if (!checking()) {
            s_st = net_listening() ? ST_LISTEN : ST_OFF;
            continue;
        }
        uint8_t ob[6];
        bool one = one_asked(ob);                 /* a person pressed it: now, whatever its signal or its last check */
        const bool failed = s_failMs && now - s_failMs < NET_FAIL_MS;
        if (failed && !one) {
            s_st = s_failMac ? ST_MAC : ST_FAULT;
            continue;
        }
        if (!net_host_may_check()) {
            s_st = ST_BUSY;
            continue;
        }
        const bool turn = asked(LINK_NET_F_CHECK) && !failed &&
                          !(endMs && now - endMs < nc_gap(s_took, asked(LINK_NET_F_SIDE)));   /* (the scan has had its own) */
        nc_seen_t c;
        int i = -1;
        nc_limits_t l;
        nc_limits(s_ask.speed, asked(LINK_NET_F_SIDE), 0, &l);
        int minr = s_ask.min_rssi;
        uint32_t retry = retry_ms();
        portENTER_CRITICAL(&s_mux);
        if (one) i = nc_one(s_seen, NET_SEEN_N, ob, now, NET_ONE_MS);
        one = i >= 0;
        if (!one && turn) i = nc_pick(s_seen, NET_SEEN_N, &s_ck, now, minr, retry, l.fresh);
        if (i >= 0) c = s_seen[i];
        portEXIT_CRITICAL(&s_mux);
        if (i < 0) {
            s_st = ST_IDLE;
            continue;
        }
        check(c, one);
        endMs = millis();
    }
}

/* ------------------------------------------------------------ loop() */
/* The BLE scan while a check has the radio: as the check asks, still for NC_OFF_MS at most at a time, whatever the
 * check is waiting for; all of it again after. */
static void ble_share(void)
{
    static uint8_t is = NET_BLE_ALL;
    static uint32_t offMs;
    const uint32_t now = millis();
    if (s_have && s_ble == NET_BLE_NONE && is == NET_BLE_NONE && now - offMs >= NC_OFF_MS) s_ble = NET_BLE_SMALL;
    const uint8_t want = s_have ? s_ble : NET_BLE_ALL;
    bench_say(want);
    if (want == is) return;
    if (want == NET_BLE_NONE) offMs = now;
    is = want;
    net_host_ble(want);
}

static void send_st(uint32_t now)
{
    int open = 0, due = 0;
    char err[24];
    int minr = s_ask.min_rssi;
    uint32_t retry = retry_ms();
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < NET_SEEN_N; ++i) {
        const nc_seen_t &s = s_seen[i];
        if (!s.ms || s.b.hidden || now - s.ms >= NET_TELL_MS) continue;
        ++open;
        if (nc_checkable(&s, &s_ck, now, minr, retry, NC_FRESH_MS)) ++due;
    }
    strlcpy(err, s_err, sizeof err);
    portEXIT_CRITICAL(&s_mux);
    char line[LINK_PAYLOAD_MAX + 1];
    int n = nc_st_line(line, sizeof line, k_st[s_st], s_curOn && !unreal(s_cur) ? &s_cur : NULL, s_nChecks, open, due, err,
                       s_st == ST_JOIN ? s_try : 0);
    if (n) net_host_line(LINK_LINE_NETST, line, n);
}

void net_loop(void)
{
    /* the radio, handed over in loop() as TALK takes it: once the hop task stands still, and never
     * while TALK, an update or SIGGEN have it (they start in loop() too, so none starts in between) */
    if (s_want && !s_have && !s_abort && net_host_may_check() && net_host_hop_parked()) {
        net_host_take();
        s_have = true;
    }
    if (!s_want && s_have) {
        net_host_give();
        s_have = false;
    }
    ble_share();
    ResLine r;
    while (s_resq && xQueueReceive(s_resq, &r, 0) == pdTRUE) net_host_line(LINK_LINE_NETRES, r.text, r.n);
    static uint8_t s_stWas = 0xff, s_tryWas;
    static uint32_t s_stMs;
    if (!net_listening()) {
        s_stWas = 0xff;                           /* asked again: the state at once */
        return;
    }
    uint32_t now = millis();
    if (s_ask.flags & LINK_NET_F_LIST) {
        int sent = 0;
        for (int i = 0; i < NET_SEEN_N && sent < 4; ++i) {
            nc_seen_t s;
            bool due = false;
            portENTER_CRITICAL(&s_mux);
            nc_seen_t &t = s_seen[i];
            if (t.ms && !t.b.hidden && now - t.ms < NET_TELL_MS && (!t.sentMs || now - t.sentMs >= NET_TELL_MS)) {
                t.sentMs = now ? now : 1;
                s = t;
                due = true;
            }
            portEXIT_CRITICAL(&s_mux);
            if (!due || unreal(s)) continue;
            char line[LINK_PAYLOAD_MAX + 1];
            int n = nc_seen_line(line, sizeof line, &s);
            if (n) {
                net_host_line(LINK_LINE_NETSEEN, line, n);
                ++sent;
            }
        }
    }
    uint8_t st = s_st, tr = s_try;
    if (st != s_stWas || (st == ST_JOIN && tr != s_tryWas) || now - s_stMs >= NET_ST_MS) {
        s_stWas = st;
        s_tryWas = tr;
        s_stMs = now;
        send_st(now);
    }
}

void net_begin(void)
{
    s_ev = xEventGroupCreate();
    s_resq = xQueueCreate(4, sizeof(ResLine));
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL, NULL);
    WiFi.setAutoReconnect(false);                 /* a network lost stays lost: no join but the check's */
    xTaskCreate(net_task, "net", 8192, NULL, 1, NULL);
}
