#pragma once
/**
 * unitv2_core.h - M5Stack's UnitV2 AI camera on the Recon's Grove port. It is a serial unit
 * (115200 baud, 8N1; the C5's RMT hears it, grove_uart.cpp): while one of its built-in functions
 * runs it prints a JSON line a frame, and it takes a JSON line that switches the function
 * (M5Stack's docs, "UnitV2 built-in functions"):
 *   {"num":1,"obj":[{"prob":0.938137174,"x":179,"y":186,"w":330,"h":273,"type":"person"}],"running":"Object Recognition"}
 *   {"running":"Code Detector","num":1,"code":[{"prob":..,"x":..,"y":..,"w":..,"h":..,"type":"QR/DM/Maxi","content":"m5stack"}]}
 *   {"running":"Face Detector","num":1,"face":[{"x":..,"y":..,"w":..,"h":..,"prob":..,"mark":[{"x":..,"y":..}, ...]}]}
 *   {"running":"Face Recognition","num":1,"face":[{..,"match_prob":..,"name":"unidentified","mark":[..]}]}
 *   {"running":"Motion Tracker","num":1,"roi":[{"x":..,"y":..,"w":..,"h":..,"angle":..,"area":..}]}
 *   {"running":"Shape Detector","num":1,"shape":[{"name":"square","x":..,"y":..,"w":..,"h":..,"angle":..,"area":..}]}
 *   {"running":"Shape Matching","num":1,"shape":[{"name":..,"max_score":..,"x":..,"y":..,"w":..,"h":..,"area":..}]}
 *   {"running":"Color Tracker","cx":..,"cy":..,"r":..,"mx":..,"my":..}
 *   {"running":"Target Tracker","x":..,"y":..,"w":..,"h":..}
 *   {"running":"Online Classifier","class_num":2,"best_match":"cup","best_score":0.93,"class":[{"name":..,"score":..}]}
 *   {"running":"Lane Line Tracker","x":..,"y":..,"k":..}
 * and after a switch {"msg":"function switched to Object Recognition."} or {"error":"invalid function."}.
 * x, y, w, h are pixels of its 640 x 480 picture (UV2_W, UV2_H).
 *
 * Here, in plain C so the host tests run it (test/host/unitv2_test.cpp): such a line read
 * (uv2_parse), what it found as one compact line that fits a link packet (uv2_line, the C5 sends it
 * to the S3 as a SENSOR reading, the S3 to the app):
 *   {"s":"unitv2","fn":"Object Recognition","n":2,"o":[["person",94,179,186,330,273],["dog",81,12,40,200,160]]}
 *   "fn"  the function running
 *   "n"   how many it found (left out when the function says none)
 *   "o"   its boxes: what each is, the camera's confidence in percent (-1: none given), x, y, w, h;
 *         as many as fit the packet (UV2_MAX_OBJ at most), "n" counting them all
 *   "txt" a code's content, the best match (Online Classifier); "more":1 when it was longer than this
 *   "sc"  that match's score in percent
 *   "lx","ly","lk"  a lane line: a point on it and its slope
 * a reply as {"s":"unitv2","msg":"..."} or {"s":"unitv2","err":"..."};
 * and the command line that switches its function (uv2_cmd).
 * None of the keys is one another unit's reading would be shown as ("h" is humidity, "p" pressure).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define UV2_BAUD     115200u
#define UV2_W        640
#define UV2_H        480
#define UV2_MAX_OBJ  6
#define UV2_TXT_MAX  120     /* bytes of a code's content kept: the rest of a line is the boxes' */

typedef struct {
    char type[16];           /* "person", "face", "QR/DM/Maxi", a shape's name ... */
    int p;                   /* confidence, percent; -1 none given */
    int x, y, w, h;
} uv2_box_t;

typedef struct {
    char fn[24];             /* the function running */
    int n;                   /* how many it found; -1 not said */
    int nobj;                /* boxes kept */
    uv2_box_t obj[UV2_MAX_OBJ];
    char txt[UV2_TXT_MAX + 1];
    int more;                /* txt was cut */
    int sc;                  /* the best match's score, percent; -1 none */
    int lane;                /* a lane line: lx, ly, lk */
    float lx, ly, lk;
    int reply;               /* 1 "msg", 2 "error": its text in txt */
    /* while parsing */
    int tx, ty, tw, th, tset;
    int cx, cy, cr, cset;
} uv2_t;

