/*
 * bridge_core.c - the mesh bridge's Meshtastic lines and what goes out over LoRa (bridge_core.h).
 */
#include "bridge_core.h"

#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ base64 */
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t bc_b64(char *out, const uint8_t *in, size_t n)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n) v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < n) v |= in[i + 2];
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = i + 1 < n ? B64[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? B64[v & 63] : '=';
    }
    out[o] = 0;
    return o;
}

static int b64v(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int bc_unb64(uint8_t *out, size_t cap, const char *in, size_t n)
{
    while (n && (in[n - 1] == ' ' || in[n - 1] == '\r' || in[n - 1] == '\n')) n--;
    if (n % 4) return -1;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 4) {
        int v[4];
        int pad = 0;
        for (int k = 0; k < 4; k++) {
            char c = in[i + k];
            if (c == '=') {
                if (i + 4 != n || k < 2) return -1;   /* padding only at the very end */
                v[k] = 0;
                pad++;
                continue;
            }
            if (pad) return -1;                       /* a character after padding */
            v[k] = b64v(c);
            if (v[k] < 0) return -1;
        }
        uint32_t x = ((uint32_t)v[0] << 18) | ((uint32_t)v[1] << 12) | ((uint32_t)v[2] << 6) | (uint32_t)v[3];
        int bytes = 3 - pad;
        if (o + (size_t)bytes > cap) return -1;
        out[o++] = (uint8_t)(x >> 16);
        if (bytes > 1) out[o++] = (uint8_t)(x >> 8);
        if (bytes > 2) out[o++] = (uint8_t)x;
    }
    return (int)o;
}

/* ------------------------------------------------------------------ records */
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, (uint16_t)v); put16(p + 2, (uint16_t)(v >> 16)); }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)get16(p) | ((uint32_t)get16(p + 2) << 16); }

/* Printable ASCII only (a desc or an ID crosses as it is; anything else is cut there). */
static size_t clean_len(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n] >= 0x20 && s[n] < 0x7F) n++;
    return n;
}

static size_t det_size(const bc_det_t *d) { return 13 + clean_len(d->desc, BC_DESC_MAX); }
static size_t det_put(uint8_t *p, const bc_det_t *d)
{
    size_t dl = clean_len(d->desc, BC_DESC_MAX);
    memcpy(p, d->mac, 6);
    memcpy(p + 6, d->node, 3);
    p[9] = (uint8_t)d->rssi;
    p[10] = d->flags & (BC_F_WIFI | BC_F_NEW);
    p[11] = d->type;
    p[12] = (uint8_t)dl;
    memcpy(p + 13, d->desc, dl);
    return 13 + dl;
}

static size_t drone_size(const bc_drone_t *d) { return 35 + clean_len(d->id, BC_ID_MAX); }
static size_t drone_put(uint8_t *p, const bc_drone_t *d)
{
    size_t il = clean_len(d->id, BC_ID_MAX);
    memcpy(p, d->node, 3);
    memcpy(p + 3, d->mac, 6);
    p[9] = (uint8_t)d->rssi;
    put32(p + 10, (uint32_t)d->lat);
    put32(p + 14, (uint32_t)d->lon);
    put16(p + 18, (uint16_t)d->alt);
    put16(p + 20, (uint16_t)d->height);
    put16(p + 22, d->speed);
    put16(p + 24, d->dir);
    put32(p + 26, (uint32_t)d->plat);
    put32(p + 30, (uint32_t)d->plon);
    p[34] = (uint8_t)il;
    memcpy(p + 35, d->id, il);
    return 35 + il;
}

static int line_b64(char *out, size_t cap, char kind, const uint8_t *raw, size_t n)
{
    if (cap < 7 + 4 * ((n + 2) / 3) + 1) return 0;
    memcpy(out, "OSM2 ", 5);
    out[5] = kind;
    return 6 + (int)bc_b64(out + 6, raw, n);
}

int bc_line_dets(char *out, size_t cap, const bc_det_t *dets, int n)
{
    uint8_t raw[BC_RAW_MAX];
    size_t used = 0;
    int k = 0;
    for (; k < n; k++) {
        size_t sz = det_size(&dets[k]);
        if (used + sz > BC_RAW_MAX) break;
        used += det_put(raw + used, &dets[k]);
    }
    if (!k || !line_b64(out, cap, 'E', raw, used)) return 0;
    return k;
}

