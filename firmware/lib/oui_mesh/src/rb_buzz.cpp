/*
 * rb_buzz.cpp - the board's BUZZER switch and the one gate every sound of its piezo goes through.
 * See rb_buzz.h. Host test: test/host/buzz_test.cpp (test/host/buzz_stub models the LEDC).
 */
#include "ouispy_exp.h"
#if OUISPY_EXP_CUSTOM_ALERT_TONES
#define RB_ALERT_CATALOG_IMPL
#endif
#include "rb_buzz.h"
#include "rb_led.h"   /* a mode's digitalWrite to the board's LED goes through its gate */

#include <Preferences.h>
#include <ctype.h>
#if OUISPY_EXP_CUSTOM_ALERT_TONES
#include <stdio.h>
#endif
#include <stdlib.h>
#include <string.h>
#include "esp_timer.h"
#include "soc/gpio_struct.h"
#include "soc/ledc_periph.h"
#if RB_BUZZ_STREAM
#include "esp_rom_gpio.h"
#endif

#define BUZZ_NS      "ouispy-bz"   /* the switch's NVS namespace and key, as every build before kept it */
#define BUZZ_KEY     "on"
#define BUZZ_VOL     "vol"
#define BUZZ_CMASK   "cmask"
#if OUISPY_EXP_CUSTOM_ALERT_TONES
#define BUZZ_CMASK32 "cmask32"
#endif
#define BUZZ_MODE    LEDC_LOW_SPEED_MODE
#define BUZZ_LCH     ((ledc_channel_t)RB_BUZZ_CH)
#define BUZZ_TIMER   LEDC_TIMER_0   /* RB_BUZZ_CH's (Arduino: channel / 2 % 4) */

/* ------------------------------------------------------------ the switch */
/* Read and written whole, in one order for every task and both cores (__atomic, SEQ_CST): the check
 * after a write sees a mute that came before the mute's own silencing write. */
static bool s_on = true;
static uint8_t s_vol = 45;
#if OUISPY_EXP_CUSTOM_ALERT_TONES
static uint32_t s_catMask = RB_CAT_MASK_DEFAULT;
static uint8_t s_catTone[RB_CAT_COUNT];   /* 0xFF = catalog default_tone */
static bool s_catToneInit;
#else
static uint16_t s_catMask = RB_CAT_MASK_ALL;
#endif
static bool s_loaded;
static uint32_t s_epoch;
/* Something other than rb_buzz_note set the channel up since its last note (a mode, tone()): the next
 * note sets the timer up afresh, at its own pitch and resolution. */
static bool s_touched;

static inline bool on_now(void) { return __atomic_load_n(&s_on, __ATOMIC_SEQ_CST); }
static inline void touch(void) { __atomic_store_n(&s_touched, true, __ATOMIC_SEQ_CST); }

bool rb_buzz_on(void) { return on_now(); }
uint32_t rb_buzz_epoch(void) { return __atomic_load_n(&s_epoch, __ATOMIC_SEQ_CST); }
uint8_t rb_buzz_vol(void) { return __atomic_load_n(&s_vol, __ATOMIC_SEQ_CST); }
#if OUISPY_EXP_CUSTOM_ALERT_TONES
static void cat_tones_init_defaults(void)
{
    if (__atomic_load_n(&s_catToneInit, __ATOMIC_SEQ_CST)) return;
    for (uint8_t i = 0; i < RB_CAT_COUNT; ++i) {
        __atomic_store_n(&s_catTone[i], (uint8_t)0xFF, __ATOMIC_SEQ_CST);
    }
    __atomic_store_n(&s_catToneInit, true, __ATOMIC_SEQ_CST);
}

static void tone_nvs_key(uint8_t cat, char out[16])
{
    snprintf(out, 16, "t_%s", k_rbAlertCats[cat].key);
}

uint32_t rb_buzz_cat_mask(void) { return __atomic_load_n(&s_catMask, __ATOMIC_SEQ_CST); }
uint8_t rb_buzz_cat_count(void) { return RB_CAT_COUNT; }
const RbAlertCatDef *rb_buzz_cat_def(uint8_t cat) { return cat < RB_CAT_COUNT ? &k_rbAlertCats[cat] : nullptr; }
uint8_t rb_buzz_cat_priority(uint8_t cat) { return cat < RB_CAT_COUNT ? k_rbAlertCats[cat].priority : 1; }
uint8_t rb_buzz_tone_count(void) { return RB_TONE_COUNT; }
const RbToneDef *rb_buzz_tone_def(uint8_t toneIdx) { return toneIdx < RB_TONE_COUNT ? &k_rbTones[toneIdx] : nullptr; }

int rb_buzz_tone_from_name(const char *name)
{
    if (!name || !*name) return -1;
    for (uint8_t i = 0; i < RB_TONE_COUNT; ++i) {
        if (!strcasecmp(name, k_rbTones[i].id)) return (int)i;
    }
    return -1;
}

uint8_t rb_buzz_cat_tone(uint8_t cat)
{
    if (cat >= RB_CAT_COUNT) return RB_TONE_OFF;
    cat_tones_init_defaults();
    uint8_t t = __atomic_load_n(&s_catTone[cat], __ATOMIC_SEQ_CST);
    if (t == 0xFF || t >= RB_TONE_COUNT) return k_rbAlertCats[cat].default_tone;
    return t;
}

const char *rb_buzz_cat_tone_name(uint8_t cat)
{
    uint8_t t = rb_buzz_cat_tone(cat);
    return t < RB_TONE_COUNT ? k_rbTones[t].id : k_rbTones[RB_TONE_OFF].id;
}
#else
uint16_t rb_buzz_cat_mask(void) { return __atomic_load_n(&s_catMask, __ATOMIC_SEQ_CST); }
#endif
bool rb_buzz_cat_on(uint8_t cat)
{
    if (!on_now() || cat >= RB_CAT_COUNT) return false;
    return ((rb_buzz_cat_mask() >> cat) & 1u) != 0;
}

