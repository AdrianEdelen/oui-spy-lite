// button_core_test: the Recon's two buttons (lib/recon_shell/src/button_core.c), looked at once a loop pass
// as shell.cpp does, every 5 ms and in slow passes of 40 ms. A press is held back BTN_DOUBLE_MS and goes
// once, after it; two presses (uibtn's double at 0, 80, 200 and 280 ms, a finger's slower one) are a
// double and nothing else, the first never delivered as a press; presses further apart are two presses,
// none lost however late the second one's look; a hold is a hold, a press and then a hold the press
// first; a press spent (a chord, the screen woken) gives nothing, nor one held back; the other button
// pressed lets a held-back press go at once; a bouncing contact is one press; millis() wrapping mid-way
// changes nothing.
// As the shell reads them now: a sampler every 5 ms keeps each change (btn_log_put) and each pass takes
// the looks due since the last (btn_looks): every press, double and hold above is the same in passes of
// 5 ms to 1 s, handed on within a pass of when a 5 ms look made it; looked at once a pass instead, a
// pass of 60 ms or more (a running mode's delay(100): ~140 ms) loses the double.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "button_core.h"

static int fails = 0, checks = 0;
#define CHECKF(c, ...)                                              \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            fails++;                                                \
            printf("FAIL %s:%d %s: ", __FILE__, __LINE__, #c);      \
            printf(__VA_ARGS__);                                    \
            printf("\n");                                           \
        }                                                           \
    } while (0)

struct ev_t {
    button_event_t e;
    uint32_t at;          /* ms from the start */
};
typedef std::vector<uint32_t> edges_t;   /* a finger: down, up, down, up ... at these ms */

/* The contact at t: down after an odd number of edges. */
static bool level(const edges_t &e, uint32_t t)
{
    size_t k = 0;
    while (k < e.size() && t >= e[k]) ++k;
    return k % 2 == 1;
}

/* Events as a line: S a press, L a hold, D a double, each @ its ms. */
static std::string show(const std::vector<ev_t> &v)
{
    std::string s;
    for (const ev_t &e : v) {
        char b[24];
        snprintf(b, sizeof b, "%s%c@%u", s.empty() ? "" : " ", "-SLD"[e.e], (unsigned)e.at);
        s += b;
    }
    return s.empty() ? "nothing" : s;
}

/* One button: looked at every `pass` ms for `ms` from `start` (millis()); spent after the look at
 * `spend_at` (ms from the start), if any. */
static std::vector<ev_t> run(const edges_t &edges, uint32_t ms, uint32_t pass, uint32_t start = 1000,
                             long spend_at = -1)
{
    btn_state_t b = {};
    std::vector<ev_t> out;
    for (uint32_t t = 0; t <= ms; t += pass) {
        button_event_t e = btn_step(&b, level(edges, t), start + t);
        if (spend_at >= 0 && (long)t == spend_at) btn_spend(&b);
        if (e != BTN_NONE) out.push_back({ e, t });
    }
    return out;
}

/* Both buttons, as the shell's loop looks at them: each, then the pair. */
static void run2(const edges_t &te, const edges_t &be, uint32_t ms, uint32_t pass, std::vector<ev_t> *top,
                 std::vector<ev_t> *bot)
{
    btn_state_t t = {}, b = {};
    for (uint32_t x = 0; x <= ms; x += pass) {
        button_event_t et = btn_step(&t, level(te, x), 1000 + x);
        button_event_t eb = btn_step(&b, level(be, x), 1000 + x);
        btn_pair(&t, &b, &et, &eb);
        if (et != BTN_NONE) top->push_back({ et, x });
        if (eb != BTN_NONE) bot->push_back({ eb, x });
    }
}

#define EXPECT(got, want)                                                                         \
    do {                                                                                          \
        std::string g_ = show(got);                                                               \
        CHECKF(g_ == (want), "got %s, want %s", g_.c_str(), (want));                              \
    } while (0)

/* A press: down 20 ms after the contact (the debounce), up 20 ms after it opens, delivered
 * BTN_DOUBLE_MS after that, once. */