int bc_line_drones(char *out, size_t cap, const bc_drone_t *dr, int n)
{
    uint8_t raw[BC_RAW_MAX];
    size_t used = 0;
    int k = 0;
    for (; k < n; k++) {
        size_t sz = drone_size(&dr[k]);
        if (used + sz > BC_RAW_MAX) break;
        used += drone_put(raw + used, &dr[k]);
    }
    if (!k || !line_b64(out, cap, 'R', raw, used)) return 0;
    return k;
}

static bool printable(const char *t, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if ((uint8_t)t[i] < 0x20 || (uint8_t)t[i] > 0x7E) return false;
    return true;
}

int bc_line_sense(char *out, size_t cap, const bc_sense_t *s)
{
    size_t tl = strnlen(s->text, BC_SENSE_MAX + 1);
    if (!tl || tl > BC_SENSE_MAX || !printable(s->text, tl)) return 0;
    char head[32];
    int h = snprintf(head, sizeof head, "OSM2 S %02X%02X%02X %u %u ", s->node[0], s->node[1], s->node[2],
                     (unsigned)s->seq, (unsigned)(s->ev ? 1 : 0));
    if (h <= 0 || (size_t)h + tl > BC_TEXT_MAX || (size_t)h + tl + 1 > cap) return 0;
    memcpy(out, head, (size_t)h);
    memcpy(out + h, s->text, tl);
    out[h + tl] = 0;
    return h + (int)tl;
}

/* ------------------------------------------------------------------ parse */
static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int parse_sense(const char *t, size_t n, const bc_sink_t *sink)
{
    /* "<node> <seq> <ev> <text>" */
    bc_sense_t s;
    memset(&s, 0, sizeof s);
    if (n < 6 + 1 + 1 + 1 + 1 + 1 + 1) return -1;
    for (int i = 0; i < 3; i++) {
        int a = hexv(t[2 * i]), b = hexv(t[2 * i + 1]);
        if (a < 0 || b < 0) return -1;
        s.node[i] = (uint8_t)(a << 4 | b);
    }
    size_t p = 6;
    if (t[p++] != ' ') return -1;
    unsigned long seq = 0;
    size_t d0 = p;
    while (p < n && t[p] >= '0' && t[p] <= '9' && p - d0 < 6) seq = seq * 10 + (unsigned long)(t[p++] - '0');
    if (p == d0 || seq > 0xFFFF || p >= n || t[p++] != ' ') return -1;
    if (p >= n || (t[p] != '0' && t[p] != '1')) return -1;
    s.ev = (uint8_t)(t[p++] - '0');
    if (p >= n || t[p++] != ' ') return -1;
    size_t tl = n - p;
    if (!tl || tl > BC_SENSE_MAX || !printable(t + p, tl)) return -1;
    s.seq = (uint16_t)seq;
    memcpy(s.text, t + p, tl);
    s.text[tl] = 0;
    if (sink && sink->sense) sink->sense(sink->ctx, &s);
    return 1;
}

