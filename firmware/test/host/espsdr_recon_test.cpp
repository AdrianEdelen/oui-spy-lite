// Host test of the Recon's own ESP-SDR build, its board logic (firmware/esp-sdr-c5 patch 0002,
// main/recon/recon_core.h, taken out of the patch by run_tests.sh) against the S3's side of it
// (lib/recon_shell/src/sdr_proto.c): the looks, one-shot lights and levels the S3 writes as FX lines
// read back the same; a stream's input (an FX line goes through it, anything else stops it, a bare
// newline too); the status light's meter and colours; the BAT line as the S3 reads it; the START line
// (its own start, step by step) as the S3 reads it.
#include <climits>
#include <cstdio>
#include <cstring>
#include <string>

#include "recon_core.h"
#include "sdr_proto.h"

static int g_fail, g_checks;
#define CHECK(c)                                                                    \
    do {                                                                            \
        g_checks++;                                                                 \
        if (!(c)) {                                                                 \
            g_fail++;                                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                     \
        }                                                                           \
    } while (0)

// A line as the S3 writes it, without its newline (as ESP-SDR hands it on).
static std::string s3_line(char kind, const uint8_t *p, size_t n)
{
    char l[128];
    size_t len = sdr_fx_line(kind, p, n, l, sizeof l);
    CHECK(len > 0 && l[len - 1] == '\n');
    return std::string(l, len ? len - 1 : 0);
}

static void fx_lines()
{
    recon_fx_t f;
    // looks: every pattern, colours and periods the S3 packs, read back the same
    for (int k = 0; k < 64; ++k) {
        fx_scene_t sc;
        memset(&sc, 0, sizeof sc);
        for (int s = 0; s < FX_SIDES; ++s) {
            sc.s[s].pat = (uint8_t)((k + s * 3) % FX_P_COUNT);
            sc.s[s].a = { (uint8_t)(k * 4), (uint8_t)(255 - k), (uint8_t)(s * 99) };
            sc.s[s].b = { (uint8_t)(k * 3 + 1), (uint8_t)(k * 7), (uint8_t)(200 - k) };
            sc.s[s].period = (uint16_t)(FX_PERIOD_MIN + k * 97 + s);
            sc.s[s].phase = (uint8_t)(k * 13 + s * 128);
        }
        uint8_t p[FX_SCENE_LEN];
        int n = fx_scene_pack(&sc, p);
        std::string l = s3_line('S', p, (size_t)n);
        CHECK(recon_is_fx(l.c_str(), l.size()));
        CHECK(recon_fx_parse(l.c_str(), &f) && f.kind == 'S' && f.n == (unsigned)n && !memcmp(f.p, p, (size_t)n));
        fx_scene_t back;
        CHECK(fx_scene_unpack(f.p, (int)f.n, &back) && fx_scene_eq(&back, &sc));
    }
    // a one-shot light
    fx_event_t ev = { FX_E_BLINK, FX_EF_BOTH, 90, 3, { 255, 0, 140 }, { 170, 0, 255 }, 240 };
    uint8_t p[FX_EVENT_LEN];
    int n = fx_event_pack(&ev, p);
    std::string l = s3_line('E', p, (size_t)n);
    fx_event_t eb;
    CHECK(recon_fx_parse(l.c_str(), &f) && f.kind == 'E' && f.n == FX_EVENT_LEN);
    CHECK(fx_event_unpack(f.p, (int)f.n, &eb) && !memcmp(&eb, &ev, sizeof ev));
    // the level, as the S3 writes it ("FX L %u")
    for (unsigned v = 0; v <= 3; ++v) {
        char b[16];
        snprintf(b, sizeof b, "FX L %u", v);
        CHECK(recon_fx_parse(b, &f) && f.kind == 'L' && f.level == v);
    }
    CHECK(recon_fx_parse("FX L 3\r", &f) && f.level == 3);
    CHECK(recon_fx_parse("FX E 0a0B\r", &f) && f.n == 2 && f.p[0] == 0x0a && f.p[1] == 0x0b);
    // refused: dropped, nothing done
    for (const char *bad : { "FX L 4", "FX L", "FX L 12", "FX L x", "FX S", "FX S ", "FX S 0", "FX S 0G", "FX S 00 ",
                             "FX Q 00", "FXS 00", "FX  00", "FX E 0011223", "SYNC 1", "", "F", "FX" }) {
        CHECK(!recon_fx_parse(bad, &f));
    }
    CHECK(!recon_fx_parse(nullptr, &f));
    std::string most = "FX S " + std::string(2 * RECON_FX_MAX, 'A');
    CHECK(recon_fx_parse(most.c_str(), &f) && f.n == RECON_FX_MAX);
    std::string over = "FX S " + std::string(2 * (RECON_FX_MAX + 1), 'A');
    CHECK(!recon_fx_parse(over.c_str(), &f));
    // the S3's longest line fits ESP-SDR's line, its payloads the parse
    CHECK(5 + 2 * FX_SCENE_LEN + 1 < RECON_LINE && FX_SCENE_LEN <= RECON_FX_MAX && FX_EVENT_LEN <= RECON_FX_MAX);
}

