// midi_core_test: MIDI as M5Stack's Unit Synth and Unit MIDI take and give it
// (lib/recon_shell/src/midi_core.h): bytes heard as whole messages (running status, real-time bytes
// in the middle of another message, system exclusive ones whole, cut short and too long, data with no
// status), every message sent read back as itself, what is passed on, a clock's tempo, the words for a
// message, and the names: every instrument fits the Recon's screen and none is there twice. And the touch
// keyboard and drum pads of the SENSORS screen (midi_keys_core.h): where each key and pad is, and one or two
// fingers landing, sliding and lifting any way there is: what is struck is let go, once each.
#include "midi_core.h"
#include "midi_keys_core.h"

#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (c) ++g_pass;                                                      \
        else {                                                                \
            ++g_fail;                                                         \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);               \
        }                                                                     \
    } while (0)

typedef std::vector<uint8_t> Bytes;

// Everything heard in b, message by message.
static std::vector<Bytes> hear(midi_rx_t *r, const Bytes &b)
{
    std::vector<Bytes> out;
    uint8_t m[MIDI_MSG_MAX];
    for (uint8_t c : b) {
        int n = midi_byte(r, c, m);
        CHECK(n >= 0 && n <= MIDI_MSG_MAX);
        if (n) out.push_back(Bytes(m, m + n));
    }
    return out;
}

static std::vector<Bytes> hear(const Bytes &b)
{
    midi_rx_t r;
    midi_init(&r);
    return hear(&r, b);
}

static void test_hearing()
{
    CHECK((hear({0x90, 60, 100}) == std::vector<Bytes>{{0x90, 60, 100}}));
    // running status: the status byte once, then notes; each comes out with it, so it can go on alone
    CHECK((hear({0x92, 60, 100, 64, 90, 60, 0}) == std::vector<Bytes>{{0x92, 60, 100}, {0x92, 64, 90}, {0x92, 60, 0}}));
    CHECK((hear({0xC0, 12, 13}) == std::vector<Bytes>{{0xC0, 12}, {0xC0, 13}}));
    CHECK((hear({0xD3, 50, 0xE3, 0, 64}) == std::vector<Bytes>{{0xD3, 50}, {0xE3, 0, 64}}));
    // real-time bytes inside a message: out at once, and the message goes on
    CHECK((hear({0x90, 0xF8, 60, 0xFE, 100, 0xF8, 64, 80}) ==
           std::vector<Bytes>{{0xF8}, {0xFE}, {0x90, 60, 100}, {0xF8}, {0x90, 64, 80}}));
    // system common: no running status after it
    CHECK((hear({0xF2, 1, 2, 3, 4, 0xF6, 0xF3, 9}) == std::vector<Bytes>{{0xF2, 1, 2}, {0xF6}, {0xF3, 9}}));
    // ... and it ends a channel message's
    CHECK((hear({0x90, 60, 100, 0xF1, 5, 64, 80}) == std::vector<Bytes>{{0x90, 60, 100}, {0xF1, 5}}));
    // a message cut short by another status byte: the new one counts
    CHECK((hear({0x90, 60, 0x80, 61, 0}) == std::vector<Bytes>{{0x80, 61, 0}}));
    // data with no status: heard in the middle of a message
    midi_rx_t r;
    midi_init(&r);
    CHECK(hear(&r, {1, 2, 3}).empty());
    CHECK(r.stray == 3 && r.msgs == 0 && r.chan == 0);
    hear(&r, {0xF8, 0x90, 1, 2, 3, 4, 0xF6});
    CHECK(r.msgs == 4 && r.chan == 2);
    // undefined ones: nothing, and what follows them is no one's
    CHECK(hear({0xF4, 1, 0xF5, 2, 0xF7}).empty());
}