/* The functions, as the picker offers them: its name, and a short label for a button. */
typedef struct {
    const char *fn, *label;
} uv2_fn_t;
static const uv2_fn_t k_uv2_fns[] = {
    { "Object Recognition", "OBJECTS" },  { "Face Detector", "FACES" },        { "Motion Tracker", "MOTION" },
    { "Code Detector", "QR CODES" },      { "Shape Detector", "SHAPES" },      { "Color Tracker", "COLOR" },
    { "Target Tracker", "TARGET" },       { "Camera Stream", "VIDEO ONLY" },   { "Face Recognition", "FACE ID" },
    { "Online Classifier", "CLASSIFY" }, { "Shape Matching", "SHAPE MATCH" }, { "Lane Line Tracker", "LANE LINE" },
    { "Audio FFT", "AUDIO FFT" },
};
#define UV2_NFNS ((int)(sizeof(k_uv2_fns) / sizeof(k_uv2_fns[0])))

/* ------------------------------------------------------------------ reading JSON, just enough */
typedef struct {
    const char *p, *e;
} uv2_js_t;

static inline void uv2_ws(uv2_js_t *j)
{
    while (j->p < j->e && (*j->p == ' ' || *j->p == '\t' || *j->p == '\r' || *j->p == '\n')) j->p++;
}

static inline int uv2_ch(uv2_js_t *j, char c)
{
    uv2_ws(j);
    if (j->p < j->e && *j->p == c) {
        j->p++;
        return 1;
    }
    return 0;
}

/* The first n bytes of a UTF-8 string with a character cut off at their end dropped: the bytes kept. */
static inline int uv2_utf8_whole(const char *s, int n)
{
    int k = n, back = 0;
    while (k > 0 && back < 4 && ((unsigned char)s[k - 1] & 0xC0) == 0x80) k--, back++;
    if (!k) return n;
    unsigned char lead = (unsigned char)s[k - 1];
    int need = lead < 0x80 ? 0 : (lead & 0xE0) == 0xC0 ? 1 : (lead & 0xF0) == 0xE0 ? 2 : (lead & 0xF8) == 0xF0 ? 3 : 0;
    return lead >= 0x80 && back < need ? k - 1 : n;
}

/* A UTF-8 string of n bytes cut to at most max bytes, never inside a character: the bytes kept. */
static inline int uv2_utf8_cut(const char *s, int n, int max)
{
    return n <= max ? n : uv2_utf8_whole(s, max < 0 ? 0 : max);
}

/* A string: into out (cap counts its NUL; NULL skips it), escapes as their character (\uXXXX as '?',
 * a control escape as a space). 0 not a string; 1 read whole; 2 read, but cut to fit out. */
static inline int uv2_str(uv2_js_t *j, char *out, int cap)
{
    uv2_ws(j);
    if (j->p >= j->e || *j->p != '"') return 0;
    j->p++;
    int n = 0, cut = 0;
    while (j->p < j->e && *j->p != '"') {
        char c = *j->p++;
        if (c == '\\') {
            if (j->p >= j->e) return 0;
            c = *j->p++;
            if (c == 'u') {
                for (int k = 0; k < 4; k++) {
                    if (j->p >= j->e) return 0;
                    j->p++;
                }
                c = '?';
            } else if (c == 'n' || c == 'r' || c == 't' || c == 'b' || c == 'f') {
                c = ' ';
            }
        } else if ((unsigned char)c < 0x20) {
            c = ' ';
        }
        if (!out) continue;
        if (n + 1 < cap) out[n++] = c;
        else cut = 1;
    }
    if (j->p >= j->e) return 0;
    j->p++;
    if (out && cap > 0) {
        if (cut) n = uv2_utf8_whole(out, n);    /* a character cut in two goes whole */
        out[n] = 0;
    }
    return cut ? 2 : 1;
}

