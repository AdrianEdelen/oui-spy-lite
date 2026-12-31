/*
 * sense_store.c - the mesh sensors a board hears, for its screen (sense_store.h).
 */
#include "sense_store.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "sense_core.h"

#if defined(ESP_PLATFORM)
#include "esp_heap_caps.h"
static void *store_alloc(size_t n)
{
    void *p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);   /* PSRAM where there is some */
    return p ? p : calloc(1, n);
}
#else
static void *store_alloc(size_t n) { return calloc(1, n); }
#endif

static sense_rec_t *s_rec;   /* SENSE_STORE_MAX of them, taken with the first sensor heard */
static int s_n;
static uint32_t s_gen;

/* Where key's value starts in t (after "key":), else NULL. */
static const char *val(const char *t, const char *key)
{
    char pat[20];
    size_t k = strlen(key);
    if (k + 4 > sizeof pat) return NULL;
    pat[0] = '"';
    memcpy(pat + 1, key, k);
    pat[k + 1] = '"';
    pat[k + 2] = ':';
    pat[k + 3] = 0;
    const char *p = strstr(t, pat);
    return p ? p + k + 3 : NULL;
}

/* key's number, NAN when it is not there or not a finite number. */
static float num(const char *t, const char *key)
{
    const char *p = val(t, key);
    if (!p) return NAN;
    char *e;
    double d = strtod(p, &e);
    if (e == p || !isfinite(d)) return NAN;
    return (float)d;
}

/* key's string into out (cap with its NUL); 0 when it is not there as a string. */
static int str(const char *t, const char *key, char *out, size_t cap)
{
    const char *p = val(t, key);
    if (!p || *p != '"' || cap < 2) return 0;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < cap) out[i++] = *p++;
    out[i] = 0;
    return 1;
}

static const char *skip(const char *p)
{
    while (*p == ' ') p++;
    return p;
}

/* "tg":[[x,y,v],...]: up to max people, each its three numbers; one not whole ends the list. */
static int targets(const char *t, float out[][3], int max)
{
    const char *p = val(t, "tg");
    if (!p) return 0;
    p = skip(p);
    if (*p++ != '[') return 0;
    int n = 0;
    while (n < max) {
        p = skip(p);
        if (*p == ',') p = skip(p + 1);
        if (*p != '[') break;
        p++;
        for (int j = 0; j < 3; j++) {
            char *e;
            double d = strtod(p, &e);
            if (e == p || !isfinite(d)) return n;
            out[n][j] = (float)d;
            p = skip(e);
            if (j < 2) {
                if (*p != ',') return n;
                p++;
            }
        }
        if (*p != ']') return n;
        p++;
        n++;
    }
    return n;
}

/* Its cone as the frame says it, each part kept until said again. */
static void cone(sense_rec_t *r, const char *t)
{
    float fov = num(t, "fov"), rng = num(t, "rng"), vr = num(t, "vr");
    if (!isnan(fov) && fov > 0 && fov <= 360) r->fov = fov;
    if (!isnan(rng) && rng > 0 && rng <= 100) r->rng = rng;
    if (!isnan(vr) && vr > 0 && vr <= 100) r->vr = vr;
}

/* id's record, made (the one longest unheard making room) when there is none; NULL with no memory. */
static sense_rec_t *rec_of(const uint8_t *id, uint32_t now)
{
    if (!s_rec && !(s_rec = (sense_rec_t *)store_alloc(SENSE_STORE_MAX * sizeof *s_rec))) return NULL;
    for (int i = 0; i < s_n; i++)
        if (!memcmp(s_rec[i].id, id, 3)) return &s_rec[i];
    if (s_n == SENSE_STORE_MAX) {   /* the one longest unheard makes room, the rest keep their order */
        int old = 0;
        for (int i = 1; i < s_n; i++)
            if ((int32_t)(s_rec[i].heard_ms - s_rec[old].heard_ms) < 0) old = i;
        memmove(&s_rec[old], &s_rec[old + 1], (size_t)(s_n - old - 1) * sizeof *s_rec);
        s_n--;
    }
    sense_rec_t *r = &s_rec[s_n++];
    memset(r, 0, sizeof *r);
    memcpy(r->id, id, 3);
    r->pres = -1;
    r->n = -1;
    r->lux = -1;
    r->fov = r->rng = r->vr = NAN;
    r->hr = r->br = r->dist = NAN;
    r->since_ms = now;
    return r;
}