static void presses(void)
{
    EXPECT(run({ 0, 90 }, 1500, 5), "S@430");                  /* uibtn's press */
    EXPECT(run({ 0, 90 }, 1500, 40), "S@480");                 /* slow passes: seen at 0, 40, 120, 160 */
    EXPECT(run({ 0, 30 }, 1500, 5), "S@370");                  /* a tap just past the debounce */
    EXPECT(run({ 0, 15 }, 1500, 5), "nothing");                /* under the debounce: no press */
    EXPECT(run({ 0, 450 }, 1500, 5), "S@790");                 /* long, but under a hold */
    EXPECT(run({}, 1500, 5), "nothing");
}

/* Twice: a double, and the first press never also goes as a press. */
static void doubles(void)
{
    EXPECT(run({ 0, 80, 200, 280 }, 1500, 5), "D@300");        /* uibtn's double (shell_inject_button) */
    EXPECT(run({ 0, 80, 200, 280 }, 1500, 40), "D@320");       /* in slow passes */
    EXPECT(run({ 0, 80, 200, 280 }, 1500, 37), "D@333");       /* passes out of step with the edges */
    EXPECT(run({ 0, 120, 330, 450 }, 1500, 5), "D@470");       /* a finger's, slower */
    EXPECT(run({ 0, 90, 405, 500 }, 1500, 5), "D@520");        /* the second down at 315 ms: just in time */
    /* the second down at 320 ms, the moment the first would go: two presses */
    EXPECT(run({ 0, 90, 410, 500 }, 1500, 5), "S@430 S@840");
    EXPECT(run({ 0, 90, 450, 540 }, 1500, 5), "S@430 S@880");  /* well apart: two presses */
    /* the second down 340 ms on, its look late (40 ms passes): the first is a press of its own, at
     * that look, never swallowed by the second */
    EXPECT(run({ 0, 90, 430, 520 }, 1500, 40), "S@480 S@880");
    EXPECT(run({ 0, 80, 200, 280, 400, 480 }, 1500, 5), "D@300 S@820");   /* three: a double, then a press */
    EXPECT(run({ 0, 80, 200, 280, 400, 480, 600, 680 }, 1500, 5), "D@300 D@700");   /* four: two doubles */
}

/* Held: a hold at BTN_HOLD_MS and nothing as it is let go; a press then a hold: the press first. */
static void holds(void)
{
    EXPECT(run({ 0, 1200 }, 2000, 5), "L@520");
    EXPECT(run({ 0, 1200 }, 2000, 40), "L@560");             /* down seen at 40: held 500 ms on */
    EXPECT(run({ 0, 80, 200, 1000 }, 2000, 5), "S@720 L@725");
    EXPECT(run({ 0, 80, 200, 1000 }, 2000, 40), "S@760 L@800");
    EXPECT(run({ 0, 510, 600, 680 }, 2000, 5), "L@520 S@1020");   /* a hold, then a press: no double */
}

/* Spent (a chord, the screen woken): nothing more from that press, nor from one held back. */
static void spent(void)
{
    EXPECT(run({ 0, 90 }, 1500, 5, 1000, 50), "nothing");                /* spent while down */
    EXPECT(run({ 0, 90 }, 1500, 5, 1000, 200), "nothing");               /* spent while held back */
    EXPECT(run({ 0, 80, 200, 280 }, 1500, 5, 1000, 250), "nothing");     /* a double's second, spent */
    EXPECT(run({ 0, 1200 }, 2000, 5, 1000, 300), "nothing");             /* a hold to be, spent */
    EXPECT(run({ 0, 90, 700, 790 }, 2000, 5, 1000, 50), "S@1130");       /* the next press is a press */
}

/* The other button pressed: a press held back goes at once (not the first of a double); the press of
 * the other goes as it would. */
static void pair(void)
{
    std::vector<ev_t> top, bot;
    run2({ 0, 90 }, { 200, 290 }, 1500, 5, &top, &bot);
    EXPECT(top, "S@220");
    EXPECT(bot, "S@630");
    top.clear();
    bot.clear();
    run2({ 200, 290 }, { 0, 90 }, 1500, 5, &top, &bot);   /* the bottom one first: the same, turned round */
    EXPECT(top, "S@630");
    EXPECT(bot, "S@220");
    top.clear();
    bot.clear();
    run2({ 0, 80, 200, 280 }, {}, 1500, 5, &top, &bot);    /* the other untouched: a double is a double */
    EXPECT(top, "D@300");
    EXPECT(bot, "nothing");
}