/* A number (JSON's grammar, read without the C library's locale). 1, or 0 if none. */
static inline int uv2_num(uv2_js_t *j, double *v)
{
    uv2_ws(j);
    const char *p = j->p;
    int neg = 0, digits = 0;
    double x = 0;
    if (p < j->e && *p == '-') neg = 1, p++;
    while (p < j->e && *p >= '0' && *p <= '9') x = x * 10 + (*p++ - '0'), digits++;
    if (p < j->e && *p == '.') {
        double f = 0.1;
        p++;
        while (p < j->e && *p >= '0' && *p <= '9') x += (*p++ - '0') * f, f *= 0.1, digits++;
    }
    if (!digits) return 0;
    if (p < j->e && (*p == 'e' || *p == 'E')) {
        int en = 0, eneg = 0, ed = 0;
        p++;
        if (p < j->e && (*p == '+' || *p == '-')) eneg = *p++ == '-';
        while (p < j->e && *p >= '0' && *p <= '9') {
            if (en < 400) en = en * 10 + (*p - '0');
            p++, ed++;
        }
        if (!ed) return 0;
        while (en-- > 0) x = eneg ? x / 10 : x * 10;
    }
    j->p = p;
    *v = neg ? -x : x;
    return 1;
}

/* Any value, skipped (16 levels deep at most). 1, or 0 when it is not well formed. */
static inline int uv2_skip(uv2_js_t *j, int depth)
{
    uv2_ws(j);
    if (j->p >= j->e || depth > 16) return 0;
    char c = *j->p;
    if (c == '"') return uv2_str(j, NULL, 0) != 0;
    if (c == '{' || c == '[') {
        char close = c == '{' ? '}' : ']';
        j->p++;
        if (uv2_ch(j, close)) return 1;
        do {
            if (c == '{' && (!uv2_str(j, NULL, 0) || !uv2_ch(j, ':'))) return 0;
            if (!uv2_skip(j, depth + 1)) return 0;
        } while (uv2_ch(j, ','));
        return uv2_ch(j, close);
    }
    if (c == 't' || c == 'f' || c == 'n') {
        const char *w = c == 't' ? "true" : c == 'f' ? "false" : "null";
        int k = (int)strlen(w);
        if (j->e - j->p < k || memcmp(j->p, w, (size_t)k)) return 0;
        j->p += k;
        return 1;
    }
    double d;
    return uv2_num(j, &d);
}

static inline int uv2_int(double v) { return (int)(v < 0 ? v - 0.5 : v + 0.5); }

static inline int uv2_pct(double v)
{
    if (v <= 1.0) v *= 100.0;                   /* a fraction, as the camera gives it */
    return v < 0 ? 0 : v > 100 ? 100 : uv2_int(v);
}

/* One function's boxes: an array of objects with x, y, w, h and what each is. */
static inline int uv2_boxes(uv2_js_t *j, uv2_t *u, const char *dflt)
{
    if (!uv2_ch(j, '[')) return 0;
    if (uv2_ch(j, ']')) return 1;
    do {
        if (!uv2_ch(j, '{')) return 0;
        uv2_box_t b;
        memset(&b, 0, sizeof b);
        b.p = -1;
        snprintf(b.type, sizeof b.type, "%s", dflt);
        double match = -1;
        if (!uv2_ch(j, '}')) {
            do {
                char k[16];
                double v;
                if (!uv2_str(j, k, sizeof k) || !uv2_ch(j, ':')) return 0;
                if (!strcmp(k, "x") || !strcmp(k, "y") || !strcmp(k, "w") || !strcmp(k, "h")) {
                    if (!uv2_num(j, &v)) return 0;
                    int *f = k[0] == 'x' ? &b.x : k[0] == 'y' ? &b.y : k[0] == 'w' ? &b.w : &b.h;
                    *f = uv2_int(v);
                } else if (!strcmp(k, "prob") || !strcmp(k, "max_score") || !strcmp(k, "score")) {
                    if (!uv2_num(j, &v)) return 0;
                    b.p = uv2_pct(v);
                } else if (!strcmp(k, "match_prob")) {   /* Face Recognition: how sure of the name */
                    if (!uv2_num(j, &match)) return 0;
                } else if (!strcmp(k, "type") || !strcmp(k, "name")) {
                    if (!uv2_str(j, b.type, sizeof b.type)) return 0;
                } else if (!strcmp(k, "content")) {      /* a code's text: the first code's kept */
                    char *t = u->nobj || u->txt[0] ? NULL : u->txt;
                    int r = uv2_str(j, t, sizeof u->txt);
                    if (!r) return 0;
                    if (t && r == 2) u->more = 1;
                } else if (!uv2_skip(j, 1)) {
                    return 0;
                }
            } while (uv2_ch(j, ','));
            if (!uv2_ch(j, '}')) return 0;
        }
        if (match >= 0) b.p = uv2_pct(match);
        if (u->nobj < UV2_MAX_OBJ) u->obj[u->nobj++] = b;
    } while (uv2_ch(j, ','));
    return uv2_ch(j, ']');
}