/* Perceptual/logarithmic duty scaling for a piezo buzzer (11 stops from 0..100%). */
uint32_t rb_buzz_scale_duty_for_vol(uint32_t duty, uint8_t vol_pct)
{
    if (!duty || !vol_pct) return 0;
    if (vol_pct > 100) vol_pct = 100;
    static const uint16_t k_gain[11] = { 0, 2, 4, 8, 16, 32, 64, 120, 210, 340, 512 };
    uint32_t gain;
    if (vol_pct == 100) {
        gain = 512;
    } else {
        uint8_t idx = vol_pct / 10;
        uint8_t rem = vol_pct % 10;
        gain = k_gain[idx] + ((uint32_t)(k_gain[idx + 1] - k_gain[idx]) * rem + 5) / 10;
    }
    uint32_t scaled = (duty * gain + 256) / 512;
    return scaled ? scaled : 1;
}

static bool str_contains_ci(const char *hay, const char *needle)
{
    if (!hay || !needle || !*needle) return false;
    for (const char *h = hay; *h; ++h) {
        const char *a = h;
        const char *b = needle;
        while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) {
            ++a;
            ++b;
        }
        if (!*b) return true;
    }
    return false;
}

#if OUISPY_EXP_CUSTOM_ALERT_TONES
static bool str_starts_ci(const char *s, const char *prefix)
{
    if (!s || !prefix || !*prefix) return false;
    while (*prefix) {
        if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return false;
        ++s;
        ++prefix;
    }
    return true;
}

static void strip_sep_lower(const char *src, char *dst, size_t cap)
{
    if (!dst || !cap) return;
    size_t k = 0;
    if (src) {
        for (const char *p = src; *p && k + 1 < cap; ++p) {
            if (*p == ':' || *p == '-') continue;
            dst[k++] = (char)tolower((unsigned char)*p);
        }
    }
    dst[k] = '\0';
}

/* If desc begins with any category's preset prefix (e.g. "Police gear: ..."), return the body after it
 * so cross-preset items classify by their device terms rather than their parent preset label. */
static const char *strip_preset_prefix(const char *desc)
{
    if (!desc) return "";
    for (uint8_t i = 0; i < RB_CAT_COUNT; ++i) {
        const RbAlertCatDef &c = k_rbAlertCats[i];
        for (uint8_t j = 0; j < c.preset_prefix_count; ++j) {
            const char *p = c.preset_prefixes[j];
            if (str_starts_ci(desc, p)) {
                const char *rest = desc + strlen(p);
                while (*rest == ' ' || *rest == '\t') ++rest;
                return rest;
            }
        }
    }
    return desc;
}

uint8_t rb_buzz_classify(const char *desc, const char *match)
{
    const char *d = desc ? desc : "";
    const char *m = match ? match : "";
    const char *body = strip_preset_prefix(d);
    char mNorm[64];
    strip_sep_lower(m, mNorm, sizeof(mNorm));

    /* Pass 1: exact matches, tokens (raw & colon/dash-stripped), and device terms on prefix-stripped body. */
    for (uint8_t ord = 0; ord < RB_CAT_COUNT; ++ord) {
        const RbAlertCatDef &c = k_rbAlertCats[k_rbClassifyOrder[ord]];
        for (uint8_t i = 0; i < c.exact_match_count; ++i) {
            if (!strcasecmp(m, c.exact_matches[i])) return c.id;
        }
        for (uint8_t i = 0; i < c.match_token_count; ++i) {
            const char *tok = c.match_tokens[i];
            if (str_contains_ci(m, tok) || str_contains_ci(mNorm, tok)) return c.id;
        }
        for (uint8_t i = 0; i < c.match_term_count; ++i) {
            const char *term = c.match_terms[i];
            if (str_contains_ci(body, term) || str_contains_ci(m, term)) return c.id;
        }
    }

    /* Pass 2: preset prefix fallback so new signatures added to any preset inherit its category automatically. */
    for (uint8_t ord = 0; ord < RB_CAT_COUNT; ++ord) {
        const RbAlertCatDef &c = k_rbAlertCats[k_rbClassifyOrder[ord]];
        for (uint8_t i = 0; i < c.preset_prefix_count; ++i) {
            if (str_starts_ci(d, c.preset_prefixes[i])) return c.id;
        }
    }
    return RB_CAT_HIT;
}

const char *rb_buzz_cat_name(uint8_t cat)
{
    if (cat < RB_CAT_COUNT) return k_rbAlertCats[cat].key;
    return k_rbAlertCats[RB_CAT_HIT].key;
}

int rb_buzz_cat_from_name(const char *name)
{
    if (!name || !*name) return -1;
    for (uint8_t i = 0; i < RB_CAT_COUNT; ++i) {
        const RbAlertCatDef &c = k_rbAlertCats[i];
        if (!strcasecmp(name, c.key)) return (int)c.id;
        for (uint8_t j = 0; j < c.alias_count; ++j) {
            if (!strcasecmp(name, c.aliases[j])) return (int)c.id;
        }
    }
    return -1;
}

static bool parse_uint_token(const char **pp, uint32_t *out)
{
    const char *p = *pp;
    while (*p == ' ' || *p == '\t') ++p;
    if (!isdigit((unsigned char)*p)) return false;
    uint32_t val = 0;
    while (isdigit((unsigned char)*p)) {
        uint32_t d = (uint32_t)(*p - '0');
        if (val > 1000000u) return false;
        val = val * 10u + d;
        ++p;
    }
    *out = val;
    *pp = p;
    return true;
}