static void stream_input()
{
    recon_in_t in;
    memset(&in, 0, sizeof in);
    // an FX line goes through: more until its newline, then the whole line
    uint8_t p[FX_SCENE_LEN];
    for (int i = 0; i < FX_SCENE_LEN; ++i) p[i] = (uint8_t)(i * 29);
    std::string l = s3_line('S', p, FX_SCENE_LEN) + "\n";
    for (int round = 0; round < 3; ++round) {               // one after another
        for (size_t i = 0; i + 1 < l.size(); ++i) CHECK(recon_in_byte(&in, l[i]) == RECON_IN_MORE);
        CHECK(recon_in_byte(&in, '\n') == RECON_IN_FX && in.used == 0);
        CHECK(!strncmp(in.line, l.c_str(), l.size() - 1) && in.line[l.size() - 1] == '\0');
    }
    std::string lv = "FX L 0\n";
    for (size_t i = 0; i + 1 < lv.size(); ++i) recon_in_byte(&in, lv[i]);
    CHECK(recon_in_byte(&in, '\n') == RECON_IN_FX && !strcmp(in.line, "FX L 0"));
    // anything else stops at its first byte that cannot begin "FX "
    for (char c : { 'S', 'R', 'x', '\0', '\r', ' ', '\x80' }) CHECK(recon_in_byte(&in, c) == RECON_IN_STOP && in.used == 0);
    CHECK(recon_in_byte(&in, 'F') == RECON_IN_MORE && recon_in_byte(&in, 'Y') == RECON_IN_STOP && in.used == 0);
    CHECK(recon_in_byte(&in, 'F') == RECON_IN_MORE && recon_in_byte(&in, 'X') == RECON_IN_MORE &&
          recon_in_byte(&in, 'Z') == RECON_IN_STOP);
    // the S3's own stop, a bare newline; "FX" and a newline
    CHECK(recon_in_byte(&in, '\n') == RECON_IN_STOP);
    CHECK(recon_in_byte(&in, 'F') == RECON_IN_MORE && recon_in_byte(&in, 'X') == RECON_IN_MORE &&
          recon_in_byte(&in, '\n') == RECON_IN_STOP);
    // a line that never ends within the buffer stops, and the next is read afresh
    int r = RECON_IN_MORE;
    unsigned fed = 0;
    std::string run = "FX S ";
    while (r == RECON_IN_MORE && fed < 1000) {
        char c = fed < run.size() ? run[fed] : 'A';
        r = recon_in_byte(&in, c);
        fed++;
    }
    CHECK(r == RECON_IN_STOP && fed == RECON_LINE && in.used == 0);
    for (size_t i = 0; i + 1 < lv.size(); ++i) recon_in_byte(&in, lv[i]);
    CHECK(recon_in_byte(&in, '\n') == RECON_IN_FX);
}