/* A line the UnitV2 printed: 1 a frame of what its function found, 2 a reply ("msg" or "error"),
 * 0 not one of its lines. */
static inline int uv2_parse(const char *s, int n, uv2_t *u)
{
    memset(u, 0, sizeof *u);
    u->n = -1;
    u->sc = -1;
    uv2_js_t j = { s, s + n };
    if (!uv2_ch(&j, '{')) return 0;
    int running = 0;
    if (!uv2_ch(&j, '}')) {
        do {
            char k[16];
            double v;
            if (!uv2_str(&j, k, sizeof k) || !uv2_ch(&j, ':')) return 0;
            if (!strcmp(k, "running")) {
                if (!uv2_str(&j, u->fn, sizeof u->fn)) return 0;
                running = 1;
            } else if (!strcmp(k, "num") || !strcmp(k, "class_num")) {
                if (!uv2_num(&j, &v)) return 0;
                u->n = v < 0 ? 0 : uv2_int(v);
            } else if (!strcmp(k, "obj") || !strcmp(k, "code") || !strcmp(k, "face") || !strcmp(k, "roi") || !strcmp(k, "shape")) {
                const char *d = k[0] == 'o' ? "object" : k[0] == 'c' ? "code" : k[0] == 'f' ? "face" : k[0] == 'r' ? "motion" : "shape";
                if (!uv2_boxes(&j, u, d)) return 0;
            } else if (!strcmp(k, "x") || !strcmp(k, "y") || !strcmp(k, "w") || !strcmp(k, "h") || !strcmp(k, "k")) {
                if (!uv2_num(&j, &v)) return 0;
                if (k[0] == 'k') u->lk = (float)v;
                else *(k[0] == 'x' ? &u->tx : k[0] == 'y' ? &u->ty : k[0] == 'w' ? &u->tw : &u->th) = uv2_int(v);
                u->tset |= k[0] == 'x' ? 1 : k[0] == 'y' ? 2 : k[0] == 'w' ? 4 : k[0] == 'h' ? 8 : 16;
            } else if (!strcmp(k, "cx") || !strcmp(k, "cy") || !strcmp(k, "r")) {
                if (!uv2_num(&j, &v)) return 0;
                *(k[0] == 'r' ? &u->cr : k[1] == 'x' ? &u->cx : &u->cy) = uv2_int(v);
                u->cset |= k[0] == 'r' ? 4 : k[1] == 'x' ? 1 : 2;
            } else if (!strcmp(k, "best_match")) {
                int r = uv2_str(&j, u->txt, sizeof u->txt);
                if (!r) return 0;
                if (r == 2) u->more = 1;
            } else if (!strcmp(k, "best_score")) {
                if (!uv2_num(&j, &v)) return 0;
                u->sc = uv2_pct(v);
            } else if (!strcmp(k, "msg") || !strcmp(k, "error")) {
                int r = uv2_str(&j, u->txt, sizeof u->txt);
                if (!r) return 0;
                u->reply = k[0] == 'm' ? 1 : 2;
            } else if (!uv2_skip(&j, 1)) {
                return 0;
            }
        } while (uv2_ch(&j, ','));
        if (!uv2_ch(&j, '}')) return 0;
    }
    uv2_ws(&j);
    if (j.p != j.e) return 0;                   /* one object, the line's all */
    if (u->reply && !running) return 2;
    if (!running || !u->fn[0]) return 0;
    if ((u->tset & 15) == 15 && u->nobj < UV2_MAX_OBJ) {   /* Target Tracker: one box, at the top level */
        uv2_box_t *b = &u->obj[u->nobj++];
        memset(b, 0, sizeof *b);
        snprintf(b->type, sizeof b->type, "target");
        b->p = -1;
        b->x = u->tx, b->y = u->ty, b->w = u->tw, b->h = u->th;
    } else if ((u->tset & 19) == 19) {          /* Lane Line Tracker: x, y and k */
        u->lane = 1;
        u->lx = (float)u->tx, u->ly = (float)u->ty;
    }
    if ((u->cset & 7) == 7 && u->nobj < UV2_MAX_OBJ && u->cr > 0) {   /* Color Tracker: the blob, as a box */
        uv2_box_t *b = &u->obj[u->nobj++];
        memset(b, 0, sizeof *b);
        snprintf(b->type, sizeof b->type, "color");
        b->p = -1;
        b->x = u->cx - u->cr, b->y = u->cy - u->cr, b->w = b->h = 2 * u->cr;
    }
    return 1;
}