static void test_syx()
{
    const Bytes gm = {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7};
    CHECK((hear(gm) == std::vector<Bytes>{gm}));
    // a clock in the middle of it
    CHECK((hear({0xF0, 0x7E, 0xF8, 0x7F, 0x09, 0x01, 0xF7}) == std::vector<Bytes>{{0xF8}, gm}));
    // the longest kept, and one byte more
    Bytes b = {0xF0};
    for (int i = 0; i < MIDI_MSG_MAX - 2; i++) b.push_back((uint8_t)(i & 0x7F));
    b.push_back(0xF7);
    CHECK((int)b.size() == MIDI_MSG_MAX && (hear(b) == std::vector<Bytes>{b}));
    b.insert(b.begin() + 1, 1);
    CHECK(hear(b).empty());
    // a very long one, then a note: the note is heard
    Bytes l = {0xF0};
    l.insert(l.end(), 5000, 0x11);
    l.push_back(0xF7);
    l.insert(l.end(), {0x90, 60, 1});
    CHECK((hear(l) == std::vector<Bytes>{{0x90, 60, 1}}));
    // cut short (the cable pulled): the next message counts
    CHECK((hear({0xF0, 1, 2, 0x90, 60, 1}) == std::vector<Bytes>{{0x90, 60, 1}}));
    // after one, data has no status
    CHECK((hear({0x90, 60, 1, 0xF0, 1, 0xF7, 60, 1}) == std::vector<Bytes>{{0x90, 60, 1}, {0xF0, 1, 0xF7}}));
    CHECK((hear({0xF0, 0xF7}) == std::vector<Bytes>{{0xF0, 0xF7}}));
}

static void test_sending()
{
    uint8_t b[MIDI_MSG_MAX];
    auto is = [&](int n, const Bytes &want) { return Bytes(b, b + n) == want && hear(Bytes(b, b + n)) == std::vector<Bytes>{want}; };
    CHECK(is(midi_note(b, 0, 60, 100), {0x90, 60, 100}));
    CHECK(is(midi_note(b, 9, 36, 127), {0x99, 36, 127}));
    CHECK(is(midi_note(b, 0, 60, 0), {0x80, 60, 0}));
    CHECK(is(midi_cc(b, 15, MIDI_CC_SOUND_OFF, 0), {0xBF, 120, 0}));
    CHECK(is(midi_prog(b, 0, 127), {0xC0, 127}));
    CHECK(is(midi_volume(b, 90), {0xF0, 0x7F, 0x7F, 4, 1, 0, 90, 0xF7}));
    // whatever is asked for, every data byte is one (under 0x80)
    for (int v = -300; v <= 300; v += 7) {
        Bytes all;
        all.insert(all.end(), b, b + midi_note(b, v, v, v));
        all.insert(all.end(), b, b + midi_cc(b, v, v, v));
        all.insert(all.end(), b, b + midi_prog(b, v, v));
        all.insert(all.end(), b, b + midi_volume(b, v));
        CHECK(hear(all).size() == 4);
    }
    CHECK(midi_key(b, midi_note(b, 3, 60, 1)) == 1);
    CHECK(midi_key(b, midi_note(b, 3, 60, 0)) == 0);
    const uint8_t v0[3] = {0x90, 60, 0};
    CHECK(midi_key(v0, 3) == 0);
    CHECK(midi_key(b, midi_cc(b, 0, 7, 1)) == -1 && midi_key(b, midi_prog(b, 0, 1)) == -1);
}

static void test_thru()
{
    const uint8_t sense = 0xFE, reset = 0xFF, clock = 0xF8, start = 0xFA, note[3] = {0x90, 60, 100};
    CHECK(!midi_thru(&sense, 1) && !midi_thru(&reset, 1));
    CHECK(midi_thru(&clock, 1) && midi_thru(&start, 1) && midi_thru(note, 3) && !midi_thru(note, 0));
}

