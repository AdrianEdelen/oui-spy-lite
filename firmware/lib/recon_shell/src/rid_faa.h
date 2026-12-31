/**
 * rid_faa.h - who made a Remote ID drone, looked up by the Recon itself.
 *
 * With FAA LOOKUP on (SETTINGS > REMOTE ID, NVS "ridfaa"/"auto", on by
 * default) every drone serial heard is looked up once, over the Recon's own
 * Wi-Fi (the network set in SETTINGS > WI-FI; the mesh lends the radio for a
 * short burst, as for map tiles):
 *   1. the home dashboard (the tile server's host): POST /api/drones/<mac>/faa,
 *      which caches the record and shares it;
 *   2. else the FAA's public UAS DOC registry (uasdoc.faa.gov), as the phone
 *      app and the dashboard's drones.py do: a cookie from /listdocs, then
 *      /api/v1/serialNumbers?findBy=serialNumber.
 * A failure is tried again after 10 minutes; a serial with no record is
 * "NOT LISTED". One lookup at a time. Answers (found and not listed) are kept
 * in NVS ("ridfaa", the last 64), so a drone seen before is known at once after
 * a restart; each known one is told to the phone (an FAA line) once a boot,
 * when it is first heard with a phone or USB there to hear it.
 *
 * Console: faa                 FAA {"auto":1,"found":n,"missing":n,"wait":n,"fail":n}
 *          faa list            every record kept, paced to the link that asked (rb_pace.h):
 *                              FAA {"serial","state","make","model","status","mac"} ...,
 *                              OK faa list <n> (the phone app asks it each time it links)
 *          faa auto 0|1        the switch (the phone app's FAA ID switch can send it)
 *          faa <serial> [mac]  look one up now
 *          faaput <serial> found|missing [make|model|status]
 *                              an answer the phone got: kept here too (the card, NVS)
 * The card (/sd/faa.txt) keeps every answer; a serial older than the 64 in NVS
 * is found there when it is heard again.
 */
#pragma once

#include <Arduino.h>

enum { FAA_NONE, FAA_WAIT, FAA_FOUND, FAA_MISSING, FAA_FAIL };

struct FaaRec {
    char serial[24];
    char mac[18];
    uint8_t state;            /* FAA_* */
    char make[24];
    char model[32];
    char status[16];
    uint32_t ms;              /* when it was asked / answered */
    bool told;                /* its FAA line sent this boot */
};

bool faa_auto(void);
void faa_set_auto(bool on);
void faa_seen(const char *serial, const char *mac);   /* a drone heard: look it up when auto is on */
void faa_request(const char *serial, const char *mac); /* look it up now, auto or not */
const FaaRec *faa_get(const char *serial);             /* nullptr = never asked */
int faa_count(int state);
void faa_service(void);                                /* the shell's service tick */
bool faa_console(const String &verb, const String &rest);