/* ------------------------------------------------------------------ the UnitV (K210, V-Function) */
/* M5Stack's UnitV (and UnitV-M12) with one of its V-Function firmwares, burned with M5Burner: the
 * function is its firmware (the Recon cannot switch it), 115200 baud, a JSON object after each
 * recognition ended by '\r', a "FUNC" key naming the firmware (M5Stack's docs, "V-Function"):
 *   {"FUNC":"FACE DETECT","count":1,"0":{"x":..,"y":..,"w":..,"h":..,"value":0.86,"classid":..,"index":..,"objnum":..}}
 *   {"FUNC":"FIND QRCODE","count":1,"0":{"x":..,"y":..,"w":..,"h":..,"payload":"m5stack",...}}
 *   {"FUNC":"MOTION DETECT V1.0","DIFF TOTAL":..,"DIFF MAX":..,"TOTAL":1,"0":{"x":..,"y":..,"w":..,"h":..,"area":..}}
 *   {"FUNC":"COLOR TRACKER V1.0","TOTAL":1,"0":{x,y,w,h,area}}   {"FUNC":"TARGET TRACKER V1.0","x":..,"y":..,"w":..,"h":..}
 *   {"FUNC":"FIND APRILTAG","0":{x,y,w,h,"id":..,...}}   {"FUNC":"TAG READER V2.0","TOTAL":1,"0":{x,y,w,h,"code":"0x00..",...}}
 *   {"FUNC":"LINE TRACKER V1.0","angle":..}
 * Read into the UnitV2's record, so the same compact line carries it ({"s":"unitv2",...}): its boxes
 * scaled from the K210's 320 x 240 to the UnitV2's 640 x 480 (UV_SCALE), a code's text in "txt", the
 * line tracker's angle as "txt" too. Anything before the '{' (M5's own host example strips it) is
 * passed over. 1: one of its lines; 0: not. */
#define UV_SCALE 2