int bc_parse(const char *text, size_t n, const bc_sink_t *sink)
{
    while (n && (text[n - 1] == '\r' || text[n - 1] == '\n' || text[n - 1] == ' ')) n--;
    if (n < 6 || memcmp(text, "OSM2 ", 5)) return 0;
    char kind = text[5];
    if (kind == 'S') {
        if (n < 7 || text[6] != ' ') return -1;
        return parse_sense(text + 7, n - 7, sink);
    }
    if (kind != 'E' && kind != 'B' && kind != 'R') return 0;
    uint8_t raw[BC_RAW_MAX + 3];
    int len = bc_unb64(raw, sizeof raw, text + 6, n - 6);
    if (len <= 0) return -1;
    /* every record checked first: a line cut short or garbled gives nothing */
    int count = 0;
    size_t p = 0;
    while (p < (size_t)len) {
        size_t sz;
        if (kind == 'B') sz = 12;
        else if (kind == 'E') { if (p + 13 > (size_t)len) return -1; sz = 13 + raw[p + 12]; if (raw[p + 12] > BC_DESC_MAX) return -1; }
        else { if (p + 35 > (size_t)len) return -1; sz = 35 + raw[p + 34]; if (raw[p + 34] > BC_ID_MAX) return -1; }
        if (p + sz > (size_t)len) return -1;
        p += sz;
        count++;
    }
    p = 0;
    for (int k = 0; k < count; k++) {
        if (kind == 'R') {
            bc_drone_t d;
            memset(&d, 0, sizeof d);
            const uint8_t *r = raw + p;
            memcpy(d.node, r, 3);
            memcpy(d.mac, r + 3, 6);
            d.rssi = (int8_t)r[9];
            d.lat = (int32_t)get32(r + 10);
            d.lon = (int32_t)get32(r + 14);
            d.alt = (int16_t)get16(r + 18);
            d.height = (int16_t)get16(r + 20);
            d.speed = get16(r + 22);
            d.dir = get16(r + 24);
            d.plat = (int32_t)get32(r + 26);
            d.plon = (int32_t)get32(r + 30);
            size_t il = r[34];
            memcpy(d.id, r + 35, il);
            d.id[clean_len(d.id, il)] = 0;
            p += 35 + il;
            if (sink && sink->drone) sink->drone(sink->ctx, &d);
        } else {
            bc_det_t d;
            memset(&d, 0, sizeof d);
            const uint8_t *r = raw + p;
            memcpy(d.mac, r, 6);
            memcpy(d.node, r + 6, 3);
            d.rssi = (int8_t)r[9];
            d.flags = r[10] & (BC_F_WIFI | BC_F_NEW);
            if (kind == 'E') {
                d.type = r[11];
                size_t dl = r[12];
                memcpy(d.desc, r + 13, dl);
                d.desc[clean_len(d.desc, dl)] = 0;
                p += 13 + dl;
            } else {
                d.type = 0;   /* the dashboard's records carry no type: an OUI match */
                p += 12;
            }
            if (sink && sink->det) sink->det(sink->ctx, &d);
        }
    }
    return count;
}

/* ------------------------------------------------------------------ the out side */
void bc_init(bc_out_t *o, uint32_t gapMs)
{
    memset(o, 0, sizeof *o);
    bc_set_gap(o, gapMs);
}

void bc_set_gap(bc_out_t *o, uint32_t gapMs)
{
    o->gap = gapMs < BC_GAP_MIN_MS ? BC_GAP_MIN_MS : gapMs;
}

static void keyOf(uint8_t key[9], const uint8_t node[3], const uint8_t mac[6])
{
    memset(key, 0, 9);
    if (node) memcpy(key, node, 3);
    if (mac) memcpy(key + 3, mac, 6);
}

static bc_key_t *find(bc_key_t *t, int n, uint8_t kind, const uint8_t key[9], uint32_t now, uint32_t life)
{
    for (int i = 0; i < n; i++)
        if (t[i].kind == kind && now - t[i].at < life && !memcmp(t[i].key, key, 9)) return &t[i];
    return NULL;
}

static void note(bc_key_t *t, int n, uint8_t kind, const uint8_t key[9], uint32_t now)
{
    int at = -1, old = 0;
    for (int i = 0; i < n; i++) {
        if (t[i].kind == kind && !memcmp(t[i].key, key, 9)) { at = i; break; }
        if (!t[i].kind) { if (at < 0) at = i; continue; }
        if ((int32_t)(t[i].at - t[old].at) < 0 || !t[old].kind) old = i;
    }
    if (at < 0) {
        /* no free slot: the oldest */
        at = 0;
        for (int i = 1; i < n; i++) if ((int32_t)(t[i].at - t[at].at) < 0) at = i;
        (void)old;
    }
    memcpy(t[at].key, key, 9);
    t[at].kind = kind;
    t[at].at = now;
}

void bc_heard_det(bc_out_t *o, const uint8_t node[3], const uint8_t mac[6], uint32_t now)
{
    uint8_t k[9];
    keyOf(k, node, mac);
    note(o->heard, BC_HEARD, 1, k, now);
    o->nHeard++;
}

void bc_heard_drone(bc_out_t *o, const uint8_t mac[6], uint32_t now)
{
    uint8_t k[9];
    keyOf(k, NULL, mac);   /* by the drone alone: whichever node on the far side heard it */
    note(o->heard, BC_HEARD, 2, k, now);
    o->nHeard++;
}

void bc_heard_sense(bc_out_t *o, const uint8_t node[3], uint32_t now)
{
    uint8_t k[9];
    keyOf(k, node, NULL);
    note(o->heard, BC_HEARD, 3, k, now);
    o->nHeard++;
}

void bc_lora_desc(char *out, size_t cap, const uint8_t node[3], const char *desc)
{
    if (!cap) return;
    snprintf(out, cap, "LORA %02X%02X%02X%s%s", node[0], node[1], node[2], desc && desc[0] ? " " : "", desc ? desc : "");
}