int rb_buzz_parse_seq(const char *spec, RbNote *out, uint8_t maxNotes)
{
    if (!spec || !out || !maxNotes) return -1;
    uint8_t limit = maxNotes < RB_SEQ_MAX_NOTES ? maxNotes : RB_SEQ_MAX_NOTES;
    const char *p = spec;
    while (*p == ' ' || *p == '\t') ++p;
    if (!*p) return -1;

    uint8_t count = 0;
    uint32_t totalMs = 0;
    for (;;) {
        if (count >= limit) return -1;
        uint32_t hz = 0, ms = 0;
        if (!parse_uint_token(&p, &hz)) return -1;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p != ':') return -1;
        ++p;
        if (!parse_uint_token(&p, &ms)) return -1;
        while (*p == ' ' || *p == '\t') ++p;

        if (hz != 0 && (hz < RB_SEQ_MIN_HZ || hz > RB_SEQ_MAX_HZ)) return -1;
        if (ms < RB_SEQ_MIN_MS || ms > RB_SEQ_MAX_MS) return -1;
        if (totalMs + ms > RB_SEQ_MAX_TOTAL_MS) return -1;
        totalMs += ms;

        out[count].hz = (uint16_t)hz;
        out[count].ms = (uint16_t)ms;
        count++;

        if (*p == '\0') break;
        if (*p != ',') return -1;
        ++p;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) return -1;
    }
    return (int)count;
}
#else
static bool any_ci(const char *desc, const char *match, const char *const *terms, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (str_contains_ci(desc, terms[i]) || str_contains_ci(match, terms[i])) return true;
    }
    return false;
}

uint8_t rb_buzz_classify(const char *desc, const char *match)
{
    static const char *const k_flock[] = {
        "flock", "alpr", "penguin", "fs ext", "fs-", "raven", "pigvision", "genetec", "plate reader",
        "09c8", "e8ccbb38", "3100", "3200", "3300", "3400", "3500",
        "b4:1e:52", "b41e52", "58:8e:81", "588e81", "82:6b:f2", "826bf2",
        "00:bf:15", "00bf15", "0c:bf:15", "0cbf15",
    };
    static const char *const k_police[] = {
        "axon", "taser", "motorola", "i-pro", "ipro", "watchguard", "digital ally",
        "bodyworn", "shotspotter", "police", "body cam", "bwc",
        "00:25:df", "0025df", "d4:2d:c5", "d42dc5", "034d", "fc81", "fe6b", "fe6c",
    };
    static const char *const k_glasses[] = {
        "meta", "ray-ban", "rayban", "wayfarer", "oakley", "spectacles", "snap", "even realities",
        "vuzix", "gopro", "insta360", "plaud", "wearable", "glasses",
        "0d53", "fd5f", "03c2", "fe45",
    };
    static const char *const k_tracker[] = {
        "airtag", "find my", "find hub", "smarttag", "tile", "chipolo", "pebblebee",
        "dult", "tracker", "airpods", "004c:1219", "feaa:4", "fd5a", "fd59", "feed", "feec", "fcb2",
    };
    static const char *const k_drone[] = {
        "drone", "remote id", "dji", "skydio", "parrot", "teal", "fffa", "08aa", "rid",
    };
    if (any_ci(desc, match, k_flock, sizeof(k_flock) / sizeof(k_flock[0]))) return RB_CAT_FLOCK;
    if (any_ci(desc, match, k_police, sizeof(k_police) / sizeof(k_police[0]))) return RB_CAT_POLICE;
    if (any_ci(desc, match, k_glasses, sizeof(k_glasses) / sizeof(k_glasses[0]))) return RB_CAT_GLASSES;
    if (any_ci(desc, match, k_tracker, sizeof(k_tracker) / sizeof(k_tracker[0]))) return RB_CAT_TRACKER;
    if (any_ci(desc, match, k_drone, sizeof(k_drone) / sizeof(k_drone[0]))) return RB_CAT_DRONE;
    return RB_CAT_HIT;
}

const char *rb_buzz_cat_name(uint8_t cat)
{
    switch (cat) {
    case RB_CAT_HIT:     return "hit";
    case RB_CAT_FLOCK:   return "flock";
    case RB_CAT_POLICE:  return "police";
    case RB_CAT_GLASSES: return "glasses";
    case RB_CAT_TRACKER: return "tracker";
    case RB_CAT_DRONE:   return "drone";
    case RB_CAT_FOLLOW:  return "follow";
    default:             return "hit";
    }
}

int rb_buzz_cat_from_name(const char *name)
{
    if (!name || !*name) return -1;
    if (!strcasecmp(name, "hit") || !strcasecmp(name, "other")) return RB_CAT_HIT;
    if (!strcasecmp(name, "flock") || !strcasecmp(name, "alpr")) return RB_CAT_FLOCK;
    if (!strcasecmp(name, "police") || !strcasecmp(name, "axon")) return RB_CAT_POLICE;
    if (!strcasecmp(name, "glasses") || !strcasecmp(name, "wearable") || !strcasecmp(name, "meta")) return RB_CAT_GLASSES;
    if (!strcasecmp(name, "tracker") || !strcasecmp(name, "airtag")) return RB_CAT_TRACKER;
    if (!strcasecmp(name, "drone") || !strcasecmp(name, "rid")) return RB_CAT_DRONE;
    if (!strcasecmp(name, "follow") || !strcasecmp(name, "following")) return RB_CAT_FOLLOW;
    return -1;
}
#endif

/* The channel's duty to nothing, by IDF's own calls: Arduino's ledcWrite writes 1, not 0, on a channel
 * it never set up itself (its resolution 0 there, and 0 its "full on"). */
static void zero(void)
{
    ledc_set_duty(BUZZ_MODE, BUZZ_LCH, 0);
    ledc_update_duty(BUZZ_MODE, BUZZ_LCH);
}

#if RB_BUZZ_STREAM
static uint32_t s_sig, s_was;      /* the stream's signal, and what the pin was on before it */
static bool s_high;                /* a mode holds the pin high by hand */

static inline uint32_t pin_on(void) { return GPIO.func_out_sel_cfg[RB_BUZZ_PIN].func_sel; }
static inline uint32_t channel_sig(void) { return (uint32_t)ledc_periph_signal[BUZZ_MODE].sig_out0_idx + RB_BUZZ_CH; }