/* Someone there (1), nobody (0), as a frame says it at now. */
static void pres_said(sense_rec_t *r, int8_t p, uint32_t now)
{
    if (p >= 0 && p != r->pres) r->since_ms = now;   /* came or went (or said for the first time) */
    if (p >= 0) r->pres = p;
}

/* Whether its TRACK frames hold its people against its SENSE frames at now. */
static int track_holds(const sense_rec_t *r, uint32_t now)
{
    return r->track_ms && (uint32_t)(now - r->track_ms) < SENSE_TRACK_HOLD_MS;
}

int sense_store_put(const uint8_t *body, size_t len, uint32_t now)
{
    if (!body || len < SENSE_HDR + 2 || body[3] != SENSE_VER) return 0;
    const char *text = (const char *)body + SENSE_HDR;
    size_t tn = len - SENSE_HDR;
    if (tn > SENSE_TEXT_MAX || !sense_text_ok(text, tn)) return 0;
    char t[SENSE_TEXT_MAX + 1];
    memcpy(t, text, tn);
    t[tn] = 0;
    sense_rec_t *r = rec_of(body, now);
    if (!r) return 0;
    uint16_t seq = (uint16_t)(body[4] | body[5] << 8);
    if (r->sense_ms && (uint32_t)(now - r->sense_ms) < SENSE_SEQ_HOLD_MS && !sense_seq_newer(seq, r->seq) &&
        (uint16_t)(r->seq - seq) < SENSE_SEQ_BACK) {   /* late, or the same again: what was, not what is */
        r->n_late++;
        return SENSE_STORE_LATE;
    }
    r->heard_ms = now;
    r->sense_ms = now ? now : 1;
    r->n_sense++;
    r->seq = seq;
    char kind[sizeof r->kind];
    if (str(t, "kind", kind, sizeof kind)) memcpy(r->kind, kind, sizeof kind);
    if (!strcmp(r->kind,"cardputer")) {
        r->cpz.lte[0]=0;
        if(str(t,"lte",r->cpz.lte,sizeof r->cpz.lte) &&
           ((strlen(r->cpz.lte)!=16 && (strlen(r->cpz.lte)<40 || strlen(r->cpz.lte)>70 || (strlen(r->cpz.lte)-40)%6)) || strspn(r->cpz.lte,"0123456789abcdef")!=strlen(r->cpz.lte)))r->cpz.lte[0]=0;
        r->cpz.ids[0]=0;
        if (str(t,"ids",r->cpz.ids,sizeof r->cpz.ids) &&
            (strlen(r->cpz.ids)%8 || strspn(r->cpz.ids,"0123456789abcdef")!=strlen(r->cpz.ids))) r->cpz.ids[0]=0;
        r->cpz.wifi=num(t,"wifi");
        r->cpz.cpu=num(t,"cpu")/10;
        r->cpz.bat=num(t,"bat");
        r->cpz.temp=num(t,"temp")/10;
        r->cpz.rh=num(t,"rh")/10;
        r->cpz.usb=num(t,"usb");
        r->cpz.pluto=num(t,"pluto");
        r->cpz.i2c=num(t,"i2c");
        r->cpz.oak=num(t,"oak");
        r->cpz.l=num(t,"l");
        r->cpz.c=num(t,"c");
        r->cpz.r=num(t,"r");
        if (isnan(r->cpz.cpu)) r->cpz.cpu=num(t,"cpu_c");
        if (isnan(r->cpz.temp)) r->cpz.temp=num(t,"temp_c");
        if (isnan(r->cpz.rh)) r->cpz.rh=num(t,"rh_pct");
    }
    float cfg = num(t, "cfg");
    if (!isnan(cfg) && cfg != 0) {   /* its place, facing and cone (sense_core.h sense_cfg_text): the readings stay */
        cone(r, t);
        s_gen++;
        return 1;
    }

    float pres = num(t, "pres");
    int8_t said = isnan(pres) ? -1 : (int8_t)(pres != 0);
    if (!track_holds(r, now)) {   /* its people as this frame says them (else as its TRACK frames do) */
        pres_said(r, said, now);
        r->dist = num(t, "dist");
        float n = num(t, "n");
        r->n = isnan(n) || n < 0 || n > 999 ? -1 : (int16_t)n;
        r->ntg = (uint8_t)targets(t, r->tg, SENSE_STORE_TG);
        r->tg_ms = now ? now : 1;
        r->said_ms = r->tg_ms;
    } else if (said >= 0 && said == r->pres) {
        r->said_ms = now ? now : 1;   /* held back, but it agrees: still so (its TRACK frames may stop between) */
    }
    if (r->pres == 1) r->seen_ms = now;

    r->hr = num(t, "hr");
    r->br = num(t, "br");
    float lux = num(t, "lux");
    r->lux = isnan(lux) || lux < 0 || lux > 1e7f ? -1 : (int32_t)lux;
    cone(r, t);
    s_gen++;
    return 1;
}