bool bc_desc_from_lora(const char *desc)
{
    return desc && !strncmp(desc, "LORA ", 5);
}

bool bc_from_other_bridge(const uint8_t origin[3], const uint8_t reporter[3])
{
    return memcmp(origin, reporter, 3) != 0;
}

bool bc_offer_det(bc_out_t *o, const bc_det_t *d, uint32_t now)
{
    o->nOffered++;
    uint8_t k[9];
    keyOf(k, d->node, d->mac);
    if (bc_desc_from_lora(d->desc) || find(o->heard, BC_HEARD, 1, k, now, BC_HEARD_MS)) {
        o->nEcho++;
        return false;
    }
    bool isNew = (d->flags & BC_F_NEW) != 0;
    for (int i = 0; i < o->ndet; i++) {
        bc_det_t *w = &o->det[i];
        if (memcmp(w->node, d->node, 3) || memcmp(w->mac, d->mac, 6)) continue;
        uint8_t keepNew = w->flags & BC_F_NEW;
        *w = *d;
        w->flags |= keepNew;   /* a new one waiting stays new */
        return true;
    }
    bc_key_t *s = find(o->sent, BC_SENT, 1, k, now, BC_DET_AGAIN_MS);
    if (s && !isNew) {
        o->nAgain++;
        return false;
    }
    if (o->ndet == BC_DETS) {
        /* full: the oldest update goes, else the oldest */
        int drop = -1;
        for (int i = 0; i < o->ndet; i++)
            if (!(o->det[i].flags & BC_F_NEW)) { drop = i; break; }
        if (drop < 0) {
            if (!isNew) { o->nDropped++; return false; }
            drop = 0;
        }
        memmove(&o->det[drop], &o->det[drop + 1], (size_t)(o->ndet - drop - 1) * sizeof(bc_det_t));
        memmove(&o->detAt[drop], &o->detAt[drop + 1], (size_t)(o->ndet - drop - 1) * sizeof(uint32_t));
        o->ndet--;
        o->nDropped++;
    }
    o->det[o->ndet] = *d;
    o->detAt[o->ndet] = now;
    o->ndet++;
    return true;
}

bool bc_offer_drone(bc_out_t *o, const bc_drone_t *d, uint32_t now)
{
    o->nOffered++;
    uint8_t k[9];
    keyOf(k, NULL, d->mac);
    if (find(o->heard, BC_HEARD, 2, k, now, BC_HEARD_MS)) {
        o->nEcho++;
        return false;
    }
    for (int i = 0; i < o->ndrone; i++) {
        if (memcmp(o->drone[i].mac, d->mac, 6)) continue;
        o->drone[i] = *d;   /* its newest fix */
        return true;
    }
    if (o->ndrone == BC_DRONES) {
        memmove(&o->drone[0], &o->drone[1], (BC_DRONES - 1) * sizeof(bc_drone_t));
        o->ndrone--;
        o->nDropped++;
    }
    o->drone[o->ndrone++] = *d;
    return true;
}

bool bc_offer_sense(bc_out_t *o, const bc_sense_t *s, uint32_t now)
{
    o->nOffered++;
    uint8_t k[9];
    keyOf(k, s->node, NULL);
    if (find(o->heard, BC_HEARD, 3, k, now, BC_HEARD_MS)) {
        o->nEcho++;
        return false;
    }
    size_t tl = strnlen(s->text, BC_SENSE_MAX + 1);
    if (!tl || tl > BC_SENSE_MAX || !printable(s->text, tl)) {
        o->nDropped++;
        return false;
    }
    for (int i = 0; i < o->nsense; i++) {
        if (memcmp(o->sense[i].node, s->node, 3)) continue;
        uint8_t ev = o->sense[i].ev;
        o->sense[i] = *s;
        o->sense[i].ev |= ev;
        return true;
    }
    if (!s->ev && find(o->senseSent, BC_SENSES, 3, k, now, BC_SENSE_AGAIN_MS)) {
        o->nAgain++;
        return false;
    }
    if (o->nsense == BC_SENSES) {
        memmove(&o->sense[0], &o->sense[1], (BC_SENSES - 1) * sizeof(bc_sense_t));
        o->nsense--;
        o->nDropped++;
    }
    o->sense[o->nsense++] = *s;
    return true;
}

int bc_waiting(const bc_out_t *o) { return o->ndet + o->ndrone + o->nsense; }