/* The pin from the stream, if it has it: to the channel if that sounds (a note may have put the pin there just as the
 * stream took it), else as it was before. */
static void pin_back(void)
{
    const uint32_t sig = __atomic_load_n(&s_sig, __ATOMIC_SEQ_CST);
    if (!sig || pin_on() != sig) return;
    const bool note = !__atomic_load_n(&s_high, __ATOMIC_SEQ_CST) && ledc_get_duty(BUZZ_MODE, BUZZ_LCH);
    esp_rom_gpio_connect_out_signal(RB_BUZZ_PIN, note ? channel_sig() : __atomic_load_n(&s_was, __ATOMIC_SEQ_CST), false, false);
}
#else
static inline void pin_back(void) {}
#endif

/* Everything the piezo could be playing, stopped: the channel to nothing, and the pin low in case a
 * mode drives it as a plain output (a level written while the pin is on the channel changes nothing). */
static void silence(void)
{
    pin_back();
    zero();
    digitalWrite(RB_BUZZ_PIN, LOW);
}

void rb_buzz_load(void)
{
    if (__atomic_exchange_n(&s_loaded, true, __ATOMIC_SEQ_CST)) return;
#if OUISPY_EXP_CUSTOM_ALERT_TONES
    cat_tones_init_defaults();
    Preferences p;
    bool on = true;
    uint8_t vol = 45;
    uint32_t mask = RB_CAT_MASK_DEFAULT;
    uint8_t tones[RB_CAT_COUNT];
    for (uint8_t i = 0; i < RB_CAT_COUNT; ++i) tones[i] = 0xFF;

    if (p.begin(BUZZ_NS, true)) {   /* (no namespace yet: never set, so on, 45%, default mask/tones) */
        on = p.getBool(BUZZ_KEY, true);
        vol = p.getUChar(BUZZ_VOL, 45);
        if (vol > 100) vol = 100;
        if (p.isKey(BUZZ_CMASK32)) {
            mask = p.getUInt(BUZZ_CMASK32, RB_CAT_MASK_DEFAULT) & RB_CAT_MASK_ALL;
        } else if (p.isKey(BUZZ_CMASK)) {
            uint16_t legacy = p.getUShort(BUZZ_CMASK, (uint16_t)(RB_CAT_MASK_DEFAULT & 0x7Fu));
            mask = (((uint32_t)(legacy & 0x7Fu)) | (RB_CAT_MASK_DEFAULT & ~0x7Fu)) & RB_CAT_MASK_ALL;
        }
        char key[16];
        char val[24];
        for (uint8_t i = 0; i < RB_CAT_COUNT; ++i) {
            tone_nvs_key(i, key);
            if (!p.isKey(key)) continue;
            val[0] = '\0';
            p.getString(key, val, sizeof(val));
            int idx = rb_buzz_tone_from_name(val);
            if (idx >= 0) tones[i] = (uint8_t)idx;
        }
        p.end();
    }
    __atomic_store_n(&s_on, on, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_vol, vol, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_catMask, mask, __ATOMIC_SEQ_CST);
    for (uint8_t i = 0; i < RB_CAT_COUNT; ++i) {
        __atomic_store_n(&s_catTone[i], tones[i], __ATOMIC_SEQ_CST);
    }
#else
    Preferences p;
    bool on = true;
    uint8_t vol = 45;
    uint16_t mask = RB_CAT_MASK_ALL;
    if (p.begin(BUZZ_NS, true)) {   /* (no namespace yet: never set, so on, 45%, all categories) */
        on = p.getBool(BUZZ_KEY, true);
        vol = p.getUChar(BUZZ_VOL, 45);
        if (vol > 100) vol = 100;
        mask = (uint16_t)(p.getUShort(BUZZ_CMASK, RB_CAT_MASK_ALL) & RB_CAT_MASK_ALL);
        p.end();
    }
    __atomic_store_n(&s_on, on, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_vol, vol, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_catMask, mask, __ATOMIC_SEQ_CST);
#endif
    __atomic_add_fetch(&s_epoch, 1, __ATOMIC_SEQ_CST);
}

bool rb_buzz_set(bool on)
{
    __atomic_store_n(&s_loaded, true, __ATOMIC_SEQ_CST);   /* a load after this keeps what was set */
    __atomic_store_n(&s_on, on, __ATOMIC_SEQ_CST);         /* first: every write from here is checked against it */
    __atomic_add_fetch(&s_epoch, 1, __ATOMIC_SEQ_CST);
    if (!on) silence();                                     /* then what sounds now */
    Preferences p;
    if (!p.begin(BUZZ_NS, false)) return false;
    bool saved = p.putBool(BUZZ_KEY, on) == 1;
    p.end();
    return saved;
}

bool rb_buzz_set_vol(uint8_t pct)
{
    if (pct > 100) pct = 100;
    __atomic_store_n(&s_loaded, true, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_vol, pct, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&s_epoch, 1, __ATOMIC_SEQ_CST);
    if (!pct) silence();
    Preferences p;
    if (!p.begin(BUZZ_NS, false)) return false;
    bool saved = p.putUChar(BUZZ_VOL, pct) == 1;
    p.end();
    return saved;
}

#if OUISPY_EXP_CUSTOM_ALERT_TONES
bool rb_buzz_set_cat_mask(uint32_t mask)
{
    mask &= RB_CAT_MASK_ALL;
    __atomic_store_n(&s_loaded, true, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_catMask, mask, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&s_epoch, 1, __ATOMIC_SEQ_CST);
    Preferences p;
    if (!p.begin(BUZZ_NS, false)) return false;
    bool saved32 = p.putUInt(BUZZ_CMASK32, mask) == 4;
    bool saved16 = p.putUShort(BUZZ_CMASK, (uint16_t)(mask & 0xFFFFu)) == 2;
    p.end();
    return saved32 && saved16;
}