static void meter()
{
    // a frame's strongest over its mean: noise about 1 dB, a tone 30 dB over about 29 (2 codes a dB)
    uint8_t codes[512];
    for (int i = 0; i < 512; ++i) codes[i] = (uint8_t)(60 + (i * 7) % 5);
    int32_t snr = recon_frame_snr10(codes, 512, 2);
    CHECK(snr >= 0 && snr < 30);
    codes[100] = 120;
    snr = recon_frame_snr10(codes, 512, 2);
    CHECK(snr > 280 && snr <= 300);
    // the bins next to DC and the band's edges are left out
    uint8_t c2[512];
    memset(c2, 60, sizeof c2);
    for (int i : { 0, 3, 15, 497, 511, 226, 256, 286 }) c2[i] = 250;
    CHECK(recon_frame_snr10(c2, 512, 2) == 0);
    c2[16] = 100;                                          // the first bin counted
    CHECK(recon_frame_snr10(c2, 512, 2) > 190);
    CHECK(recon_frame_snr10(codes, 32, 2) == 0 && recon_frame_snr10(codes, 512, 0) == 0 &&
          recon_frame_snr10(nullptr, 512, 2) == 0);
    for (unsigned n : { 64u, 256u, 1024u, 2048u }) {       // every FFT size ESP-SDR sends
        uint8_t big[2048];
        memset(big, 70, sizeof big);
        big[n / 4] = 130;
        CHECK(recon_frame_snr10(big, n, 2) > 290 && recon_frame_snr10(big, n, 2) <= 300);
    }

    recon_meter_t m;
    memset(&m, 0, sizeof m);
    uint8_t s;
    CHECK(recon_status(&m, 1000, &s) == RECON_ST_OFF);     // no frame yet
    recon_meter_frame(&m, 50, 1000);                       // noise: quiet
    CHECK(recon_status(&m, 1010, &s) == RECON_ST_QUIET && s == 0);
    recon_meter_frame(&m, 150, 2000);                      // 15 dB: a signal, the weakest
    CHECK(recon_status(&m, 2000, &s) == RECON_ST_SIGNAL && s == 0);
    recon_meter_frame(&m, 450, 3000);                      // 45 dB: the strongest
    CHECK(recon_status(&m, 3000, &s) == RECON_ST_SIGNAL && s == 255);
    recon_meter_frame(&m, 300, 3001);                      // 30 dB: about the middle (held at 45 first)
    CHECK(recon_status(&m, 3001, &s) == RECON_ST_SIGNAL && s == 255);
    recon_meter_frame(&m, 600, 3100);
    CHECK(recon_status(&m, 3100, &s) == RECON_ST_SIGNAL && s == 255);
    // weaker frames: it falls 20 dB a second
    recon_meter_frame(&m, 0, 3600);
    CHECK(recon_meter_now(&m, 3600) == 500);
    recon_meter_frame(&m, 0, 4600);
    CHECK(recon_meter_now(&m, 4600) == 300);
    CHECK(recon_status(&m, 4600, &s) == RECON_ST_SIGNAL && s > 110 && s < 145);
    for (uint32_t t = 4700; t <= 6000; t += 100) recon_meter_frame(&m, 20, t);
    CHECK(recon_status(&m, 6000, &s) == RECON_ST_QUIET);
    // no frame for RECON_HOLD_MS: off (a retune's gap between two streams is not)
    CHECK(recon_status(&m, 6000 + RECON_HOLD_MS, &s) == RECON_ST_QUIET);
    CHECK(recon_status(&m, 6000 + RECON_HOLD_MS + 1, &s) == RECON_ST_OFF);
    // the clock's wrap: a frame at 0 counts
    memset(&m, 0, sizeof m);
    recon_meter_frame(&m, 400, 0);
    CHECK(recon_status(&m, 1, &s) == RECON_ST_SIGNAL);

    // colours: quiet breathes blue, never dark; a signal red (weak) .. yellow .. green (strong)
    int lo = 255, hi = 0;
    for (uint32_t t = 0; t < 4000; t += 25) {
        fx_rgb_t c = recon_status_rgb(RECON_ST_QUIET, 0, t);
        CHECK(c.r == 0 && c.b >= 38 && c.g == c.b / 4);
        lo = c.b < lo ? c.b : lo;
        hi = c.b > hi ? c.b : hi;
    }
    CHECK(lo <= 45 && hi >= 245);
    fx_rgb_t w = recon_status_rgb(RECON_ST_SIGNAL, 0, 0), y = recon_status_rgb(RECON_ST_SIGNAL, 128, 0),
             g = recon_status_rgb(RECON_ST_SIGNAL, 255, 0), o = recon_status_rgb(RECON_ST_OFF, 0, 0);
    CHECK(w.r == 255 && w.g == 0 && w.b == 0);
    CHECK(y.r >= 250 && y.g == 255 && y.b == 0);
    CHECK(g.r == 0 && g.g == 255 && g.b == 0);
    CHECK(!o.r && !o.g && !o.b);
    for (int st = 0; st <= 255; ++st) {
        fx_rgb_t c = recon_status_rgb(RECON_ST_SIGNAL, (uint8_t)st, 0);
        CHECK(c.r == 255 || c.g == 255);                   // always at full: the level scales it
    }

    // the status light through the look engine, as recon_board.c draws it: FX_P_STATUS sides show it
    // (the level scaling it), the others play the look
    fx_t e;
    fx_init(&e, 3);
    fx_scene_t sc;
    memset(&sc, 0, sizeof sc);
    sc.s[FX_FRONT] = { FX_P_STATUS, { 0, 64, 255 }, { 0, 0, 0 }, 2000, 0 };
    sc.s[FX_BACK] = { FX_P_SOLID, { 255, 0, 140 }, { 0, 0, 0 }, 1000, 0 };
    fx_set_scene(&e, &sc, 1);
    fx_rgb_t green = recon_status_rgb(RECON_ST_SIGNAL, 255, 0);
    fx_set_status(&e, green, green);
    fx_rgb_t out[FX_SIDES];
    fx_render(&e, 5000, out);
    CHECK(out[FX_FRONT].r == 0 && out[FX_FRONT].g > 0 && out[FX_FRONT].b == 0);
    CHECK(out[FX_BACK].r > 0 && out[FX_BACK].g == 0 && out[FX_BACK].b > 0);
}