/* A contact that bounces: one press, from when it settled. */
static void bounce(void)
{
    EXPECT(run({ 0, 4, 9, 13, 16, 120, 124, 127 }, 1500, 1), "S@467");
    EXPECT(run({ 0, 80, 84, 88, 200, 280 }, 1500, 1), "D@300");   /* a bounce as the first lets go */
}

/* millis() wrapping during a press, a double and a hold. */
static void wrap(void)
{
    const uint32_t s = 0xFFFFFFFFu - 255;                 /* it wraps 256 ms in */
    EXPECT(run({ 0, 90 }, 1500, 5, s), "S@430");
    EXPECT(run({ 0, 80, 200, 280 }, 1500, 5, s), "D@300");
    EXPECT(run({ 0, 1200 }, 2000, 5, s), "L@520");
    EXPECT(run({ 0, 90 }, 1500, 5, 0xFFFFFFFFu - 200), "S@430");   /* wraps while it is held back */
}

/* ------------------------------------------------------------ the sampler and the looks */
/* Both buttons as shell.cpp has them now: the sampler puts each change every `sample` ms (from `phase`),
 * a pass every `pass` ms takes the looks due (btn_looks); each event at the pass that hands it on. A
 * stall: no pass from stall_at for stall_ms. */
struct logs_t {
    btn_log_t l[2];
};
static bool log_level(int i, uint32_t t, void *ctx) { return btn_log_at(&((logs_t *)ctx)->l[i], t); }

static void sampled(const edges_t &te, const edges_t &be, uint32_t ms, uint32_t pass, std::vector<ev_t> *top,
                    std::vector<ev_t> *bot, uint32_t start = 1000, uint32_t phase = 0, long stall_at = -1,
                    uint32_t stall_ms = 0)
{
    static logs_t g;
    g = logs_t();
    btn_state_t st = {}, sb = {};
    btn_queue_t q[2] = {};
    uint32_t look = start, next = 0;
    for (uint32_t x = 0; x <= ms; ++x) {
        if (x >= phase && (x - phase) % BTN_LOOK_MS == 0) {
            btn_log_put(&g.l[0], level(te, x), start + x);
            btn_log_put(&g.l[1], level(be, x), start + x);
        }
        if (x < next) continue;
        button_event_t et, eb;
        btn_looks(&st, &sb, log_level, &g, &look, start + x, q, &et, &eb);
        if (et != BTN_NONE) top->push_back({ et, x });
        if (eb != BTN_NONE) bot->push_back({ eb, x });
        next = x + pass;
        if (stall_at >= 0 && x <= (uint32_t)stall_at && next > (uint32_t)stall_at) next = (uint32_t)stall_at + stall_ms;
    }
}

/* The events alone, in order: "D", "S S", ... */
static std::string kinds(const std::vector<ev_t> &v)
{
    std::string s;
    for (const ev_t &e : v) s += std::string(s.empty() ? "" : " ") + "-SLD"[e.e];
    return s.empty() ? "nothing" : s;
}

/* One button in passes of `pass`: the events a 5 ms look makes (run), each handed on within a pass (and
 * a look) of when the look made it, or of the one before it (one a pass); the sampler may see a change up
 * to a look sooner than the exact level. */
static void same_as_looks(const edges_t &e, uint32_t ms, uint32_t pass, uint32_t phase = 0, uint32_t start = 1000)
{
    std::vector<ev_t> want = run(e, ms, BTN_LOOK_MS, start), got, other;
    sampled({}, e, ms, pass, &other, &got, start, phase);
    std::string w = kinds(want), g = kinds(got);
    CHECKF(g == w && other.empty(), "edges %s, passes of %u ms, sampled from %u: got %s, want %s", show(want).c_str(),
           (unsigned)pass, (unsigned)phase, show(got).c_str(), w.c_str());
    for (size_t i = 0; i < got.size() && i < want.size(); ++i) {
        uint32_t from = i && got[i - 1].at > want[i].at ? got[i - 1].at : want[i].at;
        CHECKF(got[i].at + BTN_LOOK_MS >= want[i].at && got[i].at <= from + pass + 2 * BTN_LOOK_MS,
               "passes of %u ms: %c at %u, a 5 ms look's at %u", (unsigned)pass, "-SLD"[got[i].e], (unsigned)got[i].at,
               (unsigned)want[i].at);
    }
}