int bc_next(bc_out_t *o, char *out, size_t cap, uint32_t now)
{
    if (!bc_waiting(o)) return 0;
    if (o->txEver && now - o->lastTx < o->gap) return 0;
    int len = 0, k = 0;
    if (o->ndrone) {
        k = bc_line_drones(out, cap, o->drone, o->ndrone);
        if (k) {
            memmove(&o->drone[0], &o->drone[k], (size_t)(o->ndrone - k) * sizeof(bc_drone_t));
            o->ndrone -= k;
        }
    } else {
        /* new detections first (in the order they came), then sensor readings, then updates */
        bc_det_t pick[BC_DETS];
        int idx[BC_DETS], np = 0;
        for (int i = 0; i < o->ndet; i++)
            if (o->det[i].flags & BC_F_NEW) idx[np] = i, pick[np++] = o->det[i];
        if (!np && o->nsense) {
            len = bc_line_sense(out, cap, &o->sense[0]);
            uint8_t key[9];
            keyOf(key, o->sense[0].node, NULL);
            note(o->senseSent, BC_SENSES, 3, key, now);
            memmove(&o->sense[0], &o->sense[1], (size_t)(o->nsense - 1) * sizeof(bc_sense_t));
            o->nsense--;
            if (!len) { o->nDropped++; return 0; }
            k = 1;
        } else {
            if (!np)
                for (int i = 0; i < o->ndet; i++) idx[np] = i, pick[np++] = o->det[i];
            k = bc_line_dets(out, cap, pick, np);
            for (int j = 0; j < k; j++) {
                uint8_t key[9];
                keyOf(key, pick[j].node, pick[j].mac);
                note(o->sent, BC_SENT, 1, key, now);
            }
            /* take the k sent out of the queue (their indices are ascending) */
            for (int j = k - 1; j >= 0; j--) {
                int i = idx[j];
                memmove(&o->det[i], &o->det[i + 1], (size_t)(o->ndet - i - 1) * sizeof(bc_det_t));
                memmove(&o->detAt[i], &o->detAt[i + 1], (size_t)(o->ndet - i - 1) * sizeof(uint32_t));
                o->ndet--;
            }
        }
    }
    if (!k) return 0;
    if (!len) len = (int)strlen(out);
    o->lastTx = now;
    o->txEver = true;
    o->nLines++;
    o->nRecords += (uint32_t)k;
    return len;
}

/* ------------------------------------------------------------------ the in side */
void bc_in_init(bc_in_t *q) { memset(q, 0, sizeof *q); }

static bc_in_item_t *in_slot(bc_in_t *q, uint8_t kind, const uint8_t key[9], uint32_t now)
{
    int freeAt = -1, old = -1;
    for (int i = 0; i < BC_IN_MAX; i++) {
        bc_in_item_t *e = &q->it[i];
        if (e->kind == kind && !memcmp(e->key, key, 9)) return e;
        if (!e->kind) { if (freeAt < 0) freeAt = i; continue; }
        if (old < 0 || (int32_t)(e->at - q->it[old].at) < 0) old = i;
    }
    if (freeAt < 0) { freeAt = old; q->nFull++; }
    bc_in_item_t *e = &q->it[freeAt];
    memset(e, 0, sizeof *e);
    e->kind = kind;
    memcpy(e->key, key, 9);
    e->at = now;
    return e;
}

static void in_put(bc_in_t *q, bc_in_item_t *e, uint32_t now, uint32_t jitter)
{
    if (jitter > BC_IN_JITTER_MS) jitter = BC_IN_JITTER_MS;
    if (!e->due || e->at == now) e->due = now + jitter;   /* a refresh keeps its turn */
    q->nIn++;
}

void bc_in_det(bc_in_t *q, const bc_det_t *d, uint32_t now, uint32_t jitter)
{
    uint8_t k[9];
    keyOf(k, d->node, d->mac);
    bc_in_item_t *e = in_slot(q, 1, k, now);
    uint8_t wasNew = e->r.det.flags & BC_F_NEW;
    e->r.det = *d;
    e->r.det.flags |= wasNew;
    in_put(q, e, now, jitter);
}

void bc_in_drone(bc_in_t *q, const bc_drone_t *d, uint32_t now, uint32_t jitter)
{
    uint8_t k[9];
    keyOf(k, NULL, d->mac);
    bc_in_item_t *e = in_slot(q, 2, k, now);
    e->r.drone = *d;
    in_put(q, e, now, jitter);
}