bool rb_buzz_set_cat(uint8_t cat, bool on)
{
    if (cat >= RB_CAT_COUNT) return false;
    uint32_t cur = rb_buzz_cat_mask();
    uint32_t bit = 1u << cat;
    uint32_t next = on ? (cur | bit) : (cur & ~bit);
    return rb_buzz_set_cat_mask(next);
}

bool rb_buzz_set_cat_tone(uint8_t cat, uint8_t toneIdx)
{
    if (cat >= RB_CAT_COUNT || toneIdx >= RB_TONE_COUNT) return false;
    cat_tones_init_defaults();
    __atomic_store_n(&s_loaded, true, __ATOMIC_SEQ_CST);
    const bool isDefault = (toneIdx == k_rbAlertCats[cat].default_tone);
    __atomic_store_n(&s_catTone[cat], isDefault ? (uint8_t)0xFF : toneIdx, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&s_epoch, 1, __ATOMIC_SEQ_CST);
    Preferences p;
    if (!p.begin(BUZZ_NS, false)) return false;
    char key[16];
    tone_nvs_key(cat, key);
    bool saved = true;
    if (isDefault) {
        if (p.isKey(key)) saved = p.remove(key);
    } else {
        const char *id = k_rbTones[toneIdx].id;
        saved = p.putString(key, id) == strlen(id);
    }
    p.end();
    return saved;
}

bool rb_buzz_reset_cat_tones(void)
{
    cat_tones_init_defaults();
    __atomic_store_n(&s_loaded, true, __ATOMIC_SEQ_CST);
    for (uint8_t i = 0; i < RB_CAT_COUNT; ++i) {
        __atomic_store_n(&s_catTone[i], (uint8_t)0xFF, __ATOMIC_SEQ_CST);
    }
    __atomic_add_fetch(&s_epoch, 1, __ATOMIC_SEQ_CST);
    Preferences p;
    if (!p.begin(BUZZ_NS, false)) return false;
    bool allOk = true;
    char key[16];
    for (uint8_t i = 0; i < RB_CAT_COUNT; ++i) {
        tone_nvs_key(i, key);
        if (p.isKey(key) && !p.remove(key)) allOk = false;
    }
    p.end();
    return allOk;
}
#else
bool rb_buzz_set_cat_mask(uint16_t mask)
{
    mask = (uint16_t)(mask & RB_CAT_MASK_ALL);
    __atomic_store_n(&s_loaded, true, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_catMask, mask, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&s_epoch, 1, __ATOMIC_SEQ_CST);
    Preferences p;
    if (!p.begin(BUZZ_NS, false)) return false;
    bool saved = p.putUShort(BUZZ_CMASK, mask) == 2;
    p.end();
    return saved;
}

bool rb_buzz_set_cat(uint8_t cat, bool on)
{
    if (cat >= RB_CAT_COUNT) return false;
    uint16_t cur = rb_buzz_cat_mask();
    uint16_t bit = (uint16_t)(1u << cat);
    uint16_t next = on ? (uint16_t)(cur | bit) : (uint16_t)(cur & ~bit);
    return rb_buzz_set_cat_mask(next);
}
#endif

/* ------------------------------------------------- the modes' timer, kept */
/* The timer as the modes last set it up (ledcSetup, ledcWriteTone, tone(), IDF's timer config or its
 * frequency). A mode that sets it up once and then writes only a duty finds it so again, though a shell
 * note set it its own way in between (10 bits, its pitch): it is put back before the mode's next duty.
 * The Detector sets 2 kHz at 8 bits as it starts and beeps with a duty of 127, half the period; after any
 * shell note that was an eighth of it, a beep some 8 dB down. A mesh home beeps for every remote's
 * detection (rb_mesh.cpp meshReport), so its Detector was nearly always so: the hub's bench, 2026-12-08,
 * the home Recon "not beeping like it should" with the switch on, the other Recon fine. */
static portMUX_TYPE s_kMux = portMUX_INITIALIZER_UNLOCKED;
static bool s_kSet;                /* a mode set the timer up since the start */
static bool s_kIdf;                /* through IDF's own timer config (its clock too), else Arduino's ledcSetup */
static ledc_timer_config_t s_kT;   /* its pitch and resolution (all of it, through IDF) */
static bool s_shellTimer;          /* a shell note set the timer its own way since a mode last did */

/* A mode's set-up, kept: first, so a shell note from here on is put right before the mode's next duty. */
static void keep(bool idf, const ledc_timer_config_t &t)
{
    portENTER_CRITICAL(&s_kMux);
    s_kSet = true;
    s_kIdf = idf;
    s_kT = t;
    portEXIT_CRITICAL(&s_kMux);
    __atomic_store_n(&s_shellTimer, false, __ATOMIC_SEQ_CST);
}

static void keep_arduino(uint32_t hz, uint8_t bits)
{
    ledc_timer_config_t t = {};
    t.speed_mode = BUZZ_MODE;
    t.timer_num = BUZZ_TIMER;
    t.freq_hz = hz;
    t.duty_resolution = (ledc_timer_bit_t)bits;
    keep(false, t);
}

/* Before a mode's duty: its timer back, if a shell note changed it since. The shells' next note then sets
 * its own up again (touch: it may have looked before this). */
static void kept_back(void)
{
    if (!__atomic_exchange_n(&s_shellTimer, false, __ATOMIC_SEQ_CST)) return;
    portENTER_CRITICAL(&s_kMux);
    bool set = s_kSet, idf = s_kIdf;
    ledc_timer_config_t t = s_kT;
    portEXIT_CRITICAL(&s_kMux);
    if (!set) return;
    if (idf) ledc_timer_config(&t);
    else ledcSetup(RB_BUZZ_CH, t.freq_hz, (uint8_t)t.duty_resolution);
    touch();
}