static inline const char *uv_kind(const char *fn)
{
    static const struct { const char *in, *kind; } k[] = {
        { "FACE", "face" },          { "QRCODE", "QR" },        { "BARCODE", "barcode" }, { "DATAMATRIX", "datamatrix" },
        { "APRILTAG", "apriltag" },  { "MOTION", "motion" },    { "COLOR", "color" },     { "TARGET", "target" },
        { "TAG", "tag" },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
        if (strstr(fn, k[i].in)) return k[i].kind;
    return "object";
}

/* One of its numbered results: {x, y, w, h, and what it is}. */
static inline int uv_box(uv2_js_t *j, uv2_t *u, const char *kind)
{
    if (!uv2_ch(j, '{')) return 0;
    uv2_box_t b;
    memset(&b, 0, sizeof b);
    b.p = -1;
    snprintf(b.type, sizeof b.type, "%s", kind);
    if (!uv2_ch(j, '}')) {
        do {
            char k[16];
            double v;
            if (!uv2_str(j, k, sizeof k) || !uv2_ch(j, ':')) return 0;
            if (!strcmp(k, "x") || !strcmp(k, "y") || !strcmp(k, "w") || !strcmp(k, "h")) {
                if (!uv2_num(j, &v)) return 0;
                int *f = k[0] == 'x' ? &b.x : k[0] == 'y' ? &b.y : k[0] == 'w' ? &b.w : &b.h;
                *f = uv2_int(v * UV_SCALE);
            } else if (!strcmp(k, "value")) {   /* the face's confidence */
                if (!uv2_num(j, &v)) return 0;
                b.p = uv2_pct(v);
            } else if (!strcmp(k, "id")) {      /* an AprilTag's number */
                if (!uv2_num(j, &v)) return 0;
                snprintf(b.type, sizeof b.type, "tag %d", uv2_int(v));
            } else if (!strcmp(k, "payload") || !strcmp(k, "code")) {   /* a code's text: the first kept */
                char *t = u->nobj || u->txt[0] ? NULL : u->txt;
                int r = uv2_str(j, t, sizeof u->txt);
                if (!r) return 0;
                if (t && r == 2) u->more = 1;
            } else if (!uv2_skip(j, 1)) {
                return 0;
            }
        } while (uv2_ch(j, ','));
        if (!uv2_ch(j, '}')) return 0;
    }
    if (u->nobj < UV2_MAX_OBJ) u->obj[u->nobj++] = b;
    return 1;
}

static inline int uv_parse(const char *s, int n, uv2_t *u)
{
    memset(u, 0, sizeof *u);
    u->n = -1;
    u->sc = -1;
    const char *b = (const char *)memchr(s, '{', (size_t)n);
    if (!b) return 0;
    uv2_js_t j = { b, s + n };
    if (!uv2_ch(&j, '{')) return 0;
    int func = 0, angle = 0;
    double ang = 0;
    char kind[16] = "object";
    if (!uv2_ch(&j, '}')) {
        do {
            char k[20];
            double v;
            if (!uv2_str(&j, k, sizeof k) || !uv2_ch(&j, ':')) return 0;
            if (!strcmp(k, "FUNC")) {
                if (!uv2_str(&j, u->fn, sizeof u->fn)) return 0;
                snprintf(kind, sizeof kind, "%s", uv_kind(u->fn));
                func = 1;
            } else if (!strcmp(k, "count") || !strcmp(k, "TOTAL")) {
                if (!uv2_num(&j, &v)) return 0;
                u->n = v < 0 ? 0 : uv2_int(v);
            } else if (k[0] >= '0' && k[0] <= '9') {   /* "0", "1" ...: a result (FUNC comes first) */
                if (!uv_box(&j, u, kind)) return 0;
            } else if (!strcmp(k, "x") || !strcmp(k, "y") || !strcmp(k, "w") || !strcmp(k, "h")) {
                if (!uv2_num(&j, &v)) return 0;
                *(k[0] == 'x' ? &u->tx : k[0] == 'y' ? &u->ty : k[0] == 'w' ? &u->tw : &u->th) = uv2_int(v * UV_SCALE);
                u->tset |= k[0] == 'x' ? 1 : k[0] == 'y' ? 2 : k[0] == 'w' ? 4 : 8;
            } else if (!strcmp(k, "angle")) {
                if (!uv2_num(&j, &ang)) return 0;
                angle = 1;
            } else if (!uv2_skip(&j, 1)) {
                return 0;
            }
        } while (uv2_ch(&j, ','));
        if (!uv2_ch(&j, '}')) return 0;
    }
    uv2_ws(&j);
    if (j.p != j.e || !func || !u->fn[0]) return 0;
    if ((u->tset & 15) == 15 && u->nobj < UV2_MAX_OBJ) {   /* the target tracker: one box, at the top level */
        uv2_box_t *t = &u->obj[u->nobj++];
        memset(t, 0, sizeof *t);
        snprintf(t->type, sizeof t->type, "target");
        t->p = -1;
        t->x = u->tx, t->y = u->ty, t->w = u->tw, t->h = u->th;
    }
    if (angle) snprintf(u->txt, sizeof u->txt, "angle %d", uv2_int(ang));
    return 1;
}

/* ------------------------------------------------------------------ the compact line */
/* s as a JSON string at out + o (cap counts the NUL): the new length, or -1 when it does not fit. */
static inline int uv2_put_str(char *out, int cap, int o, const char *s)
{
    if (o < 0 || o + 1 >= cap) return -1;
    out[o++] = '"';
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"' || *p == '\\') {
            if (o + 2 >= cap) return -1;
            out[o++] = '\\';
            out[o++] = (char)*p;
        } else if (*p < 0x20) {
            if (o + 1 >= cap) return -1;
            out[o++] = ' ';
        } else {
            if (o + 1 >= cap) return -1;
            out[o++] = (char)*p;
        }
    }
    if (o + 1 >= cap) return -1;
    out[o++] = '"';
    out[o] = 0;
    return o;
}

static inline int uv2_put(char *out, int cap, int o, const char *fmt_s)
{
    int k = (int)strlen(fmt_s);
    if (o < 0 || o + k >= cap) return -1;
    memcpy(out + o, fmt_s, (size_t)k + 1);
    return o + k;
}