int sense_store_track(const uint8_t *body, size_t len, uint32_t now)
{
    sense_track_t k;
    if (!sense_track_unpack(body, len, &k)) return 0;
    sense_rec_t *r = rec_of(k.id, now);
    if (!r) return 0;
    if (track_holds(r, now) && !sense_seq_newer(k.seq, r->track_seq)) {   /* a copy, or one overtaken */
        r->n_old++;
        return 0;
    }
    if (!r->kind[0]) memcpy(r->kind, "radar", 6);   /* only a radar sends them */
    if (r->track_ms && r->track_pres == 1) {        /* the gap from the last, when it said someone was there */
        uint32_t gap = now - r->track_ms;
        if (gap < 10000u) {
            r->gap_sum += gap;
            r->gap_n++;
            if (gap > r->gap_max) r->gap_max = gap;
        }
    }
    r->heard_ms = now;
    r->track_ms = now ? now : 1;
    r->track_seq = k.seq;
    r->track_pres = k.pres;
    r->n_track++;
    pres_said(r, k.pres, now);
    if (r->pres == 1) r->seen_ms = now;
    r->dist = k.dist;
    r->n = (int16_t)(k.pres ? k.n : 0);
    r->ntg = (uint8_t)(k.ntg < SENSE_STORE_TG ? k.ntg : SENSE_STORE_TG);
    for (int i = 0; i < r->ntg; i++)
        for (int j = 0; j < 3; j++) r->tg[i][j] = k.tg[i][j];
    r->tg_ms = now ? now : 1;
    r->said_ms = r->tg_ms;
    s_gen++;
    return 1;
}

void sense_store_gaps(int i, uint32_t *mean_ms, uint32_t *max_ms, uint32_t *n)
{
    *mean_ms = *max_ms = *n = 0;
    if (i < 0 || i >= s_n) return;
    sense_rec_t *r = &s_rec[i];
    *n = r->gap_n;
    *mean_ms = r->gap_n ? (r->gap_sum + r->gap_n / 2) / r->gap_n : 0;
    *max_ms = r->gap_max;
    r->gap_sum = r->gap_n = r->gap_max = 0;
}

int sense_store_count(void) { return s_n; }

const sense_rec_t *sense_store_at(int i) { return i >= 0 && i < s_n ? &s_rec[i] : NULL; }

uint32_t sense_store_gen(void) { return s_gen; }

int sense_store_live(const sense_rec_t *r, uint32_t now) { return r && (uint32_t)(now - r->heard_ms) < SENSE_LIVE_MS; }

int sense_store_people(const sense_rec_t *r, uint32_t now)
{
    return r && r->pres == 1 && r->said_ms && (uint32_t)(now - r->said_ms) <= SENSE_PEOPLE_MS;
}

int sense_store_silent(const sense_rec_t *r, uint32_t now)
{
    return r && (!sense_store_live(r, now) || (r->pres == 1 && !sense_store_people(r, now)));
}

void sense_store_clear(void)
{
    s_n = 0;
    s_gen++;
}