static void test_tempo()
{
    midi_tempo_t t;
    for (int bpm : {60, 90, 120, 174, 240}) {
        memset(&t, 0, sizeof t);
        double ms = 60000.0 / bpm / 24, at = 1000;
        for (int i = 0; i < 24; i++, at += ms) midi_clock(&t, (uint32_t)at);
        CHECK(midi_bpm(&t, (uint32_t)at) == 0);                     // a beat not over yet: none said
        for (int i = 0; i < 48; i++, at += ms) midi_clock(&t, (uint32_t)at);
        int got = midi_bpm(&t, (uint32_t)at);
        if (got < bpm - 1 || got > bpm + 1) printf("  %d heard as %d\n", bpm, got);
        CHECK(got >= bpm - 1 && got <= bpm + 1);
        CHECK(midi_bpm(&t, (uint32_t)at + 600) == 0);               // stopped
    }
    // started again after a stop: the pause is no part of the tempo
    memset(&t, 0, sizeof t);
    for (int i = 0; i < 30; i++) midi_clock(&t, 1000 + i * 20);
    for (int i = 0; i < 30; i++) midi_clock(&t, 60000 + i * 10);
    CHECK(midi_bpm(&t, 60300) == 250);
    // all in one millisecond (a burst out of the RMT's ring): no division by nothing
    memset(&t, 0, sizeof t);
    for (int i = 0; i < 100; i++) midi_clock(&t, 5);
    CHECK(midi_bpm(&t, 5) == 0);
}

static std::string words(const Bytes &m)
{
    char o[24];
    int n = midi_words(m.data(), (int)m.size(), o, sizeof o);
    CHECK(n == 0 || n == (int)strlen(o));
    return n ? o : "";
}

static void test_words()
{
    char nm[6];
    CHECK(!strcmp(midi_note_name(60, nm), "C4") && !strcmp(midi_note_name(0, nm), "C-1") && !strcmp(midi_note_name(127, nm), "G9"));
    CHECK(!strcmp(midi_note_name(61, nm), "C#4") && !strcmp(midi_note_name(1, nm), "C#-1") && !strcmp(midi_note_name(69, nm), "A4"));
    int black = 0;
    for (int n = 0; n < 12; n++) {
        black += midi_black(n);
        CHECK(midi_black(n) == (strchr(midi_note_name(60 + n, nm), '#') != nullptr));
        CHECK(midi_black(n) == midi_black(n + 60));
    }
    CHECK(black == 5);
    CHECK(words({0x90, 60, 100}) == "C4 ON 100");
    CHECK(words({0x90, 60, 0}) == "C4 OFF");
    CHECK(words({0x85, 61, 7}) == "C#4 OFF");
    CHECK(words({0xA0, 60, 4}) == "C4 PRESS 4");
    CHECK(words({0xB0, 1, 64}) == "WHEEL 64");
    CHECK(words({0xB0, 64, 127}) == "SUSTAIN ON");
    CHECK(words({0xB0, 64, 0}) == "SUSTAIN OFF");
    CHECK(words({0xB0, 123, 0}) == "ALL OFF");
    CHECK(words({0xB0, 74, 9}) == "CONTROL 74: 9");
    CHECK(words({0xC0, 0}) == "PROGRAM 1");
    CHECK(words({0xD0, 9}) == "PRESSURE 9");
    CHECK(words({0xE0, 0, 64}) == "BEND +0");
    CHECK(words({0xE0, 0, 0}) == "BEND -8192");
    CHECK(words({0xE0, 127, 127}) == "BEND +8191");
    CHECK(words({0xFA}) == "START" && words({0xFB}) == "CONTINUE" && words({0xFC}) == "STOP");
    CHECK(words({0xF0, 1, 0xF7}) == "SYSEX 3 BYTES");
    CHECK(words({0xF8}).empty() && words({0xFE}).empty());
    // every message there is, in a buffer the size the C5 and the Recon keep (24): whole, or nothing;
    // plain text (it goes into a JSON line as it is)
    size_t longest = 0;
    for (int s = 0x80; s < 0xF0; s++)
        for (int a = 0; a < 128; a++)
            for (int v : {0, 1, 63, 64, 100, 127}) {
                std::string w = words({(uint8_t)s, (uint8_t)a, (uint8_t)v});
                CHECK(!w.empty() && w.find_first_of("\"\\") == std::string::npos);
                if (w.size() > longest) longest = w.size();
            }
    CHECK(longest < 20);
}

