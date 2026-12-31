#pragma once
/**
 * freedriver.h - FREEDRIVER on the S3: the open networks the C5 hears and what its checks find of them
 * (link_proto.h LINK_SCAN_NET: INTERNET, PORTAL, NO UPLINK, NO JOIN, NO DHCP; or what a beacon's
 * Interworking element says), kept for the screen (app_freedriver.cpp) and told to the phone. The
 * check is the C5's, and runs only while its switch is on (off at every start).
 *
 * The C5 is asked every second while the screen is up, the app's page is open (`net look`) or the check
 * is on (a list of open networks, which only listens), the check's flag only while the switch is on and
 * no module has the C5 for itself (FDW_*: TALK, a capture, a hunt, SIGGEN, FPV, the SDR, an update; the
 * Detector, Sky Spy, a wardrive and a mode with no role of its own share it with the checks). With none of
 * those three it does nothing of this at all. Each ask says how fast we move (gpsMotion): on the move a
 * check is short, or it would still be at a network a street back (netcheck_core.h nc_limits).
 * One network's CHECK NOW (`net one`) asks for that one alone, with the switch on or off: a person's press,
 * until its result is in, or 20 s with the C5 not getting to it. The switch turned on makes every network
 * due again.
 * A C5 whose scanner is from before FREEDRIVER (its STAT does not say "net") is asked nothing: the screen
 * and the app say that this needs newer C5 firmware, and the check's switch stays off.
 *
 * Console (USB and the phone):
 *   net                       NETST {...}
 *   net on|off                the check's switch (off at every start), then NETST; on an older C5: ERR
 *   net rssi <dBm>            check only networks at least this loud (-40 .. -95; 75 means -75), kept
 *   net retry <min>           check a network again only this long after (1 .. 1440 minutes), kept
 *   net list                  every network checked or named by its beacon, as NET lines, paced, then
 *                             NETDONE {"n":<lines>}
 *   net look <s>              the app's page is open: list what is heard for s seconds (60 at most, 0
 *                             stops), the check's switch left as it is, then NETST
 *   net one <bssid>           check that one now, the switch on or off (its page's CHECK NOW), whatever its
 *                             signal; it has to be heard
 *   net again <bssid>         due for a check again, at the next chance while the check is on
 *   net forget                forget every network and check (here and on the C5)
 *   net log                   the last checks, one NETLOG line each, no names: the result, why, how long, the
 *                             signal, the channel, the tries to join, how long ago (for the bench)
 * Lines:
 *   NET {"mac","ssid","ch","rssi","res":"inet|portal|nouplink|nojoin|nodhcp|","adv":"portal|unsure|",
 *        "ant","host","why","ms","tries","dh","last","lastage","lat","lon","age","seen"}   each check's result
 *        as it comes, and each network whose beacon names a portal ("portal") or does not vouch for the
 *        internet ("unsure": its Internet bit 0, the standard's "unspecified") when first heard ("res":"",
 *        "adv" set); to an app that looks (`net look`) every open network heard, checked or not: those heard
 *        now as it begins to, then each as the C5 tells of it (10 s apart at most); lat/lon where it was
 *        checked (or heard loudest), only with a fix; age: how many seconds ago it was checked (or last
 *        heard), so no clock is needed here; seen: how many ago it was last heard, not there when it never
 *        was; last ("nojoin" or "nodhcp", "why" its reason), lastage: a check since then that did not get
 *        onto the network, which does not undo what was found there ("why":"drove past it" or "no answer in
 *        time": that try was cut short, on the move; with "res":"" it is the only one there was)
 *   NETST {"on","st":"off|idle|join|dhcp|dns|http|busy|mac|fault|silent|old|noc5","who","ssid","mac","try","n",
 *          "inet","portal","fail","open","rssi","retry","err"}   on `net`, each switch, each change of state, of
 *          who has the C5, of the network being checked or of the try to join it (a second apart at most), and
 *          every 10 s while the check is on or the app looks; to an app that looks, as "open" (how many networks
 *          are heard now, as the screen counts them) changes too, 3 s apart at most. ssid, mac: the network
 *          being checked, try: which try to join it, 1 up (a check of one alone can run with "on":0); inet,
 *          portal, fail: the networks so found, one of several access points once. old: the C5's scanner
 *          is from before FREEDRIVER; silent: it has it and does not answer; busy: a module has it for itself,
 *          noc5: no scanner runs on it, and who (in those two alone) says whose it is: talk, talkapp (the
 *          app's talk page), siggen, pcap, fox, skyspy (it follows a drone), fpv, sdr, update, "" nobody's known;
 *          mac, fault: a step of the C5's own failed ("err" says which), not the network: no checks for a minute
 */