static void sampler(void)
{
    static const edges_t k_fingers[] = {
        { 0, 80, 200, 280 },                    /* uibtn's double */
        { 0, 120, 330, 450 },                   /* a finger's, slower */
        { 0, 60, 130, 190 },                    /* a quick one */
        { 0, 90 },                              /* a press */
        { 0, 30 },                              /* a tap just past the debounce */
        { 0, 90, 450, 540 },                    /* two presses */
        { 0, 1200 },                            /* a hold */
        { 0, 80, 200, 1000 },                   /* a press, then a hold */
        { 0, 80, 200, 280, 400, 480 },          /* a double, then a press */
        { 0, 80, 200, 280, 400, 480, 600, 680 },   /* two doubles */
        { 0, 4, 9, 13, 16, 120, 124, 127 },     /* a bouncing contact */
    };
    static const uint32_t k_passes[] = { 1, 5, 17, 40, 60, 100, 140, 300, 1000 };
    for (const edges_t &e : k_fingers)
        for (uint32_t p : k_passes)
            for (uint32_t ph = 0; ph < BTN_LOOK_MS; ph += 2) same_as_looks(e, 3000, p, ph);
    same_as_looks({ 0, 80, 200, 280 }, 3000, 140, 0, 0xFFFFFFFFu - 255);   /* millis() wrapping */

    /* looked at once a pass, as before: a mode's delay(100) (~140 ms passes) lost the double */
    EXPECT(run({ 0, 80, 200, 280 }, 1500, 140), "nothing");
    EXPECT(run({ 0, 120, 330, 450 }, 1500, 140), "nothing");

    /* the other button, in slow passes: its held-back press goes as the other is pressed, as in 5 ms looks */
    std::vector<ev_t> top, bot;
    sampled({ 0, 90 }, { 200, 290 }, 2000, 140, &top, &bot);
    EXPECT(top, "S@280");
    EXPECT(bot, "S@700");

    /* a pass stalled 2 s: the double in it is there after; stalled past BTN_CATCH_MS, the looks are of
     * the last BTN_CATCH_MS only */
    top.clear();
    bot.clear();
    sampled({}, { 500, 580, 700, 780 }, 6000, 20, &top, &bot, 1000, 0, 400, 2000);
    EXPECT(bot, "D@2400");
    top.clear();
    bot.clear();
    sampled({}, { 500, 580, 700, 780 }, 8000, 20, &top, &bot, 1000, 0, 400, 4000);
    EXPECT(bot, "nothing");
    top.clear();
    bot.clear();
    sampled({}, { 2500, 2580, 2700, 2780 }, 8000, 20, &top, &bot, 1000, 0, 400, 4000);
    EXPECT(bot, "D@4400");

    /* more changes than the log keeps between two passes (a contact chattering for 600 ms in a 1 s
     * pass): the oldest go, nothing breaks, and the next press is a press */
    edges_t chatter;
    for (uint32_t t = 0; t < 600; t += 5) chatter.push_back(t);
    chatter.push_back(2000);
    chatter.push_back(2090);
    top.clear();
    bot.clear();
    sampled({}, chatter, 4000, 1000, &top, &bot);
    CHECKF(!bot.empty() && bot.back().e == BTN_SHORT && bot.back().at >= 2000, "after the chatter: %s",
           show(bot).c_str());
}

int main()
{
    presses();
    doubles();
    holds();
    spent();
    pair();
    bounce();
    wrap();
    sampler();
    printf("%d checks, %d failed (presses held back, doubles fast and slow, holds, spent presses, the other "
           "button, bounces, millis wrapping; sampled every 5 ms and looked at in passes of 1 ms to 1 s)\n",
           checks, fails);
    return fails ? 1 : 0;
}
