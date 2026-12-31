// torch_test: FLASHLIGHT's brightness and when the display tells the C5 (lib/recon_shell/src/torch_core.c).
// Checked: ten levels from 1 of 255 to 255, rising, each step the same lightness (CIE L*) within 1.5 of
// 100; a level out of range taken to the nearest end; white as all three channels, red the red one alone,
// never dark; the C5 told at once when the colour or its image changes, again every second while lit and
// never more often, black once when it goes out (to the image that had it lit) and nothing while it stays
// out; an image that may not be told (none yet, ESP-SDR, an update or a switch) told nothing, the next one
// told afresh; the clock's wrap at 49.7 days; then ten minutes of the shell's passes (5 to 45 ms each)
// through a model of the C5 holding the colour LINK_TORCH_HOLD_MS after each one: lit throughout with any
// one resend lost, dark at once when it goes out. And the board's LED switch going off while it is lit
// (feedback.cpp sends black while it is off): black once at once, nothing while it stays off, the colour
// again at once when it comes back on, then every second as before.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "link_proto.h"
#include "torch_core.h"

static int fails = 0, checks = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            fails++;                                                \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);      \
        }                                                           \
    } while (0)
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

static const fx_rgb_t BLACK = { 0, 0, 0 };
static bool same(fx_rgb_t a, fx_rgb_t b) { return a.r == b.r && a.g == b.g && a.b == b.b; }
static bool lit(fx_rgb_t c) { return c.r || c.g || c.b; }

/* CIE L* of an LED value: its light is the PWM's duty, value / 255 of the most */
static double lstar(int v)
{
    double y = v / 255.0;
    return y > 216.0 / 24389.0 ? 116.0 * cbrt(y) - 16.0 : y * 24389.0 / 27.0;
}

static void ladder(void)
{
    CHECK(TORCH_LEVELS == 10);
    CHECK(TORCH_LEVEL_DFLT >= 1 && TORCH_LEVEL_DFLT <= TORCH_LEVELS);
    CHECK(torch_value(1) == 1);                     /* the least the LED shows */
    CHECK(torch_value(TORCH_LEVELS) == 255);        /* its most */
    double first = lstar(torch_value(1)), mean = (100.0 - first) / (TORCH_LEVELS - 1);
    for (int l = 2; l <= TORCH_LEVELS; ++l) {
        CHECKF(torch_value(l) > torch_value(l - 1), "level %d: %u after %u", l, torch_value(l), torch_value(l - 1));
        double step = lstar(torch_value(l)) - lstar(torch_value(l - 1));
        CHECKF(fabs(step - mean) <= 1.5, "level %d: L* step %.1f, the mean %.1f", l, step, mean);
    }
    /* out of range: the nearest end */
    CHECK(torch_level_ok(0) == 1 && torch_level_ok(-7) == 1 && torch_level_ok(1) == 1);
    CHECK(torch_level_ok(TORCH_LEVELS) == TORCH_LEVELS && torch_level_ok(TORCH_LEVELS + 1) == TORCH_LEVELS);
    CHECK(torch_level_ok(255) == TORCH_LEVELS && torch_level_ok(5) == 5);
    CHECK(torch_value(0) == 1 && torch_value(99) == 255);
    /* the colours, full scale, never dark */
    for (int l = 0; l <= TORCH_LEVELS + 1; ++l) {
        uint8_t v = torch_value(l);
        fx_rgb_t w = torch_colour(l, false), r = torch_colour(l, true);
        CHECKF(w.r == v && w.g == v && w.b == v, "level %d white %u %u %u", l, w.r, w.g, w.b);
        CHECKF(r.r == v && r.g == 0 && r.b == 0, "level %d red %u %u %u", l, r.r, r.g, r.b);
        CHECK(lit(w) && lit(r));
    }
}