/* ------------------------------------------------------- the shells' notes */
static uint16_t s_noteHz;   /* the pitch rb_buzz_note left sounding; 0 silent */
static int64_t s_firstUs;   /* the first note that sounded since power-up (written once, by the note's one caller) */

int64_t rb_buzz_first_note_us(void) { return s_firstUs; }

/* The pin is on the channel (one register read). A mode lets go of it as it stops (mode_manager.cpp
 * releaseRadios: ledcDetachPin, then a plain low output); each note puts it back. */
static bool pin_ours(void)
{
    return GPIO.func_out_sel_cfg[RB_BUZZ_PIN].func_sel == (uint32_t)ledc_periph_signal[BUZZ_MODE].sig_out0_idx + RB_BUZZ_CH;
}

void rb_buzz_note(uint16_t hz, uint16_t duty)
{
    if (!hz || !duty || !on_now()) {
        zero();
        s_noteHz = 0;
        return;
    }
    duty = (uint16_t)rb_buzz_scale_duty_for_vol(duty, rb_buzz_vol());
    if (!duty) {
        zero();
        s_noteHz = 0;
        return;
    }
    if (!pin_ours()) ledcAttachPin(RB_BUZZ_PIN, RB_BUZZ_CH);
    bool fresh = __atomic_exchange_n(&s_touched, false, __ATOMIC_SEQ_CST) || !s_noteHz;
    if (!fresh) {   /* the timer still at the pitch this left: else something else set it meanwhile */
        uint32_t at = ledc_get_freq(BUZZ_MODE, BUZZ_TIMER);
        fresh = abs((int)at - (int)s_noteHz) > s_noteHz / 50 + 1;
    }
    if (fresh) ledcSetup(RB_BUZZ_CH, hz, 10);   /* 10 bits, no duty yet: the duty below is the note's */
    else if (hz != s_noteHz) ledc_set_freq(BUZZ_MODE, BUZZ_TIMER, hz);
    /* after the change, so a mode's next duty always finds it said (kept_back) */
    if (fresh || hz != s_noteHz) __atomic_store_n(&s_shellTimer, true, __ATOMIC_SEQ_CST);
    s_noteHz = hz;
    ledcWrite(RB_BUZZ_CH, duty);
    if (!on_now()) {   /* muted meanwhile */
        zero();
        s_noteHz = 0;
    } else if (!s_firstUs) {
        s_firstUs = esp_timer_get_time();
    }
}

/* ------------------------------------------------------------ the modes */
static inline bool is_ch(ledc_mode_t m, int ch) { return m == BUZZ_MODE && ch == RB_BUZZ_CH; }
static inline bool is_timer(ledc_mode_t m, ledc_timer_t t) { return m == BUZZ_MODE && t == BUZZ_TIMER; }

/* The modes held silent (the start: rb_buzz.h). Nothing of theirs is written meanwhile. What they set up is
 * kept as ever, but not on the timer: said as a shell note's, so it goes back on before their next duty. */
static bool s_held;

static inline bool held(void) { return __atomic_load_n(&s_held, __ATOMIC_SEQ_CST); }
static inline void kept_off(void) { __atomic_store_n(&s_shellTimer, true, __ATOMIC_SEQ_CST); }

void rb_buzz_modes_hold(bool on)
{
    __atomic_store_n(&s_held, on, __ATOMIC_SEQ_CST);
    if (!on) __atomic_add_fetch(&s_epoch, 1, __ATOMIC_SEQ_CST);   /* a player that writes only on a change writes again */
    else if (!s_noteHz) zero();   /* (a mode's note that sounds now: its own end would not come through) */
}

/* The running mode's octaves up (rb_buzz_mode_octaves): each pitch it sets is moved here, once, as it
 * goes to the timer, so what is kept (kept_back) is the moved one. */
static uint8_t s_oct;

void rb_buzz_mode_octaves(uint8_t n)
{
    __atomic_store_n(&s_oct, (uint8_t)(RB_PIEZO_HZ ? (n > 3 ? 3 : n) : 0), __ATOMIC_SEQ_CST);
}

uint32_t rb_buzz_mode_hz(uint32_t hz)
{
    uint8_t n = __atomic_load_n(&s_oct, __ATOMIC_SEQ_CST);
    while (n && (hz << n) > (uint32_t)RB_PIEZO_TOP) n--;   /* (n is 0 where RB_PIEZO_HZ is) */
    return hz << n;
}

void rb_buzz_ledc_write(uint8_t ch, uint32_t duty)
{
    if (ch != RB_BUZZ_CH) {
        ledcWrite(ch, duty);
        return;
    }
    if (held()) return;
    touch();
    if (duty && !on_now()) duty = 0;
    if (duty) duty = rb_buzz_scale_duty_for_vol(duty, rb_buzz_vol());
    if (duty) {
        kept_back();   /* the timer as this mode set it up */
        ledcWrite(ch, duty);
    } else {
        zero();
    }
    if (duty && !on_now()) zero();
}

/* Arduino's: the timer set up at 10 bits and hz, then scaled by rb_buzz_vol(). Muted, the timer still as the mode
 * expects it (its later writes are checked here too), and nothing on. */
uint32_t rb_buzz_ledc_write_tone(uint8_t ch, uint32_t hz)
{
    if (ch != RB_BUZZ_CH) return ledcWriteTone(ch, hz);
    if (held()) {
        if (!hz) return 0;
        hz = rb_buzz_mode_hz(hz);
        keep_arduino(hz, 10);
        kept_off();
        return hz;
    }
    touch();
    if (!hz) {
        zero();
        return 0;
    }
    hz = rb_buzz_mode_hz(hz);
    keep_arduino(hz, 10);
    if (!on_now()) {
        uint32_t f = ledcSetup(ch, hz, 10);
        zero();
        return f;
    }
    uint32_t f = ledcSetup(ch, hz, 10);
    uint32_t d = rb_buzz_scale_duty_for_vol(512, rb_buzz_vol());
    if (d) ledcWrite(ch, d);
    else zero();
    if (!on_now() || !d) zero();
    return f;
}