/* What u found as the compact line (cap counts the NUL; LINK_PAYLOAD_MAX + 1 is the link's): its
 * length, 0 when not even the function's name fits. Boxes go in while they fit; a code's text
 * goes before them, cut at a character if it must ("more":1). */
static inline int uv2_line(const uv2_t *u, char *out, int cap)
{
    char b[48];
    int o = uv2_put(out, cap, 0, "{\"s\":\"unitv2\"");
    if (u->reply) {
        o = uv2_put(out, cap, o, u->reply == 1 ? ",\"msg\":" : ",\"err\":");
        o = uv2_put_str(out, cap, o, u->txt);
        o = uv2_put(out, cap, o, "}");
        return o > 0 ? o : 0;
    }
    o = uv2_put(out, cap, o, ",\"fn\":");
    o = uv2_put_str(out, cap, o, u->fn);
    if (u->n >= 0) {
        snprintf(b, sizeof b, ",\"n\":%d", u->n);
        o = uv2_put(out, cap, o, b);
    }
    if (u->sc >= 0) {
        snprintf(b, sizeof b, ",\"sc\":%d", u->sc);
        o = uv2_put(out, cap, o, b);
    }
    if (u->lane) {
        snprintf(b, sizeof b, ",\"lx\":%d,\"ly\":%d,\"lk\":%.3f", uv2_int(u->lx), uv2_int(u->ly), (double)u->lk);
        o = uv2_put(out, cap, o, b);
    }
    if (o < 0) return 0;
    const int tail = 2;                         /* "]}" or "}" */
    if (u->txt[0]) {                            /* the text, cut to what the line still takes */
        char t[UV2_TXT_MAX + 1];
        int room = cap - o - tail - 1 - (int)sizeof(",\"txt\":\"\",\"more\":1") - 64;   /* 64: a box or two still fit after it */
        int len = (int)strlen(u->txt);
        int keep = uv2_utf8_cut(u->txt, len, room < 0 ? 0 : room);
        memcpy(t, u->txt, (size_t)keep);
        t[keep] = 0;
        int o2 = uv2_put(out, cap, o, ",\"txt\":");
        o2 = uv2_put_str(out, cap, o2, t);
        if (o2 > 0 && (u->more || keep < len)) o2 = uv2_put(out, cap, o2, ",\"more\":1");
        if (o2 > 0) o = o2;
        else out[o] = 0;
    }
    int boxes = 0;
    for (int i = 0; i < u->nobj; i++) {
        const uv2_box_t *x = &u->obj[i];
        int o2 = uv2_put(out, cap, o, boxes ? ",[" : ",\"o\":[[");
        o2 = uv2_put_str(out, cap, o2, x->type);
        snprintf(b, sizeof b, ",%d,%d,%d,%d,%d]", x->p, x->x, x->y, x->w, x->h);
        o2 = uv2_put(out, cap, o2, b);
        if (o2 < 0 || o2 + tail >= cap) {       /* no room for this one: the boxes end here */
            out[o] = 0;
            break;
        }
        o = o2;
        boxes++;
    }
    if (boxes) o = uv2_put(out, cap, o, "]");
    o = uv2_put(out, cap, o, "}");
    return o > 0 ? o : 0;
}

/* The line that switches it to function fn (one of k_uv2_fns[].fn), its line end and all: Object
 * Recognition takes its model ("nanodet_80class", M5Stack's 80 everyday things), the others an empty
 * argument. Its length, 0 if it does not fit. */
static inline int uv2_cmd(const char *fn, char *out, int cap)
{
    int obj = !strcmp(fn, "Object Recognition");
    int o = uv2_put(out, cap, 0, "{\"function\":");
    o = uv2_put_str(out, cap, o, fn);
    o = uv2_put(out, cap, o, obj ? ",\"args\":[\"nanodet_80class\"]}\n" : ",\"args\":\"\"}\n");
    return o > 0 ? o : 0;
}

/* A function's button label ("OBJECTS"), or its own name when it is none of the picker's. */
static inline const char *uv2_label(const char *fn)
{
    for (int i = 0; i < UV2_NFNS; i++)
        if (!strcmp(k_uv2_fns[i].fn, fn)) return k_uv2_fns[i].label;
    return fn;
}