static void sends(void)
{
    const int SCAN = 0, VRX = 2;
    torch_tx_t t = {};
    fx_rgb_t w7 = torch_colour(7, false), r7 = torch_colour(7, true), w10 = torch_colour(10, false);

    /* out from the start: nothing, however long */
    for (uint32_t ms = 0; ms < 5000; ms += 20) CHECK(!torch_tx_due(&t, BLACK, SCAN, ms));
    /* on: at once, then once a second, never more often */
    CHECK(torch_tx_due(&t, w7, SCAN, 5000));
    CHECK(!torch_tx_due(&t, w7, SCAN, 5001));
    CHECK(!torch_tx_due(&t, w7, SCAN, 5999));
    CHECK(torch_tx_due(&t, w7, SCAN, 6000));
    CHECK(!torch_tx_due(&t, w7, SCAN, 6500));
    /* a new colour or level: at once */
    CHECK(torch_tx_due(&t, r7, SCAN, 6510));
    CHECK(torch_tx_due(&t, torch_colour(8, true), SCAN, 6520));
    CHECK(!torch_tx_due(&t, torch_colour(8, true), SCAN, 6530));
    /* out: black once, then nothing */
    CHECK(torch_tx_due(&t, BLACK, SCAN, 6600));
    for (uint32_t ms = 6620; ms < 12000; ms += 20) CHECK(!torch_tx_due(&t, BLACK, SCAN, ms));

    /* the C5 another image (C5VRX) while lit: told at once, within the second */
    CHECK(torch_tx_due(&t, w10, SCAN, 20000));
    CHECK(torch_tx_due(&t, w10, VRX, 20100));
    CHECK(!torch_tx_due(&t, w10, VRX, 20200));
    /* black goes only to the image that has it lit: the scanner, gone, is told nothing */
    torch_tx_t u = {};
    CHECK(torch_tx_due(&u, w10, SCAN, 0));
    CHECK(!torch_tx_due(&u, BLACK, VRX, 100));
    CHECK(!torch_tx_due(&u, BLACK, VRX, 2000));

    /* nobody to tell (none heard, ESP-SDR, an update, a switch): nothing; the image after it afresh */
    torch_tx_t v = {};
    CHECK(torch_tx_due(&v, w7, SCAN, 1000));
    for (uint32_t ms = 1020; ms < 9000; ms += 20) CHECK(!torch_tx_due(&v, w7, -1, ms));
    CHECK(torch_tx_due(&v, w7, SCAN, 9000));        /* the same image back: told again at once */
    CHECK(!torch_tx_due(&v, w7, SCAN, 9010));
    CHECK(!torch_tx_due(&v, w7, -1, 9100));
    CHECK(torch_tx_due(&v, w7, VRX, 9200));
    /* out while nobody may be told: it lapses there (LINK_TORCH_HOLD_MS); no black to the next image */
    CHECK(!torch_tx_due(&v, BLACK, -1, 9300));
    CHECK(!torch_tx_due(&v, BLACK, VRX, 9400));
    CHECK(!torch_tx_due(&v, BLACK, VRX, 12000));

    /* the millisecond clock's wrap: once a second across it, as anywhere else */
    torch_tx_t x = {};
    uint32_t t0 = 0xFFFFFF00u;
    CHECK(torch_tx_due(&x, w7, SCAN, t0));
    CHECK(!torch_tx_due(&x, w7, SCAN, t0 + 255u));          /* 0xFFFFFFFF */
    CHECK(!torch_tx_due(&x, w7, SCAN, t0 + 256u));          /* 0 */
    CHECK(!torch_tx_due(&x, w7, SCAN, t0 + 999u));
    CHECK(torch_tx_due(&x, w7, SCAN, t0 + 1000u));

    /* the LED switch off while lit (the top button twice: feedback.cpp's torch_send wants black while it
     * is off, FLASHLIGHT still on), then on again */
    torch_tx_t m = {};
    CHECK(torch_tx_due(&m, w7, SCAN, 1000));
    CHECK(torch_tx_due(&m, BLACK, SCAN, 1300));             /* off: black at once, not at the next second */
    for (uint32_t ms = 1320; ms < 8000; ms += 20) CHECK(!torch_tx_due(&m, BLACK, SCAN, ms));
    CHECK(torch_tx_due(&m, w7, SCAN, 8010));                /* on again: lit at once */
    CHECK(!torch_tx_due(&m, w7, SCAN, 8500));
    CHECK(torch_tx_due(&m, w7, SCAN, 9010));                /* and every second after */
    /* off while another image has the C5 (none to tell), on again with the scanner back: lit at once */
    CHECK(!torch_tx_due(&m, BLACK, -1, 9100));
    CHECK(torch_tx_due(&m, w7, SCAN, 9200));
}