#include <stddef.h>
#include <stdint.h>

#include <WString.h>

#define FREEDRIVER_ROWS 96

typedef struct {
    uint8_t b[6];
    char ssid[33];        /* as heard, bytes outside printable ASCII as '?' */
    uint8_t ch;
    int8_t rssi;          /* the last heard */
    int8_t best;          /* the loudest */
    int16_t iw;           /* the Interworking element's options octet, -1 none */
    uint8_t res;          /* NC_* of the last check that told anything (netcheck_core.h nc_tells_less), NC_NONE none */
    uint8_t last;         /* NC_NOJOIN or NC_NODHCP: a check since then did not get onto it (why, lastMs), else NC_NONE;
                           * one cut short on the move (nc_cut) is only ever this, never res */
    uint8_t dh;           /* its DNS answered a public name with a local address */
    uint8_t told;         /* what the phone was last told: 1 + res, or 0x80 the beacon's word */
    char host[65];        /* a portal's host */
    char why[24];         /* what went wrong, in words */
    uint32_t seenMs;      /* last heard (0 never: a result alone) */
    uint32_t checkMs;     /* when res was found, 0 never */
    uint32_t lastMs;      /* when last was */
    uint32_t took;        /* how long the check took, ms */
    uint8_t tries;        /* ... and how many tries its join took, 0 not said */
    bool found;           /* its internet was told of (freedriver_finds) */
    bool due;             /* heard, and an app that looks to be told so */
    bool fix;             /* lat, lon: where it was checked, else where it was heard loudest */
    double lat, lon;
} freedriver_row_t;

/* When it was last heard or checked. */
static inline uint32_t freedriver_newest(const freedriver_row_t *r)
{
    return r->checkMs && (int32_t)(r->checkMs - r->seenMs) > 0 ? r->checkMs : r->seenMs;
}

/* Who has the C5 for itself, so that no check can run (c5_coscan.cpp c5_user). */
enum { FDW_NONE, FDW_TALK, FDW_TALK_APP, FDW_SIGGEN, FDW_PCAP, FDW_FOX, FDW_SKYSPY, FDW_FPV, FDW_SDR, FDW_UPDATE, FDW_N };
const char *freedriver_who_name(uint8_t who);                     /* "TALK", "THE SDR", "AN UPDATE", ... "" nobody known */

void freedriver_tick(bool scanner, uint8_t role, uint8_t who = FDW_NONE);   /* c5_coscan.cpp: every pass */
void freedriver_line(uint8_t kind, const char *text, int len);   /* c5_coscan.cpp: NETSEEN, NETRES, NETST */
void freedriver_c5(bool has);                                     /* c5_coscan.cpp: each STAT, whether the scanner has FREEDRIVER */
bool freedriver_console(const String &verb, const String &rest);

/* The screen's side */
bool freedriver_open(void);                /* the screen is up (app_freedriver.cpp; rb_mcp.cpp asks) */
bool freedriver_shows_live(void);          /* ... on its first page, whose live part says each result large */
void freedriver_screen(bool open);         /* it opened or closed: the C5 lists open networks while it is up */
bool freedriver_old(void);                 /* the C5's scanner is from before FREEDRIVER: nothing here can work */
bool freedriver_on(void);                  /* the check's switch */
void freedriver_set(bool on);              /* (not on an older scanner: it stays off) */
int freedriver_min_rssi(void);             /* dBm, -40 .. -95 */
void freedriver_set_min_rssi(int dbm);
int freedriver_retry_min(void);            /* minutes, 1 .. 1440 */
void freedriver_set_retry_min(int m);
void freedriver_again(const uint8_t *bssid);
void freedriver_again_all(void);           /* every network due again, what was found kept until it is checked */
void freedriver_forget(void);              /* every network and check forgotten */
/* A person's press: check this one now, the switch on or off. freedriver_asked: it was pressed and has no
 * answer yet. freedriver_missed: pressed, and nothing came of it, for a few seconds: "NOT HEARD" (the C5
 * never got to it), "C5 FAULT" (a step of the C5's own failed: freedriver_live's fault says which), else "".
 * freedriver_unready: why a press would do nothing now, the C5 not being free for it ("C5: TALK"), "" it would. */