static void test_names()
{
    std::set<std::string> seen;
    size_t longest = 0;
    for (int p = 1; p <= MIDI_PROGS; p++) {
        std::string n = midi_prog_name(p);
        CHECK(!n.empty() && seen.insert(n).second);
        if (n.size() > longest) longest = n.size();
        for (char c : n) CHECK((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '+');
    }
    CHECK(longest <= 14);                                           // the Recon's screen and the app's tiles
    CHECK(!*midi_prog_name(0) && !*midi_prog_name(129) && !*midi_prog_name(-1));
    CHECK(!strcmp(midi_prog_name(1), "GRAND PIANO") && !strcmp(midi_prog_name(41), "VIOLIN") && !strcmp(midi_prog_name(74), "FLUTE") &&
          !strcmp(midi_prog_name(128), "GUNSHOT") && !strcmp(midi_prog_name(57), "TRUMPET") && !strcmp(midi_prog_name(106), "BANJO"));
    for (int r = 0; r <= MIDI_REVERBS; r++) CHECK(*midi_reverb_name(r));
    CHECK(!*midi_reverb_name(-1) && !*midi_reverb_name(MIDI_REVERBS + 1));
    std::set<int> notes;
    for (int i = 0; i < MIDI_PADS; i++) CHECK(midi_pad(i) && notes.insert(midi_pad(i)->note).second && strlen(midi_pad(i)->name) <= 8);
    CHECK(!midi_pad(-1) && !midi_pad(MIDI_PADS));
    std::set<std::string> fams;
    for (int i = 0; i < MIDI_FAMS; i++) CHECK(*midi_fam_name(i) && fams.insert(midi_fam_name(i)).second);
    CHECK(!*midi_fam_name(-1) && !*midi_fam_name(MIDI_FAMS) && MIDI_FAMS * MIDI_FAM_PROGS == MIDI_PROGS);
    CHECK(!strcmp(midi_fam_name((41 - 1) / MIDI_FAM_PROGS), "STRINGS") && !strcmp(midi_prog_name(41), "VIOLIN"));
    CHECK(!strcmp(midi_fam_name((82 - 1) / MIDI_FAM_PROGS), "SYNTH LEAD") && !strcmp(midi_prog_name(82), "SAW LEAD"));
}

// The keys and pads: on the screen, in nobody's way, and under a finger where they are drawn.
static void test_places()
{
    auto over = [](mk_rect_t a, mk_rect_t b) { return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h; };
    int whites = 0;
    for (int i = 0; i < MK_KEYS; i++) {
        const mk_rect_t r = mk_key(i);
        CHECK(r.x >= 0 && r.x + r.w <= 320 && r.y >= 0 && r.y + r.h <= 147);
        whites += !midi_black(i);
        for (int j = i + 1; j < MK_KEYS; j++)
            if (midi_black(i) == midi_black(j)) CHECK(!over(r, mk_key(j)));
        // a black key's lower end and a white one's, each its own, whole
        for (int y = midi_black(i) ? r.y : r.y + MK_BLACK_H; y < r.y + r.h; y++)
            for (int x = r.x; x < r.x + r.w; x++) CHECK(mk_key_at(x, y) == i);
        if (midi_black(i)) {                       // between its two neighbours, over both
            CHECK(over(r, mk_key(i - 1)) && over(r, mk_key(i + 1)));
            CHECK(mk_key(i - 1).x + mk_key(i - 1).w + MK_GAP == mk_key(i + 1).x);
        }
    }
    CHECK(whites == 8);
    // nowhere from the keys down to the screen's edge is there no key under a finger, nor one above them
    for (int x = 0; x < 320; x++) {
        for (int y = MK_KEYS_Y; y < 172; y++) CHECK(mk_key_at(x, y) >= 0 && mk_key_at(x, y) < MK_KEYS);
        CHECK(mk_key_at(x, MK_KEYS_Y - 1) < 0);
    }
    for (int i = 0; i < MIDI_PADS; i++) {
        const mk_rect_t r = mk_pad(i);
        CHECK(r.x >= 0 && r.x + r.w <= 320 && r.y >= 0 && r.y + r.h <= 147);
        for (int j = i + 1; j < MIDI_PADS; j++) CHECK(!over(r, mk_pad(j)));
        for (int y = r.y; y < r.y + r.h; y++)
            for (int x = r.x; x < r.x + r.w; x++) CHECK(mk_pad_at(x, y) == i);
    }
    const mk_rect_t last = mk_pad(3);
    for (int y = 0; y < 172; y++) CHECK(mk_pad_at(last.x + last.w + MK_PAD_GAP, y) < 0);
}

// The fingers as the shell hands them on (a report every 20 ms, looked at every 2 to 60 ms): the truth is kept
// beside, and what mk_step says is held against it.
struct Hand {
    mk_touch_t t;
    uint32_t now = 1000, gen = 0;
    bool sounding[MK_KEYS] = {};
    int struck = 0, ended = 0;
    std::vector<int> log;                      // each key struck, in order
    explicit Hand(bool pads)
    {
        memset(&t, 0, sizeof t);
        mk_clear(&t, pads);
        t.lastX = t.lastY = -1;
    }
    void pass(int n, const int x[2], const int y[2], int ms)
    {
        int on[2], off[2], non, noff;
        now += (uint32_t)ms;
        mk_step(&t, now, n, x, y, gen, on, &non, off, &noff);
        CHECK(non >= 0 && non <= 2 && noff >= 0 && noff <= 2);
        for (int i = 0; i < noff; i++) {       // only what sounds is let go
            CHECK(off[i] >= 0 && off[i] < MK_KEYS && sounding[off[i]]);
            sounding[off[i]] = false;
            ended++;
        }
        for (int i = 0; i < non; i++) {        // only what does not sound is struck
            CHECK(on[i] >= 0 && on[i] < (t.pads ? MIDI_PADS : MK_KEYS) && !sounding[on[i]]);
            sounding[on[i]] = true;
            struck++;
            log.push_back(on[i]);
        }
        int held = 0;
        for (int i = 0; i < MK_KEYS; i++) held += sounding[i];
        CHECK(held == (t.held[0] >= 0) + (t.held[1] >= 0));
        for (int h = 0; h < 2; h++)
            if (t.held[h] >= 0) CHECK(sounding[t.held[h]]);
        CHECK(t.held[0] < 0 || t.held[0] != t.held[1]);
        if (!n) CHECK(!held);
    }
};

static uint32_t s_seed = 11;
static int rnd(int n)
{
    s_seed = s_seed * 1103515245u + 12345u;
    return (int)((s_seed >> 16) % (uint32_t)n);
}

static void test_fingers()
{
    // one finger, anywhere, long enough for two reports: its key (the one under it) struck once and let go
    for (int pads = 0; pads < 2; pads++) {
        Hand h(pads != 0);
        for (int k = 0; k < 20000; k++) {
            int x[2] = { rnd(320), 0 }, y[2] = { (pads ? 0 : MK_KEYS_Y) + rnd(172 - (pads ? 0 : MK_KEYS_Y)), 0 };
            const int under = pads ? mk_pad_at(x[0], y[0]) : mk_key_at(x[0], y[0]);
            const int was = h.struck;
            h.gen++;
            for (int t = 0; t < 45;) {
                const int ms = 2 + rnd(12);
                h.pass(1, x, y, ms);
                t += ms;
            }
            CHECK(h.struck == was + (under >= 0));
            if (under >= 0 && h.struck > was) CHECK(h.log.back() == under);
            h.gen++;
            h.pass(0, x, y, 2 + rnd(60));
            CHECK(h.struck == h.ended);
        }
    }
    // away from any edge and not where the last one ended, it sounds in the very pass that sees it
    {
        Hand h(false);
        int lx = -1, ly = -1;
        for (int k = 0; k < 20000; k++) {
            int x[2] = { rnd(320), 0 }, y[2] = { MK_KEYS_Y + rnd(172 - MK_KEYS_Y), 0 };
            bool edge = false;
            for (int dy = -MK_SLACK; dy <= MK_SLACK; dy++)
                for (int dx = -MK_SLACK; dx <= MK_SLACK; dx++) {
                    const int j = mk_key_at(x[0] + dx, y[0] + dy);
                    edge |= j >= 0 && j != mk_key_at(x[0], y[0]);
                }
            if (edge || (x[0] == lx && y[0] == ly)) continue;
            const int was = h.struck;
            h.gen++;
            h.pass(1, x, y, 2 + rnd(12));
            CHECK(h.struck == was + 1 && h.log.back() == mk_key_at(x[0], y[0]));
            // it trembles on the key: still the one note
            for (int i = 0; i < 4; i++) {
                int x2[2] = { x[0] + rnd(7) - 3, 0 }, y2[2] = { y[0] + rnd(7) - 3, 0 };
                h.pass(1, x2, y2, 10);
                lx = x2[0], ly = y2[0];
            }
            CHECK(h.struck == was + 1);
            h.gen++;
            h.pass(0, x, y, 10);
            CHECK(h.struck == h.ended);
        }
    }
    // along the white keys' lower ends, either way, at a finger's speeds: each once, in order
    for (int px = 1; px <= 12; px++)
        for (int back = 0; back < 2; back++) {
            Hand h(false);
            h.gen++;
            for (int at = 12; at <= 308; at += px) {
                int x[2] = { back ? 320 - at : at, 0 }, y[2] = { 130, 0 };
                h.pass(1, x, y, 10);
            }
            h.pass(1, (const int[2]){ back ? 12 : 308, 0 }, (const int[2]){ 130, 0 }, 30);
            h.gen++;
            h.pass(0, (const int[2]){ 0, 0 }, (const int[2]){ 0, 0 }, 10);
            CHECK((h.log == (back ? std::vector<int>{ 12, 11, 9, 7, 5, 4, 2, 0 } : std::vector<int>{ 0, 2, 4, 5, 7, 9, 11, 12 })));
            CHECK(h.struck == h.ended);
        }
    // two fingers and any passes: whatever they do, nothing is left sounding (the checks in Hand::pass)
    for (int pads = 0; pads < 2; pads++) {
        Hand h(pads != 0);
        int n = 0, x[2] = { 0, 0 }, y[2] = { 0, 0 };
        for (int k = 0; k < 200000; k++) {
            switch (rnd(8)) {
            case 0: case 1:                        // one lands or lifts (which of two is point 1 is the controller's)
                n = n == 0 ? 1 : n == 2 ? 1 : rnd(2) * 2;
                h.gen += 1 + (uint32_t)(rnd(6) == 0);
                if (rnd(3) == 0) std::swap(x[0], x[1]), std::swap(y[0], y[1]);
                if (rnd(2)) x[n > 1] = rnd(320), y[n > 1] = rnd(172);
                break;
            case 2:                                // lifted and landed between two passes
                if (n) h.gen += 2;
                if (rnd(2)) x[0] = rnd(320), y[0] = rnd(172);
                break;
            default:                               // it moves a little, or far
                for (int f = 0; f < n; f++) {
                    const int d = rnd(10) ? 4 : 60;
                    x[f] += rnd(2 * d + 1) - d;
                    y[f] += rnd(2 * d + 1) - d;
                    x[f] = x[f] < 0 ? 0 : x[f] > 319 ? 319 : x[f];
                    y[f] = y[f] < 0 ? 0 : y[f] > 171 ? 171 : y[f];
                }
            }
            h.pass(n, x, y, 2 + rnd(rnd(5) ? 12 : 60));
        }
        h.gen++;
        h.pass(0, x, y, 10);
        CHECK(h.struck == h.ended && h.struck > 10000);
    }
}

// Every byte there can be, in any order, for a long time: nothing out of bounds, and the parser still hears
// the note after it.
static void test_noise()
{
    midi_rx_t r;
    midi_init(&r);
    uint32_t seed = 7;
    uint8_t m[MIDI_MSG_MAX];
    for (int k = 0; k < 2000; k++) {
        for (int i = 0; i < 100; i++) {
            seed = seed * 1103515245u + 12345u;
            int n = midi_byte(&r, (uint8_t)(seed >> 16), m);
            CHECK(n >= 0 && n <= MIDI_MSG_MAX);
            if (n) CHECK(m[0] >= 0x80);
        }
        auto h = hear(&r, {0x90, 60, 100});
        CHECK(h.size() == 1 && (h[0] == Bytes{0x90, 60, 100}));
    }
}

int main()
{
    test_hearing();
    test_syx();
    test_sending();
    test_thru();
    test_tempo();
    test_words();
    test_names();
    test_places();
    test_fingers();
    test_noise();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