static void bat_line()
{
    char b[96];
    int n = recon_bat_line(b, sizeof b, 3912, 3901, 3925, false);
    CHECK(n > 0 && n < (int)sizeof b && b[n - 1] == '\n');
    CHECK(!strcmp(b, "BAT {\"mv\":3912,\"min\":3901,\"max\":3925,\"usb\":0,\"src\":\"sdr\"}\n"));
    CHECK(sdr_is_bat(b) && (size_t)n < SDR_BAT_LINE_MAX);
    n = recon_bat_line(b, sizeof b, 4350, 4100, 4400, true);
    CHECK(n > 0 && strstr(b, "\"usb\":1,") != nullptr);
    // the widest numbers still fit its line (96) and the S3's (the client keeps 95 of the JSON)
    n = recon_bat_line(b, sizeof b, INT_MIN, INT_MIN, INT_MIN, true);
    CHECK(n > 0 && n < (int)sizeof b && (size_t)n < SDR_BAT_LINE_MAX && strlen(b + 4) < 95);
    // a small buffer: never past its end (recon_board.c sends only a whole line)
    char small[10];
    n = recon_bat_line(small, sizeof small, 3912, 3901, 3925, false);
    CHECK(n >= (int)sizeof small && strlen(small) == sizeof small - 1);
}

// START? (recon_board_command): each step's ms from the one before it, the S3's parser reading it back
static void start_line()
{
    // as recon_board_mark keeps them: us since the chip's reset when each step ended
    int64_t us[RECON_T_N] = { 295123, 304999, 347000, 656000, 661500, 713000, 716000, 722000, 725000, 761000 };
    char b[160];
    int n = recon_start_line(b, sizeof b, us);
    CHECK(n > 0 && n < (int)sizeof b && b[n - 1] == '\n' && (int)strlen(b) == n);
    CHECK(!strcmp(b, "START main 295 nvs 9 wifi 43 phy 309 radio 5 rx 52 usb 3 board 6 serve 3 line 36\n"));
    // the S3 (sdr_client.c, the hello's START? step) reads the steps back as they came
    b[n - 1] = '\0';
    char got[112];
    CHECK(sdr_parse_start(b, got, sizeof got));
    CHECK(!strcmp(got, "main 295 nvs 9 wifi 43 phy 309 radio 5 rx 52 usb 3 board 6 serve 3 line 36"));
    // they add up to the last step's time: no ms lost to rounding each one
    long sum = 0, v;
    char name[16];
    int used;
    for (const char *p = got; sscanf(p, "%15s %ld%n", name, &v, &used) == 2; p += used) sum += v;
    CHECK(sum == 761);
    // a step not reached yet is left out; the next one counts from the one before it
    us[RECON_T_RADIO] = 0;
    us[RECON_T_LINE] = 0;
    n = recon_start_line(b, sizeof b, us);
    CHECK(!strcmp(b, "START main 295 nvs 9 wifi 43 phy 309 rx 57 usb 3 board 6 serve 3\n"));
    // before anything: a bare START, which the S3 takes as no steps
    int64_t none[RECON_T_N] = {};
    n = recon_start_line(b, sizeof b, none);
    CHECK(n == 6 && !strcmp(b, "START\n"));
    b[n - 1] = '\0';
    CHECK(!sdr_parse_start(b, got, sizeof got) && !got[0]);
    // a small buffer: never past its end, a whole step or none, the newline kept
    char small[24];
    us[RECON_T_RADIO] = 661500;
    n = recon_start_line(small, sizeof small, us);
    CHECK(n > 0 && n < (int)sizeof small && small[n - 1] == '\n' && (int)strlen(small) == n);
    CHECK(!strcmp(small, "START main 295 nvs 9\n"));
    CHECK(recon_start_line(small, 4, us) == 0);
}

int main()
{
    fx_lines();
    stream_input();
    meter();
    bat_line();
    start_line();
    printf("%d checks, %d failed (FX lines both ways, a stream's input, the status meter, the BAT line, START)\n",
           g_checks, g_fail);
    return g_fail ? 1 : 0;
}