void freedriver_one(const uint8_t *bssid);
bool freedriver_asked(const uint8_t *bssid);
const char *freedriver_missed(const uint8_t *bssid);
const char *freedriver_unready(void);
/* The access point to check for this one's network: itself while it is heard, else the loudest heard of its
 * name near it, NULL none is heard now. */
const freedriver_row_t *freedriver_hear(const freedriver_row_t *r);
/* The networks in the screen's order, the access points of one name near each other as one (netcheck_core.h
 * nc_one_net), told by the one that got furthest: INTERNET first, then portals, no uplink, no lease, no
 * join, those not checked yet; within each, those heard now, the strongest first (in steps of 8 dB, so two
 * alike do not change places at every beacon), then the nearest, then the newest. Made again every 2 s at
 * most (a list that jumped about under a finger would be no use). */
typedef struct {
    const freedriver_row_t *r;             /* the one that speaks for them */
    uint8_t n;                             /* how many access points there are */
    bool heard;                            /* one of them is heard now, the loudest at rssi */
    int8_t rssi;
} freedriver_net_t;
int freedriver_count(void);
const freedriver_net_t *freedriver_net(int i);
const freedriver_row_t *freedriver_at(int slot);   /* each access point, as they are kept, from 0 up, NULL past the last:
                                                      one stays in its slot for as long as it is kept (the map's marks) */
const freedriver_row_t *freedriver_by(const uint8_t *bssid);   /* that one's, NULL not kept */
uint32_t freedriver_gen(void);             /* changes with any row */
bool freedriver_heard(const freedriver_row_t *r);  /* heard in the last 15 s */
/* Metres from here to its place, < 0 not known; *here (may be NULL): no further than the fix can tell apart. */
float freedriver_dist(const freedriver_row_t *r, bool *here);
/* What the check does now, as the screen's header says it ("CHECK OFF", "LOOKING", "C5: FOXHUNTER", "UPDATE
 * THE C5", ...: 13 characters at most), with its colour; *busy true while a check runs. */
const char *freedriver_state(uint16_t *col, bool *busy);
bool freedriver_checking_is(const uint8_t *bssid);   /* that one is being checked now */
bool freedriver_checking_net(const freedriver_row_t *r);   /* ... it, or another access point of its network */
int freedriver_open_heard(void);           /* open networks heard in the last 10 s (the C5's count; 0 while it is not asked) */
/* The same for the screen's live part, step by step. */
enum {
    FDL_OFF,                               /* the check is off, nothing pressed */
    FDL_LOOK,                              /* on, between checks; r: the one pressed, when it is next */
    FDL_JOIN, FDL_ADDR, FDL_WEB,           /* connecting to r, waiting for an address, loading a page */
    FDL_DONE,                              /* r's result just came in (12 s, or until the next begins) */
    FDL_PAUSED,                            /* a module has the C5 for itself: who */
    FDL_NOC5, FDL_SILENT, FDL_OLD,         /* no scanner on the C5 (who has it, if any), one that does not answer, one too old */
    FDL_FAULT,                             /* a step of the C5's own failed (fault): no checks for a minute, but a press */
};
typedef struct {
    uint8_t at;                            /* FDL_* */
    uint8_t tries;                         /* JOIN: which try (1 ..) */
    uint8_t res;                           /* DONE: what came of it (NC_*) */
    bool cut;                              /* ... no answer of the network's: that check was cut short on the move (its why) ... */
    uint8_t got;                           /* ... at this step (0 connecting, 1 the address, 2 the pages) */
    uint8_t who;                           /* PAUSED, NOC5: whose the C5 is (FDW_*), FDW_NONE not known */
    const freedriver_row_t *r;             /* the network: always in JOIN, ADDR, WEB and DONE */
    const char *fault;                     /* FAULT: which step, in the C5's words */
} freedriver_live_t;
void freedriver_live(freedriver_live_t *l);
void freedriver_tally(int *checked, int *inet);    /* networks (as above) checked, and those whose internet works */
/* A count of the networks found to reach the internet, each once by its name here (feedback.cpp plays a
 * notice when it grows); *last the newest. */
uint32_t freedriver_finds(const freedriver_row_t **last);