uint32_t rb_buzz_ledc_setup(uint8_t ch, uint32_t hz, uint8_t bits)
{
    if (ch != RB_BUZZ_CH) return ledcSetup(ch, hz, bits);
    if (held()) {
        hz = rb_buzz_mode_hz(hz);
        keep_arduino(hz, bits);
        kept_off();
        return hz;
    }
    touch();
    hz = rb_buzz_mode_hz(hz);
    keep_arduino(hz, bits);
    uint32_t f = ledcSetup(ch, hz, bits);
    if (!on_now()) zero();
    return f;
}

/* Arduino's attach keeps the channel's duty as it reads it: read before a mute, written after it. */
void rb_buzz_ledc_attach_pin(uint8_t pin, uint8_t ch)
{
    if (ch != RB_BUZZ_CH) {
        ledcAttachPin(pin, ch);
        return;
    }
    if (held()) return;                           /* (the shell has it on the channel already, and each note puts it back) */
    touch();
    ledcAttachPin(pin, ch);
    if (!on_now()) zero();
}

void rb_buzz_digital_write(uint8_t pin, uint8_t val)
{
    if (pin == RB_LED_PIN) {                      /* the board's LED: the LED switch's gate (rb_led.h) */
        rb_led_pin_write(val);
        return;
    }
    if (pin == RB_BUZZ_PIN && held()) return;
#if RB_BUZZ_STREAM
    if (pin == RB_BUZZ_PIN) __atomic_store_n(&s_high, val != LOW, __ATOMIC_SEQ_CST);
#endif
    if (pin != RB_BUZZ_PIN || val == LOW) {
        digitalWrite(pin, val);
        return;
    }
    if (!on_now()) val = LOW;
    digitalWrite(pin, val);
    if (val != LOW && !on_now()) digitalWrite(pin, LOW);
}

esp_err_t rb_buzz_ledc_set_duty(ledc_mode_t mode, ledc_channel_t ch, uint32_t duty)
{
    if (!is_ch(mode, ch)) return ledc_set_duty(mode, ch, duty);
    if (held()) return ESP_OK;
    touch();
    if (duty && !on_now()) duty = 0;
    if (duty) duty = rb_buzz_scale_duty_for_vol(duty, rb_buzz_vol());
    if (duty) kept_back();
    esp_err_t e = ledc_set_duty(mode, ch, duty);
    if (duty && !on_now()) zero();
    return e;
}

esp_err_t rb_buzz_ledc_update_duty(ledc_mode_t mode, ledc_channel_t ch)
{
    if (!is_ch(mode, ch)) return ledc_update_duty(mode, ch);
    if (held()) return ESP_OK;
    touch();
    if (!on_now()) ledc_set_duty(mode, ch, 0);   /* a duty set before the mute: not this one */
    esp_err_t e = ledc_update_duty(mode, ch);
    if (!on_now()) zero();
    return e;
}

esp_err_t rb_buzz_ledc_channel_config(const ledc_channel_config_t *conf)
{
    if (!conf || !is_ch(conf->speed_mode, conf->channel)) return ledc_channel_config(conf);
    if (held()) return ESP_OK;                    /* (the shell set the same channel up, on the same pin and timer) */
    touch();
    ledc_channel_config_t c = *conf;
    if (c.duty && !on_now()) c.duty = 0;
    if (c.duty) c.duty = rb_buzz_scale_duty_for_vol(c.duty, rb_buzz_vol());
    if (c.duty) kept_back();
    esp_err_t e = ledc_channel_config(&c);
    if (c.duty && !on_now()) zero();
    return e;
}

esp_err_t rb_buzz_ledc_timer_config(const ledc_timer_config_t *conf)
{
    bool ours = conf && is_timer(conf->speed_mode, conf->timer_num);
    if (!ours) return ledc_timer_config(conf);
    const bool off = held();
    if (!off) touch();
    ledc_timer_config_t t = *conf;
    t.freq_hz = rb_buzz_mode_hz(t.freq_hz);
    keep(true, t);
    if (off) {
        kept_off();
        return ESP_OK;
    }
    esp_err_t e = ledc_timer_config(&t);
    if (!on_now()) zero();
    return e;
}

esp_err_t rb_buzz_ledc_set_freq(ledc_mode_t mode, ledc_timer_t timer, uint32_t hz)
{
    bool ours = is_timer(mode, timer);
    if (ours) {
        const bool off = held();
        if (!off) touch();
        hz = rb_buzz_mode_hz(hz);
        portENTER_CRITICAL(&s_kMux);
        if (s_kSet) s_kT.freq_hz = hz;   /* (the resolution as the mode set it up) */
        portEXIT_CRITICAL(&s_kMux);
        __atomic_store_n(&s_shellTimer, off, __ATOMIC_SEQ_CST);
        if (off) return ESP_OK;
    }
    esp_err_t e = ledc_set_freq(mode, timer, hz);
    if (ours && !on_now()) zero();
    return e;
}

#if RB_BUZZ_STREAM
/* ------------------------------------------- another peripheral's stream */
static int sounds_now(void)
{
    if (!on_now()) return RB_BUZZ_MUTED;
    return __atomic_load_n(&s_high, __ATOMIC_SEQ_CST) || ledc_get_duty(BUZZ_MODE, BUZZ_LCH) ? RB_BUZZ_OWN : RB_BUZZ_FREE;
}

/* What was first, then the stream's signal, then a look whether a mute or a note came in between: so a mute ends
 * silent in any order, and a note that found the pin still its own has it back the next time round. */