/* The shell's passes, 5 to 45 ms each, through a model of the C5: the back holds the last lit colour
 * LINK_TORCH_HOLD_MS after it came, black ends it at once (sky-spy-c5's on_link_packet and fx_tick,
 * c5vrx's status_led.c). `lose`: drop the k-th send of every run of lose (0: none). */
struct c5_model {
    fx_rgb_t rgb;
    bool on;
    uint32_t ms;
    void heard(fx_rgb_t c, uint32_t now)
    {
        rgb = c;
        on = lit(c);
        ms = now;
    }
    fx_rgb_t back(uint32_t now)
    {
        if (on && now - ms >= LINK_TORCH_HOLD_MS) on = false;
        return on ? rgb : BLACK;
    }
};

static void run(unsigned seed, int lose)
{
    srand(seed);
    torch_tx_t t = {};
    c5_model c5 = {};
    const fx_rgb_t want = torch_colour(4, true);
    uint32_t now = 1000, last = 0, gap_max = 0, gap_min = 0xFFFFFFFFu;
    int n = 0, dark = 0, extra = 0;
    const uint32_t on_at = 2000, off_at = 2000 + 600000;
    for (; now < off_at + 10000; now += 5 + (uint32_t)(rand() % 41)) {
        fx_rgb_t w = now >= on_at && now < off_at ? want : BLACK;
        if (torch_tx_due(&t, w, 0, now)) {
            ++n;
            if (lit(w) && last) {
                uint32_t g = now - last;
                if (g > gap_max) gap_max = g;
                if (g < gap_min) gap_min = g;
            }
            if (lit(w)) last = now;
            else ++extra;
            if (!(lose && lit(w) && n % lose == 0)) c5.heard(w, now);
        }
        fx_rgb_t b = c5.back(now);
        if (now >= on_at && now < off_at) {
            if (!same(b, want)) ++dark;
        } else if (lit(b)) {
            ++dark;
        }
    }
    CHECKF(dark == 0, "seed %u lose %d: the back wrong on %d passes", seed, lose, dark);
    CHECKF(gap_max <= TORCH_RESEND_MS + 45, "seed %u: %u ms between sends", seed, (unsigned)gap_max);
    CHECKF(gap_min >= TORCH_RESEND_MS, "seed %u: %u ms between sends", seed, (unsigned)gap_min);
    CHECKF(extra == 1, "seed %u: black sent %d times", seed, extra);
    /* ten minutes lit: once a second, each a pass late at most, and the one black */
    const int n_min = (int)(600000 / (TORCH_RESEND_MS + 45) + 1), n_max = (int)(600000 / TORCH_RESEND_MS + 2);
    CHECKF(n >= n_min && n <= n_max, "seed %u: %d sends in ten minutes", seed, n);
}

int main()
{
    ladder();
    sends();
    /* one resend lost now and then never blinks it: the hold outlasts two resends and a slow pass */
    CHECK(LINK_TORCH_HOLD_MS >= 2 * TORCH_RESEND_MS + 100);
    CHECK(LINK_CMD_TORCH == 16u);
    for (unsigned s = 1; s <= 8; ++s) {
        run(s, 0);
        run(s, 2);                                  /* every second resend lost */
    }
    printf("%d checks, %d failed (10 levels, white and red, the sends, the LED switch, 10 minutes lit through a model C5)\n",
           checks, fails);
    return fails ? 1 : 0;
}