void bc_in_sense(bc_in_t *q, const bc_sense_t *s, uint32_t now, uint32_t jitter)
{
    uint8_t k[9];
    keyOf(k, s->node, NULL);
    bc_in_item_t *e = in_slot(q, 3, k, now);
    e->r.sense = *s;
    in_put(q, e, now, jitter);
}

static void in_cancel(bc_in_t *q, uint8_t kind, const uint8_t key[9])
{
    for (int i = 0; i < BC_IN_MAX; i++)
        if (q->it[i].kind == kind && !memcmp(q->it[i].key, key, 9)) {
            q->it[i].kind = 0;
            q->nCancelled++;
        }
}

void bc_in_seen_det(bc_in_t *q, const uint8_t node[3], const uint8_t mac[6])
{
    uint8_t k[9];
    keyOf(k, node, mac);
    in_cancel(q, 1, k);
}

void bc_in_seen_drone(bc_in_t *q, const uint8_t mac[6])
{
    uint8_t k[9];
    keyOf(k, NULL, mac);
    in_cancel(q, 2, k);
}

void bc_in_seen_sense(bc_in_t *q, const uint8_t node[3])
{
    uint8_t k[9];
    keyOf(k, node, NULL);
    in_cancel(q, 3, k);
}

int bc_in_next(bc_in_t *q, bc_in_item_t *out, uint32_t now)
{
    int best = -1;
    for (int i = 0; i < BC_IN_MAX; i++) {
        bc_in_item_t *e = &q->it[i];
        if (!e->kind) continue;
        if (now - e->at > BC_IN_STALE_MS) { e->kind = 0; q->nStale++; continue; }
        if ((int32_t)(now - e->due) < 0) continue;
        if (best < 0 || (int32_t)(e->due - q->it[best].due) < 0) best = i;
    }
    if (best < 0) return 0;
    *out = q->it[best];
    q->it[best].kind = 0;
    return out->kind;
}

int bc_in_waiting(const bc_in_t *q)
{
    int n = 0;
    for (int i = 0; i < BC_IN_MAX; i++) n += q->it[i].kind != 0;
    return n;
}

/* ------------------------------------------------------------------ drone wire bodies */
enum { H_BASIC = 1, H_LOC = 2, H_SYS = 4 };

int bc_drone_from_body(bc_drone_t *d, uint8_t *src, const uint8_t *b, int len)
{
    if (len < BC_RID_BODY) return 0;
    memset(d, 0, sizeof *d);
    memcpy(d->node, b, 3);
    d->rssi = (int8_t)b[3];
    if (src) *src = b[4];
    uint8_t has = b[5];
    memcpy(d->mac, b + 6, 6);
    if (has & H_LOC) {
        d->lat = (int32_t)get32(b + 12);
        d->lon = (int32_t)get32(b + 16);
        d->alt = (int16_t)get16(b + 20);
        d->height = (int16_t)get16(b + 24);
        d->speed = get16(b + 26);
        d->dir = get16(b + 30);
    }
    if (has & H_SYS) {
        d->plat = (int32_t)get32(b + 36);
        d->plon = (int32_t)get32(b + 40);
    }
    if (has & H_BASIC) {
        memcpy(d->id, b + 46, BC_ID_MAX);
        d->id[clean_len(d->id, BC_ID_MAX)] = 0;
    }
    return 1;
}

void bc_drone_to_body(uint8_t *b, const bc_drone_t *d)
{
    memset(b, 0, BC_RID_BODY);
    memcpy(b, d->node, 3);
    b[3] = (uint8_t)d->rssi;
    b[4] = BC_RID_SRC_LORA;
    size_t il = clean_len(d->id, BC_ID_MAX);
    b[5] = (uint8_t)((il ? H_BASIC : 0) | (d->lat || d->lon ? H_LOC : 0) | (d->plat || d->plon ? H_SYS : 0));
    memcpy(b + 6, d->mac, 6);
    put32(b + 12, (uint32_t)d->lat);
    put32(b + 16, (uint32_t)d->lon);
    put16(b + 20, (uint16_t)d->alt);
    put16(b + 24, (uint16_t)d->height);
    put16(b + 26, d->speed);
    put16(b + 30, d->dir);
    put32(b + 36, (uint32_t)d->plat);
    put32(b + 40, (uint32_t)d->plon);
    memcpy(b + 46, d->id, il);
}