int rb_buzz_stream(uint32_t sig, bool take)
{
    int now = sounds_now();
    if (now != RB_BUZZ_FREE || !take) {
        pin_back();
        return now;
    }
    const uint32_t on = pin_on();
    if (on == sig) return now;
    if (on != channel_sig()) pinMode(RB_BUZZ_PIN, OUTPUT);   /* (let go, or never used yet) */
    __atomic_store_n(&s_was, on, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_sig, sig, __ATOMIC_SEQ_CST);
    esp_rom_gpio_connect_out_signal(RB_BUZZ_PIN, sig, false, false);
    now = sounds_now();
    if (now != RB_BUZZ_FREE) pin_back();
    return now;
}

bool rb_buzz_streaming(uint32_t sig) { return pin_on() == sig; }
#endif

/* ------------------------------------------------------- tone() and noTone() */
/* As Arduino's core plays them (cores/esp32/Tone.cpp): in the order called; a tone takes the pin onto
 * the channel and sounds at once; one with a time holds the next until it ends, then the channel goes
 * to nothing; noTone puts it to nothing. Played by an esp_timer of this file's (its task writes; the
 * callers only queue), and every write through the gate above: muted, the tones keep their times
 * silently, and the next one after the switch goes on again sounds. Unlike the core, a tone's end
 * leaves the pin on the channel (silent): the core let it go, and a pin let go as a mode's beep ended
 * cut the shell's note that had just taken it. */
#define TQ_LEN 64

typedef struct {
    uint32_t hz, ms;
    uint8_t pin;
    bool end;   /* noTone */
} tq_msg_t;

static tq_msg_t s_tq[TQ_LEN];
static uint8_t s_tqHead, s_tqN;
static bool s_tArmed;        /* the timer is set or its task runs: it plays what is queued without a kick */
static bool s_tHold;         /* a tone with a time sounds: the timer's next run ends it */
static uint32_t s_tGen;      /* moved on by rb_buzz_tones_stop: a tone started before it is cut */
static esp_timer_handle_t s_tTimer;
static portMUX_TYPE s_tMux = portMUX_INITIALIZER_UNLOCKED;

static void tone_pump(void *);

static bool tone_timer(void)
{
    if (__atomic_load_n(&s_tTimer, __ATOMIC_ACQUIRE)) return true;
    esp_timer_create_args_t a = {};
    a.callback = tone_pump;
    a.name = "rb_tones";
    esp_timer_handle_t t = NULL;
    if (esp_timer_create(&a, &t) != ESP_OK) return false;
    esp_timer_handle_t none = NULL;
    if (!__atomic_compare_exchange_n(&s_tTimer, &none, t, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        esp_timer_delete(t);   /* another caller made it first */
    return true;
}

/* The timer at us from now, whether or not it was set (its own task may have set it meanwhile). */
static void tone_arm(uint64_t us)
{
    if (esp_timer_start_once(s_tTimer, us) != ESP_OK) {
        esp_timer_stop(s_tTimer);
        esp_timer_start_once(s_tTimer, us);
    }
}

static void tone_pump(void *)
{
    for (;;) {
        tq_msg_t m = {};
        bool ending, have;
        uint32_t gen;
        portENTER_CRITICAL(&s_tMux);
        ending = s_tHold;
        s_tHold = false;
        have = s_tqN > 0;
        if (have) {
            m = s_tq[s_tqHead];
            s_tqHead = (uint8_t)((s_tqHead + 1) % TQ_LEN);
            s_tqN--;
        } else {
            s_tArmed = false;   /* idle: the next call kicks it */
        }
        gen = s_tGen;
        portEXIT_CRITICAL(&s_tMux);
        if (ending) rb_buzz_ledc_write(RB_BUZZ_CH, 0);   /* the held tone's time is up */
        if (!have) return;
        if (m.end) {
            rb_buzz_ledc_write(RB_BUZZ_CH, 0);
            continue;
        }
        rb_buzz_ledc_attach_pin(m.pin, RB_BUZZ_CH);
        rb_buzz_ledc_write_tone(RB_BUZZ_CH, m.hz);
        bool cut, hold = false;
        portENTER_CRITICAL(&s_tMux);
        cut = gen != s_tGen;   /* stopped while it started */
        if (!cut && m.ms) s_tHold = hold = true;
        portEXIT_CRITICAL(&s_tMux);
        if (cut) {
            zero();
            continue;
        }
        if (hold) {
            tone_arm((uint64_t)m.ms * 1000u);
            portENTER_CRITICAL(&s_tMux);
            cut = gen != s_tGen;   /* stopped as it was armed: the stop let it go */
            portEXIT_CRITICAL(&s_tMux);
            if (cut) tone_arm(50);   /* its end now, so the next tone waits for nothing */
            return;   /* still armed: its end, then the rest */
        }
    }
}

static void tone_push(const tq_msg_t &m)
{
    if (!tone_timer()) return;
    bool kick = false;
    portENTER_CRITICAL(&s_tMux);
    if (s_tqN < TQ_LEN) {   /* (full: dropped; the core's caller would wait) */
        s_tq[(s_tqHead + s_tqN) % TQ_LEN] = m;
        s_tqN++;
    }
    if (!s_tArmed) s_tArmed = kick = true;
    portEXIT_CRITICAL(&s_tMux);
    if (kick) tone_arm(50);
}

void rb_buzz_tone(uint8_t pin, unsigned int hz, unsigned long ms)
{
    tq_msg_t m = {};
    m.hz = hz;
    m.ms = (uint32_t)ms;
    m.pin = pin;
    tone_push(m);
}

void rb_buzz_no_tone(uint8_t pin)
{
    tq_msg_t m = {};
    m.pin = pin;
    m.end = true;
    tone_push(m);
}

void rb_buzz_tones_stop(void)
{
    bool held;
    portENTER_CRITICAL(&s_tMux);
    s_tqN = 0;
    s_tGen++;
    held = s_tHold;
    s_tHold = false;
    portEXIT_CRITICAL(&s_tMux);
    zero();
    if (held) tone_arm(50);   /* its timer let go now, not at the tone's end: the next tone waits for nothing */
}
