/*
 * piezo_voice_test - a voice heard over TALK out of the Recon's own beeper: the player whole (lib/recon_shell/src/
 * piezo_voice.cpp with its core, piezo_voice_core.c, TALK's codec, talk_core.c, and Opus's, lib/opus_dec), its task turn about with the
 * test's loop, the I2S port as IDF 4.4's driver has it (six buffers round and round, played again when the task is
 * late), the beeper's gate, the clock and the memory the test's own (test/host/voice_stub).
 *
 * What is looked at is the pin: every bit that goes out on it, when, and whose it was; and what comes of that out of
 * the beeper, by a model of the real one.
 *
 *   clean      an over as it came: begun in time, every frame said, the pin's wave what the path should make of the
 *              speech (worked out here another way), as loud as it was tuned to be, the bits' own noise out of the way
 *   order      frames the wrong way round, twice, or late but in time: bit for bit the same on the pin
 *   lost       one in eight never came: made from its neighbours, the time kept, the rest as it was; two and more in a
 *              row; the first, the last and the over's end among them; late ones after their turn
 *   dry        nothing for 300 ms in the middle: silence, and on again
 *   edges      a bridged hole joins on at both ends, a vowel's pitch goes on through it
 *   notice     the Recon's own notes have the beeper at once and through their rests; the voice waits, goes on where it
 *              was, no word lost, and catches up in the pauses; a mode's beep the same
 *   muted      the BUZZER switch, a press (piezo_voice_stop): quiet at once; on again, the next over is heard
 *   overs      one after another, the second waiting for the first
 *   the apps'  Opus, packets of the app's own coder (opus_voice): read as its sound was, a lost one from the one after it;
 *              an over of either kind after the other; broken ones, 60,000 random ones, no memory for the decoder
 *   clicks     the pin changes hands only while it is low, and no start or end is heard, in all of these
 *   given back the task, the port, the pin and every byte, after all of these; with no port, no task, no memory too
 *   bench      the console's `voice`
 *   up         a low voice moved up by all of it, a high one not at all: how far, how long it takes, whose it is, and a
 *              talker heard before known again by his board
 *   the net    in the player: begun in time, its end said, a notice in it (what it does to a voice: voice_net_test)
 *   sweep      `voice sweep`: the beeper measured by a microphone that hears what it is told to
 *   soak       minutes of all of it at random
 */
#include "piezo_voice.cpp"           /* whole, its statics too (the stubs come first on the include path) */

#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#include "opus_voice/packets.h"
#include "opus_voice/talker.h"

static int g_pass, g_fail;
#define CHECK(c, ...)                                             \
    do {                                                          \
        if (c) {                                                  \
            ++g_pass;                                             \
        } else {                                                  \
            ++g_fail;                                             \
            if (g_fail <= 40) {                                   \
                printf("FAIL %s:%d %s: ", __FILE__, __LINE__, #c); \
                printf(__VA_ARGS__);                              \
                printf("\n");                                     \
            }                                                     \
        }                                                         \
    } while (0)

/* ------------------------------------------------------------ the board */
Said Serial;
const i2s_signal_conn_t i2s_periph_signal[2] = { { 25 }, { 30 } };
static int64_t g_us = 5000000;
int64_t esp_timer_get_time(void) { return g_us; }
uint32_t millis(void) { return (uint32_t)(g_us / 1000); }
uint32_t micros(void) { return (uint32_t)g_us; }

/* the beeper's gate, and who else makes a sound */
static bool g_muted, g_note, g_seq, g_toning, g_pin, g_hold, g_fox, g_voice = true;
static int g_took, g_held;
static void note(bool on) { if ((g_note = on)) g_pin = false; }          /* (at once: rb_buzz_note takes it back itself) */
static void mute(bool on) { if ((g_muted = on)) g_pin = false; }
bool rb_buzz_on(void) { return !g_muted; }
int rb_buzz_stream(uint32_t sig, bool take)
{
    CHECK(sig == 30, "signal %u", sig);
    const int now = g_muted ? RB_BUZZ_MUTED : g_note ? RB_BUZZ_OWN : RB_BUZZ_FREE;
    const bool had = g_pin;
    g_pin = take && now == RB_BUZZ_FREE;
    g_took += g_pin && !had;
    return now;
}
bool rb_buzz_streaming(uint32_t) { return g_pin; }
void rb_buzz_modes_hold(bool on) { g_hold = on, ++g_held; }
bool shell_sounding(void) { return g_seq; }
bool talk_toning(void) { return g_toning; }
bool talk_voice(void) { return g_voice; }
bool fox_hunt_beeps(void) { return g_fox; }

/* the microphone, for `voice sweep`: it hears the beeper's own note as loud as k_hears says */
static struct { mic_tap_t tap; bool on; int64_t since; int hz; double ph; } M;
static double k_hears(double hz) { return -20 - 24 * fabs(log2(hz / 4000)); }                  /* dBFS */
void rb_buzz_note(uint16_t hz, uint16_t duty) { M.hz = duty ? hz : 0; }
void mic_set_key_tap(mic_tap_t fn) { M.tap = fn; }
void mic_want(int who, bool on)
{
    CHECK(who == MIC_BY_KEY && on != M.on, "the microphone asked for by %d: %d", who, on);
    M.on = on, M.since = g_us;
}
mic_state_t mic_state(void) { return !M.on ? MIC_OFF : g_us - M.since < 80000 ? MIC_STARTING : MIC_RUN; }
uint32_t mic_rate(void) { return MIC_RATE; }
static void mic_step(void)           /* a read each 32 ms */
{
    if (mic_state() != MIC_RUN || !M.tap || (g_us - M.since) / 1000 % (MIC_HOP * 1000 / MIC_RATE)) return;
    static int16_t pcm[MIC_HOP];
    static std::mt19937 r(9);
    for (int16_t &v : pcm) {
        M.ph += 2 * M_PI * M.hz / MIC_RATE;
        v = (int16_t)lrint((M.hz ? 32767 * pow(10, k_hears(M.hz) / 20) * sin(M.ph) : 0) + (double)(r() % 41) - 20);
    }
    M.tap(pcm, MIC_HOP, MIC_RATE);
}

/* memory: internal 96 KB free, as on the board with everything running */
struct Piece { void *p; size_t n; bool internal; };
static std::vector<Piece> g_mem;
static size_t g_internal = 96 * 1024;
static bool g_noPsram;
static size_t g_never;               /* a piece of PSRAM of this size there never is */
static void *take_mem(size_t n, uint32_t caps, bool clear)
{
    const bool in = caps & MALLOC_CAP_INTERNAL;
    if (!in && (g_noPsram || n == g_never)) return nullptr;
    void *p = malloc(n);
    memset(p, clear ? 0 : 0xA5, n);
    g_mem.push_back({ p, n, in });
    if (in) g_internal -= n;
    return p;
}
void *heap_caps_malloc(size_t n, uint32_t caps) { return take_mem(n, caps, false); }
void *heap_caps_calloc(size_t c, size_t n, uint32_t caps) { return take_mem(c * n, caps, true); }
void heap_caps_free(void *p)
{
    if (!p) return;
    for (auto &m : g_mem)
        if (m.p == p) {
            if (m.internal) g_internal += m.n;
            m = g_mem.back();
            g_mem.pop_back();
            free(p);
            return;
        }
    CHECK(false, "freed what was never taken");
}
size_t heap_caps_get_free_size(uint32_t caps) { return caps & MALLOC_CAP_INTERNAL ? g_internal : 6 * 1024 * 1024; }
int mbedtls_base64_decode(unsigned char *dst, size_t dlen, size_t *olen, const unsigned char *src, size_t slen)
{
    uint32_t v = 0;
    int bits = 0;
    *olen = 0;
    for (size_t i = 0; i < slen && src[i] != '='; ++i) {
        static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const char *at = strchr(k, src[i]);
        if (!at || !src[i]) return -0x2C;
        v = v << 6 | (uint32_t)(at - k), bits += 6;
        if (bits >= 8) {
            if (*olen >= dlen) return -0x2A;
            dst[(*olen)++] = (unsigned char)(v >> (bits -= 8));
        }
    }
    return 0;
}

/* the task: a thread that runs only while the test lets it */
static std::mutex g_m;
static std::condition_variable g_cv;
static bool g_its, g_alive, g_noTask;
static std::thread g_th;
static int64_t g_wake;               /* it sleeps till then (us); -1: it waits for a buffer */
static int g_tasks;
static void give_turn(void)
{
    std::unique_lock<std::mutex> l(g_m);
    g_its = false;
    g_cv.notify_all();
    g_cv.wait(l, [] { return g_its; });
}
static void let_run(void)            /* until it waits again, or is gone */
{
    {
        std::unique_lock<std::mutex> l(g_m);
        if (!g_alive) return;
        g_its = true;
        g_cv.notify_all();
        g_cv.wait(l, [] { return !g_its; });
        if (g_alive) return;
    }
    g_th.join();
}
int xTaskCreatePinnedToCore(void (*f)(void *), const char *, uint32_t stack, void *arg, unsigned prio, TaskHandle_t *, int core)
{
    if (g_noTask) return 0;
    CHECK(core == 1 && prio == 5 && stack == 6144 && !g_alive, "core %d, priority %u, %u bytes of stack, another one %d", core, prio, stack, g_alive);
    g_internal -= stack + 400;
    ++g_tasks;
    g_alive = true, g_its = false;
    g_wake = g_us;
    g_th = std::thread([f, arg] {
        { std::unique_lock<std::mutex> l(g_m); g_cv.wait(l, [] { return g_its; }); }
        f(arg);
    });
    return pdPASS;
}
void vTaskDelete(TaskHandle_t)
{
    std::unique_lock<std::mutex> l(g_m);
    g_alive = g_its = false;
    g_internal += 6144 + 400;
    g_cv.notify_all();
}
static const std::thread::id g_loop = std::this_thread::get_id();
void vTaskDelay(TickType_t t)
{
    if (std::this_thread::get_id() == g_loop) return;                           /* (the loop's: no one else runs meanwhile) */
    g_wake = g_us + (int64_t)t * 1000, give_turn();
}
uint32_t uxTaskGetStackHighWaterMark(TaskHandle_t) { return 1234; }

/* the port: IDF 4.4's, its buffers sent one after the other for ever, each free to be written once it is out */
typedef std::vector<uint32_t> Buf;
static struct {
    bool on, taken, none;            /* taken: something else has it; none: no memory for it */
    Buf buf[PVC_WAY];
    std::deque<int> free;
    int at;                          /* the one that goes out */
    int64_t since;                   /* ... since */
} P;
static int g_ports;
esp_err_t i2s_driver_install(i2s_port_t port, const i2s_config_t *c, int, void *)
{
    CHECK(port == I2S_NUM_1 && c->mode == (I2S_MODE_MASTER | I2S_MODE_TX) && c->sample_rate == 48000 && c->bits_per_sample == 32 &&
          c->channel_format == I2S_CHANNEL_FMT_RIGHT_LEFT && c->communication_format == I2S_COMM_FORMAT_STAND_MSB &&
          c->dma_buf_count == PVC_WAY && c->dma_buf_len == PVC_OUT, "the port's set-up");
    if (P.taken || P.on) return ESP_ERR_INVALID_STATE;
    if (P.none) return ESP_ERR_NO_MEM;
    for (Buf &b : P.buf) b.assign(PVC_WORDS, 0);
    P.free.clear();
    P.at = 0;
    P.since = g_us;
    P.on = true;
    g_internal -= sizeof(uint32_t) * PVC_WAY * PVC_WORDS + 800;
    ++g_ports;
    return ESP_OK;
}
esp_err_t i2s_driver_uninstall(i2s_port_t)
{
    CHECK(P.on, "let go twice");
    CHECK(!g_pin, "the port goes with the pin still on it");
    P.on = false;
    g_internal += sizeof(uint32_t) * PVC_WAY * PVC_WORDS + 800;
    return ESP_OK;
}
esp_err_t i2s_write(i2s_port_t, const void *src, size_t n, size_t *put, TickType_t)
{
    CHECK(P.on && n == PVC_WORDS * 4, "%zu bytes to a port that is %d", n, P.on);
    if (P.free.empty()) {
        g_wake = -1;
        give_turn();
    }
    memcpy(P.buf[P.free.front()].data(), src, n);
    P.free.pop_front();
    *put = n;
    return ESP_OK;
}

/* ------------------------------------------------------------ the pin */
/* Each sample of 48 kHz on the pin: its mean, 0 .. 1, while the voice has it; else whose it is. */
enum { LOW = -1, NOTE = -2 };
static std::vector<float> g_heard;
static int64_t g_t0;                 /* g_heard[0]'s time */
static bool g_stuck;                 /* the task gets no time (the flash is written) */
static bool g_was;
static std::vector<std::pair<int64_t, talk_frame_t>> g_none;

struct Post { int64_t us; talk_frame_t f; uint8_t over; std::vector<uint8_t> d; bool ends; };     /* a frame that comes */
static std::deque<Post> g_post;

static float mean_of(const uint32_t *w) { return (float)(__builtin_popcount(w[0]) + __builtin_popcount(w[1])) / 64.0f; }

static int g_behind;                 /* ms: the pass's clock was read so long before a frame in it came */

static void ms_step(void)            /* the loop's pass, and a millisecond goes by on the pin */
{
    while (!g_post.empty() && g_post.front().us <= g_us) {
        Post p = g_post.front();
        g_post.pop_front();
        p.f.data = p.d.data();
        if (p.f.ndata >= 0) piezo_voice_frame(p.f, p.over);
        if (p.ends) piezo_voice_end(p.over);
    }
    piezo_voice_service(millis() - (uint32_t)g_behind);
    mic_step();
    if (g_alive && g_wake >= 0 && g_wake <= g_us && !g_stuck) let_run();
    for (int i = 0; i < 48; ++i) {
        const bool pin = g_pin && P.on;
        float v = 0;
        if (P.on) v = mean_of(&P.buf[P.at][2 * (size_t)((g_us - P.since) * 48 / 1000 + i)]);
        g_heard.push_back(g_note && !g_muted ? (float)NOTE : pin ? v : (float)LOW);
        /* it changes hands: low, or it clicks. (Taken by a note or the switch, it is cut, as asked: the note covers it) */
        if (pin != g_was && !g_note && !g_muted) CHECK(v < 0.02f, "the pin %s at %.2f of its voltage", pin ? "taken" : "let go", v);
        g_was = pin;
    }
    g_us += 1000;
    if (P.on && g_us - P.since >= PVC_BLOCK_US) {    /* a buffer is out: the next one, and the task may fill this */
        P.since += PVC_BLOCK_US;
        if (P.free.size() >= PVC_WAY - 1) P.free.pop_front();
        P.free.push_back(P.at);
        P.at = (P.at + 1) % PVC_WAY;
    }
    if (g_alive && g_wake < 0 && !P.free.empty() && !g_stuck) let_run();
}
static void run(int ms) { for (int i = 0; i < ms; ++i) ms_step(); }

/* A fresh start for a test: nothing on, nothing kept. */
static void fresh(void)
{
    run(50);
    g_heard.clear();
    g_t0 = g_us;
    memset(&s_t, 0, sizeof s_t);
    Serial.s.clear();
}
static size_t at_ms(double ms) { return (size_t)(ms * 48); }

/* All of it given back: no task, no port, no pin, not a byte. */
static void given_back(const char *what, int within = 300)
{
    int ms = 0;
    for (; ms < within && (s_b || g_alive); ++ms) ms_step();
    size_t left = 0;
    for (auto &m : g_mem) if (m.p != s_say) left += m.n;
    CHECK(!s_b && !g_alive && !P.on && !g_pin && !left && g_internal == 96 * 1024 && !g_hold,
          "%s: the player %d, its task %d, the port %d, the pin %d, %zu bytes, %zu of internal memory, a hold %d, after %d ms", what,
          s_b != nullptr, g_alive, P.on, g_pin, left, g_internal, g_hold, ms);
}

/* ------------------------------------------------------------ what it sounds like */
struct Sos { double b0, b1, b2, a1, a2, z1 = 0, z2 = 0; double run(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2, z2 = b2 * x - a2 * y; return y; } };
/* A filter of two poles by the audio cookbook's formulas: 'h' a high-pass, 'l' a low-pass (q), 's' a shelf over hz (q:
 * its slope), 'b' a bell about hz. */
static Sos cook(char what, double hz, double q, double db = 0, double rate = 48000)
{
    const double A = pow(10, db / 40), w = 2 * M_PI * hz / rate, c = cos(w), al = sin(w) / (2 * q), r = sin(w) * sqrt(A * ((A + 1 / A) * (1 / q - 1) + 2));
    double b[3], a[3];
    if (what == 'h' || what == 'l') {
        const double s = what == 'h' ? -1 : 1;
        b[0] = b[2] = (1 - s * c) / 2, b[1] = s - c, a[0] = 1 + al, a[1] = -2 * c, a[2] = 1 - al;
    } else if (what == 'b') {
        b[0] = 1 + al * A, b[1] = a[1] = -2 * c, b[2] = 1 - al * A, a[0] = 1 + al / A, a[2] = 1 - al / A;
    } else {
        b[0] = A * (A + 1 + (A - 1) * c + r), b[1] = -2 * A * (A - 1 + (A + 1) * c), b[2] = A * (A + 1 + (A - 1) * c - r);
        a[0] = A + 1 - (A - 1) * c + r, a[1] = 2 * (A - 1 - (A + 1) * c), a[2] = A + 1 - (A - 1) * c - r;
    }
    return Sos{ b[0] / a[0], b[1] / a[0], b[2] / a[0], a[1] / a[0], a[2] / a[0] };
}
/* The beeper as another Recon's microphone heard it through the air, within 2 dB of it from 2 to 8 kHz: next to nothing
 * under 2, its peak at 4.2. 84 dB at 10 cm for a whole-voltage square there. */
struct Beeper {
    Sos s[6] = { cook('h', 3090, 0.5098), cook('h', 3090, 0.6013), cook('h', 3090, 0.9000), cook('h', 3090, 2.5629), cook('b', 4200, 4.8, 10), cook('l', 10000, 0.7071) };
    double run(double x)
    {
        for (Sos &f : s) x = f.run(x);
        return x * 0.316;
    }
};
static double spl(double rms) { return 20 * log10(rms + 1e-12) + 84 - 20 * log10(0.9003); }
/* What comes out of it, -1 .. 1 the pin's swing (low: nothing). */
static std::vector<double> sound(size_t a, size_t b)
{
    Beeper h;
    std::vector<double> y;
    for (size_t i = a > 4800 ? a - 4800 : 0; i < b && i < g_heard.size(); ++i) {
        const double v = h.run(g_heard[i] >= 0 ? 2 * g_heard[i] : 0);
        if (i >= a) y.push_back(v);
    }
    return y;
}
static double rms(const std::vector<double> &x, size_t a = 0, size_t n = ~(size_t)0)
{
    double e = 0;
    const size_t b = n > x.size() || a + n > x.size() ? x.size() : a + n;
    for (size_t i = a; i < b; ++i) e += x[i] * x[i];
    return b > a ? sqrt(e / (double)(b - a)) : 0;
}

/* ------------------------------------------------------------ a talker */
/* Speech of the test's own, 8 kHz, as TALK's microphone chain leaves it (-20.9 dBFS): vowels whose pitch falls, an s now
 * and then, 10 ms from one into the next; every half a second ends with 130 ms of the room. */
static std::vector<double> speech(int frames, uint32_t seed = 1)
{
    std::mt19937 r(seed);
    std::normal_distribution<double> nz;
    static const double F[6][3] = { { 730, 1090, 2440 }, { 530, 1840, 2480 }, { 270, 2290, 3010 }, { 570, 840, 2410 }, { 300, 870, 2240 }, { 660, 1720, 2410 } };
    const int n = frames * TALK_FRAME_N, edge = 80;
    std::vector<double> x((size_t)n + 4000);
    for (int at = 0; at < n;) {
        const int still = at / 4000 * 4000 + 4000 - 1040, rest = still - at;
        const int kind = rest < 400 ? 8 : (int)(r() % 8), len = kind == 8 ? at / 4000 * 4000 + 4000 - at : std::min(rest, 700 + (int)(r() % 900));
        std::vector<double> s((size_t)(len + edge));
        double ph = 0, lp = 0, y[3][2] = {}, last = 0, hz = 110 + (double)(r() % 120), e = 0;
        for (double &v : s) {
            v = nz(r);
            if (kind == 6 || kind == 7) {
                const double w = v;
                v -= 0.9 * last, last = w;
            } else if (kind < 6) {
                ph += hz / TALK_RATE, hz *= 0.99996;
                v *= 0.01;
                if (ph >= 1) ph -= 1, v += 1;
                v = lp += 0.5 * (v - lp);
                for (int k = 0; k < 3; ++k) {
                    const double q = exp(-M_PI * (60 + 30 * k) / TALK_RATE), c = 2 * q * cos(2 * M_PI * F[kind][k] / TALK_RATE), u = v + c * y[k][0] - q * q * y[k][1];
                    y[k][1] = y[k][0], v = y[k][0] = u;
                }
            }
            e += v * v;
        }
        const double g = (kind == 8 ? 0.0012 : kind >= 6 ? 0.05 : 0.1) / sqrt(e / (double)s.size());
        for (int i = 0; i < len + edge; ++i) x[(size_t)(at + i)] += s[(size_t)i] * g * std::min(1.0, std::min((i + 1.0) / edge, (double)(len + edge - i) / edge));
        at += len;
    }
    x.resize((size_t)n);
    for (double &v : x) v = std::max(-0.7, std::min(0.7, v));
    return x;
}

static const uint8_t *g_from;        /* the board the next over comes from */
struct Over { std::vector<Post> f; std::vector<double> x; uint8_t over; int64_t us; };
/* The over as it goes out: a frame each 40 ms from `in` ms on, the last marked as the end. */
static Over over_of(const std::vector<double> &x, int in = 0, uint16_t seq = 0)
{
    Over o;
    o.x = x;
    o.over = piezo_voice_next(g_from);
    o.us = g_us + in * 1000;
    talk_adpcm_t enc;
    talk_adpcm_init(&enc);
    const int n = (int)x.size() / TALK_FRAME_N;
    for (int k = 0; k < n; ++k) {
        int16_t pcm[TALK_FRAME_N];
        for (int i = 0; i < TALK_FRAME_N; ++i) pcm[i] = (int16_t)lrint(x[(size_t)(k * TALK_FRAME_N + i)] * 32767);
        Post p = {};
        p.f.codec = TALK_CODEC_ADPCM;
        p.f.seq = (uint16_t)(seq + k);
        p.f.st = enc;
        p.d.resize(TALK_FRAME_N / 2);
        talk_adpcm_encode(&enc, pcm, TALK_FRAME_N, p.d.data());
        p.f.ndata = TALK_FRAME_N / 2;
        p.f.flags = k == n - 1 ? TALK_F_END : 0;
        p.ends = k == n - 1;
        p.us = o.us + (int64_t)k * TALK_FRAME_MS * 1000;
        p.over = o.over;
        o.f.push_back(p);
    }
    return o;
}
static void send(const std::vector<Post> &f)
{
    for (const Post &p : f) g_post.push_back(p);
    std::stable_sort(g_post.begin(), g_post.end(), [](const Post &a, const Post &b) { return a.us < b.us; });
}

/* Where the voice is first and last on the pin (samples of g_heard; -1 nowhere): more than its way up and down. */
static int first_sound(size_t from = 0)
{
    for (size_t i = from; i < g_heard.size(); ++i) if (g_heard[i] > 0.56f) return (int)i;
    return -1;
}
static int last_sound(void)
{
    for (size_t i = g_heard.size(); i-- > 0;) if (g_heard[i] > 0.56f) return (int)i;
    return -1;
}
/* The wave on the pin there, -1 .. 1 (0 where it is not the voice's). */
static double pin_at(const std::vector<float> &h, int i) { return i < 0 || i >= (int)h.size() || h[(size_t)i] < 0 ? 0 : 2 * h[(size_t)i] - 1; }

/* How alike a[ia ..] and b[ib ..] are over n samples, 48 kHz: 1 the same shape. What the bits add over 8 kHz is left out
 * (a running mean of 5). */
static double alike(const std::vector<float> &a, int ia, const std::vector<float> &b, int ib, int n)
{
    double ab = 0, aa = 1e-12, bb = 1e-12, sa = 0, sb = 0;
    for (int i = -2; i < 2; ++i) sa += pin_at(a, ia + i), sb += pin_at(b, ib + i);
    for (int i = 0; i < n; ++i) {
        sa += pin_at(a, ia + i + 2), sb += pin_at(b, ib + i + 2);
        ab += sa * sb, aa += sa * sa, bb += sb * sb;
        sa -= pin_at(a, ia + i - 2), sb -= pin_at(b, ib + i - 2);
    }
    return ab / sqrt(aa * bb);
}
/* Where in b, from `lo` to `hi`, the n samples of a from ia on are found; how well, to *how. */
static int find_in(const std::vector<float> &a, int ia, const std::vector<float> &b, int lo, int hi, int n, double *how)
{
    int at = lo;
    double best = -2;
    for (int k = lo; k <= hi; k += 3) {
        const double c = alike(a, ia, b, k, n);
        if (c > best) best = c, at = k;
    }
    for (int k = std::max(lo, at - 3); k <= std::min(hi, at + 3); ++k) {
        const double c = alike(a, ia, b, k, n);
        if (c > best) best = c, at = k;
    }
    *how = best;
    return at;
}

/* ------------------------------------------------------------ the tests */
static std::vector<float> g_ref;     /* an over of 4 s said as it came */
static Over g_refOver;
static int g_refFrom;

/* The pin's wave for y (at rate), worked out here as s_set has it (the net off, the voice not up): 16 kHz by a long sum of
 * sines, the drive, 48 kHz by one sum over those, then the cut as voice_net.h tells it: what is past the ends is cut, and
 * what that took off, 2 to 10 kHz of it, put back, twice. n samples from `from` on (48 kHz), 50 ms before it and after.
 * (Not here: the talker's level helped, his pauses lowered.) */
static std::vector<float> wave_of(const std::vector<double> &y, int rate, int from, int n)
{
    std::vector<double> x(y);
    if (rate == 8000) {
        x.assign(2 * y.size(), 0);
        for (int i = 0; i < (int)x.size(); ++i)
            for (int k = i / 2 - 40; k <= i / 2 + 40; ++k)
                if (k >= 0 && k < (int)y.size()) {
                    const double d = i / 2.0 - k;
                    x[(size_t)i] += y[(size_t)k] * (fabs(d) < 1e-9 ? 1 : sin(M_PI * d) / (M_PI * d)) * (0.5 + 0.5 * cos(M_PI * d / 41));
                }
    }
    for (double &v : x) v *= pow(10, s_set.drive / 20);
    std::vector<double> want((size_t)(n + 4800));
    const double c = 8600 / 8000.0;                                           /* (a low-pass at 8.6 kHz, half a millisecond either way) */
    for (int i = 0; i < (int)want.size(); ++i) {
        const double t = (from - 2400 + i) / 3.0;                              /* in samples of 16 kHz */
        for (int k = (int)floor(t) - 8; k <= (int)floor(t) + 8; ++k) {
            const double d = t - k, u = d / 16;
            if (k < 0 || k >= (int)x.size() || fabs(u) >= 0.5) continue;
            want[(size_t)i] += x[(size_t)k] * (fabs(d) < 1e-9 ? c : sin(c * M_PI * d) / (M_PI * d)) * (0.42 + 0.5 * cos(2 * M_PI * u) + 0.08 * cos(4 * M_PI * u));
        }
    }
    static double band[401];                                                  /* (longer than its own: the same band, a Hann's window) */
    for (int i = 0; i < 401; ++i) {
        const double t = (i - 200) / 48000.0;
        band[i] = (i == 200 ? 2 * (9750.0 - 1950) : (sin(2 * M_PI * 9750 * t) - sin(2 * M_PI * 1950 * t)) / (M_PI * t)) / 48000 * (0.5 + 0.5 * cos(M_PI * (i - 200) / 201));
    }
    for (int turn = 0; turn < 2; ++turn) {
        std::vector<double> z(want);
        for (int i = 0; i < (int)want.size(); ++i) {
            const double e = want[(size_t)i] > 1 ? want[(size_t)i] - 1 : want[(size_t)i] < -1 ? want[(size_t)i] + 1 : 0;
            z[(size_t)i] -= e;
            for (int k = 0; e != 0 && k < 401; ++k) if (i + k - 200 >= 0 && i + k - 200 < (int)z.size()) z[(size_t)(i + k - 200)] += e * band[k];
        }
        want = z;
    }
    std::vector<float> pin;
    for (double v : want) pin.push_back((float)(0.5 + 0.475 * (v < -1 ? -1 : v > 1 ? 1 : v)));
    return pin;
}

static void t_clean(void)
{
    fresh();
    const auto x = speech(100);
    g_refOver = over_of(x);
    send(g_refOver.f);
    const int took = g_took;
    run(4450);
    g_ref = g_heard;
    const int a = g_refFrom = first_sound(), b = last_sound();
    const double begun = a / 48.0, ended = b / 48.0;
    CHECK(begun > 130 && begun < 190, "the first sound %.0f ms after the first frame", begun);
    CHECK(ended > begun + 3700 && ended < 4000 + begun + 10, "the last at %.0f ms", ended);
    CHECK(s_t.n.frames == 100 && !s_t.n.bridged && !s_t.n.held && !s_t.n.late && !s_t.n.copies && !s_t.n.dry && !s_t.n.skipped && !s_t.n.cut && !s_t.full,
          "frames %u bridged %u held %u late %u copies %u dry %u skipped %u cut %u", s_t.n.frames, s_t.n.bridged, s_t.n.held, s_t.n.late,
          s_t.n.copies, s_t.n.dry, s_t.n.skipped, s_t.n.cut);
    CHECK(g_took == took + 1, "the pin taken %d times", g_took - took);
    CHECK(!s_t.late && s_t.gap_max <= 8000, "late %u, the longest gap %u us", s_t.late, s_t.gap_max);
    given_back("an over");
    CHECK(s_t.least > 78 * 1024 && s_t.least < 84 * 1024, "%u bytes free while it played", s_t.least);

    /* its wave, worked out another way (wave_of): alike but for the gain's slow help and the rests */
    std::vector<double> y;
    for (const Post &p : g_refOver.f) {
        int16_t pcm[TALK_FRAME_N];
        talk_adpcm_t st = p.f.st;
        talk_adpcm_decode(&st, p.d.data(), TALK_FRAME_N, pcm);
        for (int16_t v : pcm) y.push_back(v / 32768.0);
    }
    const int n = at_ms(1500);                                             /* 1.5 s of it, from its first second on */
    const auto want = wave_of(y, TALK_RATE, (int)at_ms(1000) - (int)at_ms(begun), n);
    double how = 0;
    const int at = find_in(want, 2400, g_ref, at_ms(1000) - 480, at_ms(1000) + 960, n, &how);
    CHECK(how > 0.975, "the pin's wave against the one worked out: %.3f alike at best, %.1f ms on", how, (at - (int)at_ms(1000)) / 48.0);

    /* how loud, out of the beeper's model: at 50 cm, 14 dB less than at 10 */
    const auto s = sound((size_t)a, (size_t)b);
    const double loud = spl(rms(s)) - 14;
    CHECK(loud > 37 && loud < 50, "%.1f dB at 50 cm", loud);          /* (with the net in it: t_net) */

    /* the start and the end: the pin's way from 0 volts to the middle and back, any 2 ms of it under 36 dB at 10 cm
     * (22 at 50: no one hears that), where the voice has 66 */
    size_t up = 0, down = g_ref.size();
    while (up < down && g_ref[up] < 0) ++up;
    while (down > up && g_ref[down - 1] < 0) --down;
    double loudest[2] = { 0, 0 };
    for (int e = 0; e < 2; ++e) {
        const auto w = e ? sound(down - at_ms(18), down + at_ms(10)) : sound(up, up + at_ms(20));
        for (size_t i = 0; i + at_ms(2) <= w.size(); i += at_ms(1)) loudest[e] = std::max(loudest[e], rms(w, i, at_ms(2)));
    }
    CHECK(spl(loudest[0]) < 36 && spl(loudest[1]) < 36, "its way up %.1f dB at 10 cm, down %.1f", spl(loudest[0]), spl(loudest[1]));
    printf("clean: first sound after %.0f ms, %.1f dB at 50 cm, %.3f alike, the pin up and down %.0f and %.0f dB at 10 cm\n", begun, loud, how, spl(loudest[0]),
           spl(loudest[1]));
}

/* Begun at the same time, bit for bit the same; some blocks later, the same wave (what the bits round off is another). */
static void same_as_ref(const char *what)
{
    const int a = first_sound(), off = a - g_refFrom, n = (int)at_ms(3900);
    CHECK(a >= 0 && off >= 0 && off <= (int)at_ms(20) && off % PVC_OUT == 0, "%s: first sound %.1f ms (%.1f)", what, a / 48.0, g_refFrom / 48.0);
    int bad = 0;
    if (!off) for (int i = 0; i < n; ++i) bad += g_heard[(size_t)(a + i)] != g_ref[(size_t)(g_refFrom + i)];
    const double how = alike(g_heard, a, g_ref, g_refFrom, n);
    CHECK(!bad && how > 0.998, "%s: %d samples differ, %.4f alike", what, bad, how);
}

static void t_order(void)
{
    std::mt19937 r(7);
    for (int round = 0; round < 4; ++round) {
        fresh();
        Over o = over_of(g_refOver.x, 0, (uint16_t)(round * 21845 - 40));      /* (its numbers go over the end of 16 bits) */
        auto f = o.f;
        for (size_t k = 1; k < f.size(); ++k) {
            if (round == 0 && k % 3 == 1 && k + 1 < f.size()) std::swap(f[k].us, f[k + 1].us);                    /* changed about */
            if (round == 1) f[k].us += k % 7 == 3 ? 85000 : 0;                                                    /* late, in time */
            if (round == 3) f[k].us += (int)(r() % 60) * 1000;                                                    /* any of it */
        }
        f.back().us = o.f.back().us + 60000;                                   /* (the end comes last, as the floor has it) */
        if (round >= 2) for (size_t k = 0; k + 1 < o.f.size(); k += 2) { Post p = o.f[k]; p.us += (int)(r() % 90) * 1000; f.push_back(p); }      /* twice */
        send(f);
        run(4400);
        CHECK(s_t.n.frames == 100 && !s_t.n.bridged && !s_t.n.held && !s_t.n.dry, "round %d: frames %u bridged %u held %u dry %u", round, s_t.n.frames,
              s_t.n.bridged, s_t.n.held, s_t.n.dry);
        same_as_ref("out of order");
        given_back("out of order");
    }
}

static void t_lost(void)
{
    std::mt19937 r(12);
    for (int round = 0; round < 8; ++round) {
        fresh();
        Over o = over_of(g_refOver.x);
        std::vector<Post> f;
        std::vector<bool> gone(o.f.size());
        for (size_t k = 0; k < o.f.size(); ++k) {
            if (round < 4) gone[k] = k > 3 && k + 1 < o.f.size() && r() % 100 < 12;
            if (round == 4) gone[k] = k % 10 >= 7 && k % 10 < 9;               /* two in a row */
            if (round == 5) gone[k] = k % 40 >= 14 && k % 40 < 17;             /* three: 120 ms */
            if (round == 6) gone[k] = k < 2 || k == 50;                        /* the first ones */
            if (round == 7) gone[k] = k >= 97 || k == 50;                      /* the last ones, and the end: it just stops */
            if (!gone[k]) f.push_back(o.f[k]);
        }
        if (round == 7) { Post p = o.f.back(); p.f.ndata = -1; p.ends = true; p.us += 500000; f.push_back(p); }   /* (the floor's word, after half a second) */
        send(f);
        run(4900);
        uint32_t lost = 0, holes = 0;
        for (size_t k = 0; k < gone.size(); ++k) lost += gone[k], holes += gone[k] && (!k || !gone[k - 1]);
        if (round < 6) {
            CHECK(s_t.n.frames == 100 - lost && s_t.n.bridged == holes && s_t.n.held <= (round == 5 ? holes : 0) && !s_t.n.dry,
                  "round %d: %u lost in %u holes: frames %u bridged %u held %u dry %u", round, lost, holes, s_t.n.frames, s_t.n.bridged, s_t.n.held, s_t.n.dry);
            /* the time kept (a hole of three may be as long as two), and all that is not beside a hole as it was */
            int worst = -1;
            double least = 2, off = 0;
            for (size_t k = 2; k + 1 < gone.size(); ++k) {
                if (gone[k] || gone[k - 1]) continue;
                const int at = g_refFrom + (int)k * (int)at_ms(40);
                double own = 0, c;
                for (int i = 0; i < (int)at_ms(30); ++i) own += pow(pin_at(g_ref, at + i), 2);
                if (own / at_ms(30) < 0.01) continue;                           /* (a pause) */
                if (round < 5) c = alike(g_heard, at, g_ref, at, at_ms(30));
                else off = std::max(off, (at - find_in(g_ref, at, g_heard, at - (int)at_ms(90), at + (int)at_ms(5), at_ms(30), &c)) / 48.0);
                if (c < least) least = c, worst = (int)k;
            }
            CHECK(least > 0.9 && off < 81, "round %d: frame %d only %.3f as it was, %.1f ms early", round, worst, least, off);
        } else if (round == 6) {
            CHECK(s_t.n.frames == 97 && s_t.n.bridged == 1, "the first two lost: frames %u bridged %u", s_t.n.frames, s_t.n.bridged);
        } else {
            CHECK(s_t.n.frames == 96 && s_t.n.bridged == 1 && s_t.n.held == 1, "the end lost: frames %u bridged %u held %u", s_t.n.frames, s_t.n.bridged, s_t.n.held);
        }
        given_back("frames lost", 200);
    }
    /* after their turn: let go, the hole before them held open with what went before, and no more said than was */
    fresh();
    Over o = over_of(g_refOver.x);
    auto f = o.f;
    for (size_t k = 10; k + 5 < f.size(); k += 10) f[k].us += 230000;
    send(f);
    run(4900);
    CHECK(s_t.n.late + s_t.n.frames + s_t.n.copies >= 100 && s_t.n.late >= 8 && s_t.n.bridged + s_t.n.held >= 8 && s_t.n.bridged + s_t.n.held <= 10,
          "late ones: frames %u late %u bridged %u held %u", s_t.n.frames, s_t.n.late, s_t.n.bridged, s_t.n.held);
    given_back("late ones");
}

static void t_dry(void)
{
    fresh();
    Over o = over_of(g_refOver.x);
    for (size_t k = 50; k < o.f.size(); ++k) o.f[k].us += 340000;              /* nothing for 340 ms, then on as before */
    send(o.f);
    run(4800);
    CHECK(s_t.n.frames == 100 && s_t.n.held == 1 && s_t.n.dry > 20, "dry: frames %u held %u dry %u", s_t.n.frames, s_t.n.held, s_t.n.dry);
    given_back("dry");
    /* and for good, without a word: after two seconds it is over */
    fresh();
    o = over_of(g_refOver.x);
    o.f.resize(40);
    send(o.f);
    run(1600);
    CHECK(s_b && g_alive, "it waits for more");
    run(2300);
    given_back("broken off", 1);
}

static void t_edges(void)
{
    static float past[PVC_PAST], next[TALK_FRAME_N], out[2 * TALK_FRAME_N], work[PVC_WORK];
    int kinds[3] = { 0, 0, 0 };
    for (int kind = 0; kind < 60; ++kind) {
        const double hz = 90 + 5 * kind, glide = 1 + 0.002 * (kind % 11 - 5);
        for (int len = 1; len <= 2; ++len) {
            std::vector<double> x;
            double ph = 0.37 * kind, p = hz;
            std::mt19937 r((unsigned)kind);
            std::normal_distribution<double> nz;
            for (int i = 0; i < PVC_PAST + 3 * TALK_FRAME_N; ++i) {
                ph += p / TALK_RATE;
                p *= 1 + (glide - 1) / 80;
                double v = 0;
                for (int h = 1; h * p < 3400; ++h) v += sin(2 * M_PI * h * ph + h * h) / (1 + fabs(h * p - 700) / 300);
                x.push_back(kind % 6 == 5 ? 0.09 * nz(r) : 0.05 * v);
            }
            const int n = len * TALK_FRAME_N;
            for (int i = 0; i < PVC_PAST; ++i) past[i] = (float)x[(size_t)i];
            for (int i = 0; i < TALK_FRAME_N; ++i) next[i] = (float)x[(size_t)(PVC_PAST + n + i)];
            const int how = pvc_bridge(past, next, out, n, false, work);
            ++kinds[how];
            /* at both ends no more of a jump than the sound itself makes from sample to sample */
            double step = 0, e0 = 0, e1 = 0;
            for (int i = 1; i < PVC_PAST; ++i) step = std::max(step, (double)fabsf(past[i] - past[i - 1]));
            for (int i = 1; i < TALK_FRAME_N; ++i) step = std::max(step, (double)fabsf(next[i] - next[i - 1]));
            const double j0 = fabsf(out[0] - past[PVC_PAST - 1]), j1 = fabsf(next[0] - out[n - 1]);
            CHECK(j0 < 1.3 * step && j1 < 1.3 * step, "a hole at %.0f Hz (%d): jumps of %.3f and %.3f, the sound's own %.3f", hz, how, j0, j1, step);
            for (int i = 0; i < PVC_PAST; ++i) e0 += past[i] * past[i] / PVC_PAST;
            for (int i = 0; i < n; ++i) e1 += out[i] * out[i] / n;
            CHECK(e1 > 0.35 * e0 && e1 < 2 * e0, "a hole at %.0f Hz (%d): its power %.2f of what was", hz, how, e1 / e0);
            /* one frame of a steady vowel: what is put there is what was there */
            if (kind % 6 != 5 && len == 1 && kind % 11 == 5) {
                double ab = 0, aa = 0, bb = 0;
                for (int i = 0; i < n; ++i) ab += out[i] * x[(size_t)(PVC_PAST + i)], aa += out[i] * out[i], bb += x[(size_t)(PVC_PAST + i)] * x[(size_t)(PVC_PAST + i)];
                CHECK(how == 2 && ab / sqrt(aa * bb) > 0.8, "a steady vowel at %.0f Hz bridged (%d): %.2f alike", hz, how, ab / sqrt(aa * bb));
            }
            /* with nothing after it: held, and half of it gone at its end */
            pvc_bridge(past, nullptr, out, TALK_FRAME_N, false, work);
            CHECK(fabsf(out[0] - past[PVC_PAST - 1]) < 1.3 * step, "held at %.0f Hz: a jump of %.3f, its own %.3f", hz, fabsf(out[0] - past[PVC_PAST - 1]), step);
        }
    }
    CHECK(kinds[0] > 10 && kinds[2] > 60, "noise %d, one side %d, led over %d", kinds[0], kinds[1], kinds[2]);
}

/* Notes over the voice: on and off at these ms; seq: the shell's own (its rests are known), else a mode's. */
static void over_it(const std::vector<std::pair<int, int>> &notes, bool seq, int total)
{
    const int t0 = (int)((g_us - g_t0) / 1000);
    for (int ms = 0; ms < total; ++ms) {
        bool on = false, all = false;
        for (auto &n : notes) on |= ms >= n.first && ms < n.second;
        if (!notes.empty()) all = ms >= notes.front().first && ms < notes.back().second;
        if (on != g_note) note(on);
        g_seq = seq && all;
        ms_step();
    }
    (void)t0;
}

static void t_notice(void)
{
    const struct { std::vector<std::pair<int, int>> notes; bool seq; } k[] = {
        { { { 1250, 1310 }, { 1350, 1410 }, { 1450, 1510 } }, true },          /* a detection: three notes with rests */
        { { { 1300, 1304 } }, true },                                          /* a tick */
        { { { 1301, 1303 } }, false },                                         /* ... over before the task looks */
        { { { 1250, 1310 }, { 1390, 1450 } }, false },                         /* a mode's: 80 ms between them */
        { { { 10, 100 } }, true },                                             /* as it fills */
        { { { 165, 172 } }, true },                                            /* ... on its way up */
        { { { 2250, 2850 } }, true },                                          /* a long one */
    };
    for (const auto &c : k) {
        fresh();
        Over o = over_of(g_refOver.x);
        send(o.f);
        over_it(c.notes, c.seq, 5200);
        const bool tick = c.notes.back().second - c.notes.front().first < 4;    /* (whose it was is not known) */
        const int from = (int)at_ms(c.notes.front().first), to = (int)at_ms(c.notes.back().second), wait = c.seq || tick ? PVC_SOON : PVC_AFTER;
        int voice = 0;
        for (int i = from; i < to; ++i) voice += g_heard[(size_t)i] >= 0;
        CHECK(!voice, "notes from %d ms: %d samples of the voice among them", c.notes.front().first, voice);
        const int again = first_sound((size_t)to), behind = c.notes.back().second - c.notes.front().first;
        if (c.notes.front().first < 150) {
            CHECK(again > to + (int)at_ms(wait) && (again - to) / 48.0 < wait + 170, "it begins %.0f ms after the note", (again - to) / 48.0);
            CHECK(s_t.n.frames + s_t.n.skipped == 100, "a note before it began: frames %u skipped %u", s_t.n.frames, s_t.n.skipped);
            given_back("a note before it began");
            continue;
        }
        CHECK(again > to + (int)at_ms(wait) && (again - to) / 48.0 < wait + 75, "it goes on %.0f ms after the notes", (again - to) / 48.0);
        /* what it goes on with: from where it was cut, or a little before, none of it left out. (Its first 8 ms come in
         * slowly; it is looked for with 60 ms, where there is sound) */
        double how = 0, e = 0;
        int s = again + (int)at_ms(8);
        for (;; s += (int)at_ms(10)) {
            e = 0;
            for (int i = 0; i < (int)at_ms(60); ++i) e += pow(pin_at(g_heard, s + i), 2) / at_ms(60);
            if (e > 0.1 || s > again + (int)at_ms(400)) break;
        }
        const int was = find_in(g_heard, s, g_ref, from - (int)at_ms(80), from + (s - again) + (int)at_ms(60), at_ms(60), &how);
        const double back = (from - (was - (s - again))) / 48.0;
        CHECK(how > 0.9 && back > -1.5 && back < 45, "cut at %d ms, it goes on %.1f ms before that (%.2f alike)", c.notes.front().first, back, how);
        CHECK(s_t.n.notices == 1 && !s_t.n.cut && !s_t.n.bridged && !s_t.n.dry && s_t.n.frames + s_t.n.skipped == 100,
              "notices %u, frames %u, skipped %u, cut %u, bridged %u, dry %u", s_t.n.notices, s_t.n.frames, s_t.n.skipped, s_t.n.cut, s_t.n.bridged, s_t.n.dry);
        given_back("a notice", 1000);
        const double end = last_sound() / 48.0, refEnd = 3990 + g_refFrom / 48.0;
        if (behind >= 250) CHECK(s_t.n.skipped >= 1 && end < refEnd + behind - 30, "%d ms behind: %u frames of pauses left out, over at %.0f ms (%.0f)", behind, s_t.n.skipped, end, refEnd);
    }
    /* a notice longer than all that is kept: what was said meanwhile goes, the newest is heard, and no word of it twice */
    fresh();
    const auto x = speech(250, 3);
    Over o = over_of(x);
    send(o.f);
    over_it({ { 1000, 3500 } }, true, 10600);
    CHECK(s_t.n.cut > 10 && s_t.n.frames + s_t.n.skipped + s_t.n.cut + s_t.full >= 250, "2.5 s of a notice: frames %u skipped %u cut %u full %u", s_t.n.frames,
          s_t.n.skipped, s_t.n.cut, s_t.full);
    given_back("a long notice", 1500);
}

static void t_muted(void)
{
    /* the switch off and on in the middle */
    fresh();
    Over o = over_of(g_refOver.x);
    send(o.f);
    run(1500);
    mute(true);
    const size_t off = g_heard.size();
    run(400);
    for (size_t i = off; i < g_heard.size(); ++i) if (g_heard[i] >= 0) { CHECK(false, "muted: the pin %.0f ms after", (i - off) / 48.0); break; }
    mute(false);
    const size_t on = g_heard.size();
    run(2600);
    const int again = first_sound(on);
    CHECK(again > 0 && (again - (int)on) / 48.0 < 260, "on again: the rest of it after %.0f ms", (again - (int)on) / 48.0);
    given_back("the switch");
    /* ... and to the end of it */
    fresh();
    o = over_of(g_refOver.x);
    send(o.f);
    run(700);
    mute(true);
    run(3600);
    given_back("muted to the end", 1);
    mute(false);
    /* a press: quiet, and not with a click; the frames that still come are the loop's to keep away */
    fresh();
    o = over_of(g_refOver.x);
    o.f.resize(40);
    send(o.f);
    run(1620);
    piezo_voice_stop();
    const size_t cut = g_heard.size();
    run(100);
    int last = 0;
    for (size_t i = cut; i < g_heard.size(); ++i) if (g_heard[i] >= 0) last = (int)(i - cut);
    CHECK(last / 48.0 > 20 && last / 48.0 < 60, "a press: the pin is free after %.0f ms", last / 48.0);
    given_back("a press", 1);
    /* Foxhunter's beeps wait while it speaks */
    fresh();
    g_fox = true;
    g_held = 0;
    o = over_of(g_refOver.x);
    send(o.f);
    run(500);
    CHECK(g_hold && g_held == 1, "Foxhunter's beeps held %d, %d times", g_hold, g_held);
    run(4000);
    CHECK(!g_hold && g_held == 2, "and let go %d, %d times", !g_hold, g_held);
    g_fox = false;
    given_back("Foxhunter");
}

static void t_overs(void)
{
    /* the second begins 30 ms after the first's end, which waits behind a notice: each is said whole, in its turn */
    fresh();
    Over a = over_of(speech(40, 5)), b = over_of(speech(40, 6), 40 * 40 + 30);
    send(a.f);
    send(b.f);
    over_it({ { 1000, 1300 } }, true, 4200);
    CHECK(s_t.n.frames + s_t.n.skipped == 80 && s_t.n.skipped <= 8 && s_t.voices == 1 && !s_t.n.bridged, "two overs: frames %u skipped %u, voices %u", s_t.n.frames,
          s_t.n.skipped, s_t.voices);
    given_back("two overs", 700);
    /* ... the first without its end: the second cuts it short, not itself */
    fresh();
    a = over_of(speech(40, 5)), b = over_of(speech(40, 6), 39 * 40 + 30);
    a.f.pop_back();
    send(a.f);
    send(b.f);
    run(3600);
    CHECK(s_t.n.frames + s_t.n.skipped >= 78 && s_t.voices == 1, "no end: frames %u skipped %u, voices %u", s_t.n.frames, s_t.n.skipped, s_t.voices);
    given_back("two overs, no end", 300);
    /* one that comes just as the task leaves */
    for (int ms = 0; ms < 60; ms += 2) {
        fresh();
        a = over_of(speech(10, 5)), b = over_of(speech(10, 6), 400 + 120 + ms);
        send(a.f);
        send(b.f);
        run(1300);
        CHECK(s_t.n.frames == 20, "another one %d ms after: frames %u, voices %u", 120 + ms, s_t.n.frames, s_t.voices);
        given_back("as it leaves", 200);
    }
    /* a very short one: one frame, and one that is only its end */
    fresh();
    a = over_of(speech(1, 8));
    send(a.f);
    run(400);
    CHECK(s_t.n.frames == 1 && first_sound() > 0, "one frame: %u", s_t.n.frames);
    given_back("one frame");
    fresh();
    a = over_of(speech(1, 8));
    a.f[0].f.ndata = 0;
    send(a.f);
    run(200);
    CHECK(!s_t.n.frames && first_sound() < 0, "only an end: %u", s_t.n.frames);
    given_back("only an end");
}

static void t_trouble(void)
{
    /* the task gets no time for a while (both cores wait for the flash): the port says the last 24 ms again, it goes on */
    fresh();
    Over o = over_of(g_refOver.x);
    send(o.f);
    run(1000);
    g_stuck = true;
    run(60);
    g_stuck = false;
    run(3400);
    CHECK(s_t.late == 1 && s_t.gap_max >= 60000 && s_t.n.frames + s_t.n.skipped == 100, "60 ms of no time: late %u, gap %u us, frames %u skipped %u", s_t.late, s_t.gap_max,
          s_t.n.frames, s_t.n.skipped);
    given_back("no time");
    /* no port for a while (a game gives it up): it is waited for, and nothing said is lost but the wait */
    fresh();
    P.taken = true;
    o = over_of(g_refOver.x);
    send(o.f);
    run(100);
    P.taken = false;
    run(4400);
    CHECK(s_t.n.frames + s_t.n.skipped == 100 && first_sound() > 0, "the port 100 ms late: frames %u", s_t.n.frames);
    given_back("the port late");
    /* too little internal memory at first (that game's): the same; the beeper is spoken for meanwhile, so that it gives it up */
    fresh();
    g_internal -= 40 * 1024;
    g_behind = 1;
    o = over_of(g_refOver.x);
    send(o.f);
    run(100);
    g_behind = 0;
    CHECK(piezo_voice_busy() && !g_alive && piezo_voice_over() < 0 && first_sound() < 0, "it waits for memory: busy %d, its task %d", piezo_voice_busy(), g_alive);
    g_internal += 40 * 1024;
    run(4400);
    CHECK(s_t.n.frames + s_t.n.skipped == 100 && s_t.voices == 1 && !s_t.no_ram, "memory 100 ms late: frames %u, voices %u, silent %u", s_t.n.frames, s_t.voices, s_t.no_ram);
    given_back("memory late");
    /* ... a press (piezo_voice_stop) while it waits: nothing of it is said after */
    fresh();
    g_internal -= 40 * 1024;
    o = over_of(g_refOver.x);
    o.f.resize(5);
    o.f.back().ends = true;
    send(o.f);
    run(220);
    CHECK(piezo_voice_busy() && !g_alive, "still waiting");
    piezo_voice_stop();
    g_internal += 40 * 1024;
    run(500);
    CHECK(first_sound() < 0 && !s_t.voices && !s_b, "stopped as it waited: %d voices", (int)s_t.voices);
    given_back("stopped as it waited", 1);
    /* no port at all, no memory for it, no task, too little memory, no PSRAM: no voice, nothing kept, and the next over is tried */
    for (int how = 0; how < 5; ++how) {
        fresh();
        const size_t was = g_internal;
        if (how == 0) P.taken = true;
        if (how == 1) P.none = true;
        if (how == 2) g_noTask = true;
        if (how == 3) g_internal = 50 * 1024;
        if (how == 4) g_noPsram = true;
        o = over_of(g_refOver.x);
        o.f.resize(50);
        send(o.f);
        run(2400);
        if (how == 3) g_internal = was;
        CHECK(first_sound() < 0 && !s_t.n.frames, "no voice (%d)", how);
        CHECK(s_t.no_port + s_t.no_ram >= (how < 4) && s_t.no_port + s_t.no_ram <= 2, "said so (%d): %u %u", how, s_t.no_port, s_t.no_ram);
        P.taken = P.none = g_noTask = g_noPsram = false;
        run(2100);
        given_back("no way to play", 1);
        o = over_of(speech(20, 4));
        send(o.f);
        run(1250);
        CHECK(s_t.n.frames == 20, "the next one (%d): frames %u", how, s_t.n.frames);
        given_back("the next one");
    }
    /* ... and 30 days after one that could not, with none between: what has passed stays passed (ms_time.h) */
    fresh();
    P.none = true;
    o = over_of(speech(20, 4));
    send(o.f);
    run(1100);
    CHECK(first_sound() < 0 && s_t.no_ram, "no room for the port's buffers");
    P.none = false;
    g_us += 30ll * 86400 * 1000000;
    o = over_of(speech(20, 4));
    send(o.f);
    run(1250);
    CHECK(s_t.n.frames == 20, "30 days after one that could not play: frames %u", s_t.n.frames);
    given_back("30 days after");
}

/* ------------------------------------------------------------ the apps' voices */
static const std::vector<uint8_t> &packet(int k)
{
    static std::vector<std::vector<uint8_t>> p;
    if (p.empty())
        for (const char *t : k_opusVoice) {
            size_t n = 0;
            p.emplace_back(400);
            CHECK(!mbedtls_base64_decode(p.back().data(), 400, &n, (const unsigned char *)t, strlen(t)) && n > 10 && n <= PVC_BYTES, "a packet of %zu", n);
            p.back().resize(n);
        }
    return p[(size_t)k];
}
/* n frames of the app's talker, from its frame `from` on. */
static Over opus_over(int from, int n, int in = 0, uint16_t seq = 0)
{
    Over o;
    o.over = piezo_voice_next(g_from);
    o.us = g_us + in * 1000;
    for (int k = 0; k < n; ++k) {
        Post p = {};
        p.f.codec = TALK_CODEC_OPUS;
        p.f.seq = (uint16_t)(seq + k);
        p.d = packet(from + k);
        p.f.ndata = (int)p.d.size();
        p.f.flags = k == n - 1 ? TALK_F_END : 0;
        p.ends = k == n - 1;
        p.us = o.us + (int64_t)k * TALK_FRAME_MS * 1000;
        p.over = o.over;
        o.f.push_back(p);
    }
    return o;
}
/* Those frames, read by the decoder alone. */
static std::vector<double> opus_read_all(int from, int n)
{
    std::vector<uint8_t> mem(opus_dec_size());
    std::vector<double> y;
    opus_dec_start(mem.data());
    for (int k = 0; k < n; ++k) {
        int16_t pcm[PVC_FRAME];
        const auto &p = packet(from + k);
        const int got = opus_dec_run(mem.data(), p.data(), (int)p.size(), pcm, PVC_FRAME, false);
        CHECK(got == PVC_FRAME, "frame %d: %d samples", k, got);
        for (int16_t v : pcm) y.push_back(v / 32768.0);
    }
    return y;
}

/* A decoder that only counts: [0] told that an over begins, [1] asked for a frame since. */
static int counts(void *arg, const uint8_t *, int, int16_t *pcm, bool)
{
    int *n = (int *)arg;
    if (!pcm) {
        ++n[0];
        n[1] = 0;
        return 0;
    }
    ++n[1];
    for (int i = 0; i < PVC_FRAME; ++i) pcm[i] = (int16_t)(i % 16 * 500 - 4000);
    return PVC_FRAME;
}

static void t_opus(void)
{
    /* it hears of every over of an app's as it begins, before anything of that one is read */
    {
        static pvc_t v;
        static const pvc_set_t set = PVC_SET;
        static uint32_t bits[PVC_WORDS];
        int n[2] = { 0, 0 }, begun = 0;
        bool pin = false;
        uint32_t now = 0;
        pvc_init(&v, &set, counts, n);
        for (int over = 1; over < 8; ++over) {
            const bool app = over % 3 != 0;                                   /* (a Recon's in between) */
            Over o = app ? opus_over(over, 12) : over_of(speech(12, over));
            begun += app;
            for (int k = 0; k < 12; ++k) {
                pvc_frame_t p;
                o.f[(size_t)k].f.data = o.f[(size_t)k].d.data();
                CHECK(pvc_frame(&p, &o.f[(size_t)k].f, (uint8_t)over), "over %d frame %d", over, k);
                int waits = 0;
                while (!pvc_put(&v, &p, now) && ++waits < 200) pvc_run(&v, PVC_FREE, now, &pin, bits), now += 4;
                CHECK(waits < 200 && n[0] == begun && (k || !app || !n[1]), "over %d frame %d: told of %d, %d read, waited %d", over, k, n[0], n[1], waits);
                for (int i = 0; i < 10; ++i) pvc_run(&v, PVC_FREE, now, &pin, bits), now += 4;
            }
        }
        CHECK(begun == 5 && v.n.frames > 70, "%d overs, %u frames", begun, v.n.frames);
    }
    /* the decoder: what the app coded (the talker's 16 kHz, down to what the packets have of it) comes out again */
    static int16_t said[100 * PVC_FRAME];
    talker(said, 100 * PVC_FRAME);
    double best[2] = { 0, 0 };
    for (int kind = 0; kind < 2; ++kind) {
        const auto y = opus_read_all(100 * kind, 100);
        for (int lag = 0; lag < 320; ++lag) {
            double ab = 0, aa = 1e-9, bb = 1e-9;
            for (int i = 0; i + lag < (int)y.size(); ++i) ab += said[i] * y[(size_t)(i + lag)], aa += (double)said[i] * said[i], bb += y[(size_t)(i + lag)] * y[(size_t)(i + lag)];
            best[kind] = std::max(best[kind], ab / sqrt(aa * bb));
        }
        CHECK(best[kind] > 0.9, "what was said and what is read: %.3f alike", best[kind]);
    }
    static std::vector<float> ref[2];
    for (int kind = 0; kind < 2; ++kind) {
        /* an over as it came */
        fresh();
        Over o = opus_over(100 * kind, 100);
        send(o.f);
        run(4450);
        ref[kind] = g_heard;
        const int a = first_sound();
        CHECK(a > (int)at_ms(130) && a < (int)at_ms(200), "the first sound %.0f ms after the first frame", a / 48.0);
        CHECK(s_t.n.frames == 100 && s_t.opus == 100 && !s_t.n.bad && !s_t.n.bridged && !s_t.n.dry && !s_t.n.skipped, "frames %u (%u by Opus) bad %u bridged %u dry %u skipped %u",
              s_t.n.frames, s_t.opus, s_t.n.bad, s_t.n.bridged, s_t.n.dry, s_t.n.skipped);
        given_back("an app's over");
        const auto want = wave_of(opus_read_all(100 * kind, 100), 16000, (int)at_ms(1000) - a, (int)at_ms(1500));
        double how = 0;
        find_in(want, 2400, g_heard, (int)at_ms(960), (int)at_ms(1040), (int)at_ms(1500), &how);    /* (it begins softly: a is not its first sample) */
        CHECK(how > 0.98, "the pin's wave against the one worked out: %.3f alike", how);
        const double loud = spl(rms(sound((size_t)a, (size_t)last_sound()))) - 14;
        CHECK(loud > 30 && loud < 50, "%.1f dB at 50 cm", loud);
        printf("the app's, %s: %.3f read as said, %.3f alike on the pin, %.1f dB at 50 cm\n", kind ? "24 kbit/s" : "20 kbit/s", best[kind], how, loud);

        /* the same once more, right behind another: the decoder has forgotten that one */
        fresh();
        Over b = opus_over(100 * (1 - kind) + 37, 30), c = opus_over(100 * kind, 60, 30 * 40 + 200);
        send(b.f);
        send(c.f);
        run(4400);
        CHECK(s_t.n.frames == 90 && s_t.voices <= 2 && s_t.opus == 90, "one behind another: frames %u, voices %u", s_t.n.frames, s_t.voices);
        const int second = find_in(ref[kind], a + (int)at_ms(800), g_heard, 30 * 1920 + (int)at_ms(800 + 200), 30 * 1920 + (int)at_ms(800 + 600), (int)at_ms(700), &how);
        CHECK(how > 0.995, "the second as it is by itself: %.4f alike (%.1f ms)", how, second / 48.0);
        given_back("an app's over behind another");

        /* lost ones: one alone is in the packet after it; of two, the first is made up */
        std::mt19937 r(5);
        for (int round = 0; round < 3; ++round) {
            fresh();
            o = opus_over(100 * kind, 100);
            std::vector<Post> f;
            std::vector<bool> gone(100);
            uint32_t lost = 0, holes = 0;
            for (size_t k = 0; k < 100; ++k) {
                if (round == 0) gone[k] = k > 3 && k < 99 && k % 4 == 2;
                if (round == 1) gone[k] = k > 3 && k < 99 && r() % 100 < 12;
                if (round == 2) gone[k] = k > 3 && k < 98 && k % 12 >= 10;
                lost += gone[k], holes += gone[k] && !gone[k - 1];
                if (!gone[k]) f.push_back(o.f[k]);
            }
            send(f);
            run(4400);
            CHECK(s_t.n.frames == 100 - lost && s_t.n.bridged == lost && !s_t.n.held && !s_t.n.dry && !s_t.n.bad && s_t.opus == 100,
                  "%u lost in %u holes: frames %u bridged %u held %u dry %u bad %u, %u by Opus", lost, holes, s_t.n.frames, s_t.n.bridged, s_t.n.held, s_t.n.dry, s_t.n.bad, s_t.opus);
            double sum = 0, whole = 0;
            int n = 0, m = 0;
            for (size_t k = 2; k < 99; ++k) {
                const int at = a + (int)k * (int)at_ms(40);
                double own = 0;
                for (int i = 0; i < (int)at_ms(30); ++i) own += pow(pin_at(ref[kind], at + i), 2) / at_ms(30);
                if (own < 0.01) continue;
                if (gone[k] && !gone[k + 1]) sum += alike(g_heard, at, ref[kind], at, at_ms(36)), ++n;
                if (!gone[k] && !gone[k - 1]) whole += alike(g_heard, at, ref[kind], at, at_ms(36)), ++m;
            }
            CHECK(n && sum / n > (round < 2 ? 0.7 : 0.2) && whole / m > 0.85, "round %d: a lost one as it was %.2f (of %d), the others %.2f", round, sum / n, n, whole / m);
            if (round < 2) printf("  %u of 100 lost: those %.2f as they were, the rest %.2f\n", lost, sum / n, whole / m);
            given_back("an app's frames lost");
        }
    }
    /* its end by itself, as a board says it for an app that let go: in the other codec, no sound in it */
    fresh();
    Over o = opus_over(0, 40);
    o.f[39].f.codec = TALK_CODEC_ADPCM;
    o.f[39].f.ndata = 0;
    o.f[39].ends = false;
    send(o.f);
    run(1900);
    CHECK(s_t.n.frames == 39 && !s_t.n.bad && !s_t.n.bridged, "an end by itself: frames %u bad %u bridged %u", s_t.n.frames, s_t.n.bad, s_t.n.bridged);
    given_back("an end by itself", 1);
    /* either kind after the other; one of the other kind in the middle of an over is none of it */
    fresh();
    Over a = over_of(speech(40, 5)), b = opus_over(0, 40, 40 * 40 + 60), c = over_of(speech(40, 6), 80 * 40 + 120);
    a.f[20] = opus_over(120, 1, 20 * 40).f[0];
    a.f[20].over = a.over, a.f[20].f.seq = 20, a.f[20].f.flags = 0, a.f[20].ends = false;
    b.f[20] = over_of(speech(1, 2), 60 * 40 + 60).f[0];
    b.f[20].over = b.over, b.f[20].f.seq = 20, b.f[20].f.flags = 0, b.f[20].ends = false;
    send(a.f);
    send(b.f);
    send(c.f);
    run(5400);
    CHECK(s_t.n.frames + s_t.n.skipped == 118 && s_t.n.bad == 2 && s_t.n.bridged == 2, "one kind after the other: frames %u skipped %u bad %u bridged %u", s_t.n.frames, s_t.n.skipped,
          s_t.n.bad, s_t.n.bridged);
    given_back("one kind after the other");
    /* broken ones: what can be read is, nothing else happens */
    std::mt19937 r(77);
    for (int round = 0; round < 6; ++round) {
        fresh();
        o = opus_over(round % 2 * 100, 100);
        for (Post &p : o.f) {
            if (r() % 3) continue;
            if (r() % 2) p.d.resize(1 + r() % 160);
            for (uint8_t &v : p.d) if (round > 3 || r() % 20 == 0) v = (uint8_t)r();
            p.f.ndata = (int)p.d.size();
        }
        send(o.f);
        run(4600);
        CHECK(s_t.n.frames + s_t.n.bad + s_t.n.skipped + s_t.n.cut == 100 && s_t.n.frames > 60, "broken ones: frames %u bad %u skipped %u", s_t.n.frames, s_t.n.bad, s_t.n.skipped);
        given_back("broken ones", 400);
    }
    /* no memory for the decoder: no voice; a Recon's is still said */
    fresh();
    g_never = opus_dec_size();
    o = opus_over(0, 30);
    send(o.f);
    run(1700);
    CHECK(first_sound() < 0 && !s_t.n.frames && s_t.n.bad == 30, "no memory for it: frames %u bad %u", s_t.n.frames, s_t.n.bad);
    given_back("no memory for the decoder", 1);
    a = over_of(speech(20, 4));
    send(a.f);
    run(1250);
    CHECK(s_t.n.frames == 20, "a Recon's after it: frames %u", s_t.n.frames);
    given_back("a Recon's after it");
    /* ... had in the middle of an over: from there on it is said */
    fresh();
    o = opus_over(100, 60);
    send(o.f);
    run(1000);
    CHECK(!s_t.n.frames && s_b, "still none: frames %u", s_t.n.frames);
    g_never = 0;
    run(1800);
    CHECK(s_t.n.frames > 32 && s_t.n.frames < 40 && s_t.n.frames + s_t.n.bad == 60, "memory in the middle of it: frames %u bad %u", s_t.n.frames, s_t.n.bad);
    given_back("memory in the middle of it", 1);

    /* any bytes at all: never past the samples asked for, never near the end of the scratch */
    std::vector<uint8_t> mem(opus_dec_size());
    int most = 0, ok = 0;
    for (int round = 0; round < 60; ++round) {
        std::fill(mem.begin(), mem.end(), 0xA5);
        opus_dec_start(mem.data());
        for (int k = 0; k < 1000; ++k) {
            std::vector<uint8_t> p(r() % 161);
            for (uint8_t &v : p) v = (uint8_t)r();
            if (p.size()) p[0] = (uint8_t)((r() % 32) << 3 | (r() % 2) << 2 | (r() % 2 ? 0 : r() % 4));
            std::vector<int16_t> out(PVC_FRAME);                              /* (the address checks watch its end) */
            const int got = opus_dec_run(mem.data(), p.empty() ? nullptr : p.data(), (int)p.size(), out.data(), PVC_FRAME, r() % 5 == 0);
            CHECK(got <= PVC_FRAME, "%d samples", got);
            ok += got > 0;
        }
        int used = OPUS_DEC_SCRATCH;
        while (used > 0 && mem[(size_t)(used - 1)] == 0xA5) --used;
        most = std::max(most, used);
    }
    CHECK(ok > 30000 && most > 4000 && most < OPUS_DEC_SCRATCH * 3 / 4, "random packets: %d read, %d bytes of scratch", ok, most);
    printf("60000 random packets: %d read, at most %d of %d bytes of scratch, %zu in all\n", ok, most, OPUS_DEC_SCRATCH, opus_dec_size());
}

static std::string say_to(const char *line)
{
    Serial.s.clear();
    const std::string s = line;
    const size_t sp = s.find(' ');
    CHECK(piezo_voice_console(String(s.substr(0, sp)), String(sp == std::string::npos ? "" : s.substr(sp + 1))), "%s: not taken", line);
    return Serial.s;
}

static void t_bench(void)
{
    fresh();
    CHECK(!piezo_voice_console(String("talk"), String("")), "talk is not its own");
    std::string a = say_to("voice");
    CHECK(a.compare(0, 7, "VOICE {") == 0 && a.back() == '\n' && std::count(a.begin(), a.end(), '{') == std::count(a.begin(), a.end(), '}') &&
          a.find("\"state\":\"idle\"") != std::string::npos, "%s", a.c_str());
    CHECK(a.size() < 900, "its line is %zu long", a.size());
    say_to("voice test 12");
    run(1000);
    a = say_to("voice");
    CHECK(a.find("\"state\":\"plays\"") != std::string::npos, "%s", a.c_str());
    run(2000);
    CHECK(s_t.n.frames > 45 && s_t.n.frames < 58 && s_t.n.bridged > 1, "the test's talker: frames %u bridged %u", s_t.n.frames, s_t.n.bridged);
    const int f0 = first_sound(), l0 = last_sound();
    const double loud = spl(rms(sound((size_t)f0, (size_t)l0))) - 14;
    CHECK(loud > 32 && loud < 50, "the test's talker: %.1f dB at 50 cm", loud);
    given_back("the test's talker");
    /* a tone: there, as high as asked, and the rest far under it */
    for (int hz : { 1000, 2000, 3000 }) {
        fresh();
        char t[40];
        snprintf(t, sizeof t, "voice tone %d 600", hz);
        say_to(t);
        run(1000);
        const int f = first_sound() + (int)at_ms(100), n = (int)at_ms(300);
        double re = 0, im = 0, all = 0, in = 0;
        for (int i = 0; i < n; ++i) {
            const double v = pin_at(g_heard, f + i), w = 2 * M_PI * hz * i / 48000;
            re += v * cos(w), im += v * sin(w), all += v * v;
        }
        in = 2 * (re * re + im * im) / n;
        CHECK(in / all > 0.9 && in / n > 0.2, "a tone of %d Hz: %.2f of what is there, its power %.2f", hz, in / all, in / n);
        given_back("a tone");
    }
    a = say_to("voice time");
    CHECK(a.compare(0, 12, "VOICE TIME {") == 0, "%s", a.c_str());
    if (s_say) s_say->left = 0;
    a = say_to("voice set warm 2.6");
    CHECK(a.find("\"warm\":2.6") != std::string::npos, "warm setting: %s", a.c_str());
    CHECK(say_to("voice set warm 7").compare(0, 3, "ERR") == 0 && s_set.warm == 2.6f, "warm range");
    say_to("voice set warm 0");
    a = say_to("voice set drive 12");
    CHECK(s_set.drive == 12 && a.compare(0, 7, "VOICE {") == 0, "set: %s", a.c_str());
    CHECK(say_to("voice set drive 99").compare(0, 3, "ERR") == 0 && s_set.drive == 12, "too much of it");
    CHECK(say_to("voice set what 1").compare(0, 3, "ERR") == 0, "nothing of that name");
    CHECK(say_to("voice sing").compare(0, 3, "ERR") == 0, "no such word");
    CHECK(say_to("voice in !!").compare(0, 3, "ERR") == 0 && say_to("voice in AAAA").compare(0, 3, "ERR") == 0 && say_to("voice in").compare(0, 3, "ERR") == 0, "no frame");
    /* set while it plays: 14 dB less, and less it is */
    fresh();
    s_set.drive = 16;
    Over o = over_of(g_refOver.x);
    send(o.f);
    run(2000);
    say_to("voice set drive 2");
    run(2300);
    const double before = rms(sound(at_ms(1000), at_ms(1900))), after = rms(sound(at_ms(2200), at_ms(3900)));
    CHECK(after < 0.55 * before && after > 0.1 * before, "14 dB less drive: %.3f to %.3f", before, after);
    say_to("voice set drive 16");
    given_back("set while it plays");
    /* frames from a computer, as they go over the air */
    fresh();
    o = over_of(g_refOver.x);
    static const char k64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t k = 0; k < 30; ++k) {
        uint8_t body[TALK_BODY_MAX];
        talk_frame_t f = o.f[k].f;
        f.data = o.f[k].d.data();
        f.sess = 77;
        f.flags = k == 29 ? TALK_F_END : 0;
        const int n = talk_frame_build(&f, body, sizeof body);
        std::string b = "voice in ";
        for (int i = 0; i < n; i += 3) {
            const uint32_t v = (uint32_t)body[i] << 16 | (uint32_t)(i + 1 < n ? body[i + 1] : 0) << 8 | (i + 2 < n ? body[i + 2] : 0);
            b += k64[v >> 18], b += k64[v >> 12 & 63], b += i + 1 < n ? k64[v >> 6 & 63] : '=', b += i + 2 < n ? k64[v & 63] : '=';
        }
        CHECK(say_to(b.c_str()).empty(), "frame %zu: %s", k, Serial.s.c_str());
        run(40);
    }
    run(400);
    CHECK(s_t.n.frames == 30, "from a computer: frames %u", s_t.n.frames);
    given_back("from a computer");
    say_to("voice test");
    run(300);
    say_to("voice stop");
    run(100);
    given_back("stopped", 1);
    say_to("voice clear");
    CHECK(!s_t.voices && !s_t.n.frames, "cleared");
}

/* ------------------------------------------------------------ the voice up */
/* A vowel of the test's own at 16 kHz, its pitch hz, 0.09 RMS, n samples from its i-th on: every harmonic to 3.2 kHz. */
static void vowel(float *x, int i, int n, double hz)
{
    double e = 0;
    for (int h = 1; h * hz < 3200; ++h) e += pow(1 / (1 + fabs(h * hz - 700) / 400), 2) / 2;
    for (int k = 0; k < n; ++k) {
        double v = 0;
        for (int h = 1; h * hz < 3200; ++h) v += sin(2 * M_PI * h * hz * (i + k) / 16000 + h * h) / (1 + fabs(h * hz - 700) / 400);
        x[k] = (float)(v * 0.09 / sqrt(e));
    }
}
/* Its pitch there, by what a period later is most like it (48 kHz), between 70 and 400 Hz; how like, to *how. */
static double pitch_of(const std::vector<float> &w, size_t at, double *how)
{
    const int n = 3000;
    std::vector<double> q(700);
    int best = 120;
    for (int l = 119; l < 690; ++l) {
        double ab = 0, aa = 1e-12, bb = 1e-12;
        for (int i = 0; i < n; ++i) {
            const double a = w[at + (size_t)i], b = w[at + (size_t)(i + l)];
            ab += a * b, aa += a * a, bb += b * b;
        }
        q[(size_t)l] = ab / sqrt(aa * bb);
        if (q[(size_t)l] > q[(size_t)best] + 0.02) best = l;                   /* (the first of those that are as good) */
    }
    while (q[(size_t)best + 1] > q[(size_t)best]) ++best;
    *how = q[(size_t)best];
    return 48000.0 / best;
}
static std::vector<float> through(pvc_path_t *p, double hz, int blocks, int from = 0)        /* a vowel of so many blocks */
{
    std::vector<float> w((size_t)(blocks * PVC_OUT));
    for (int b = 0; b < blocks; ++b) {
        float x[PVC_IN];
        vowel(x, from + b * PVC_IN, PVC_IN, hz);
        pvc_path_wave(p, x, &w[(size_t)(b * PVC_OUT)]);
    }
    return w;
}

static void t_up(void)
{
    const pvc_set_t plain = { 0, 0, 0, 0 };         /* nothing but the voice up */
    const int ahead = PVC_LIFT_AHEAD / PVC_IN;   /* blocks */
    static pvc_path_t p, q;
    {
        pvc_path_init(&p, &plain);
        auto response = [](const pvc_path_t &path, double hz) {
            double re = 0, im = 0;
            for (int i = 0; i < 3 * PVC_TAPS; ++i) {
                const double phase = 2 * M_PI * hz * i / PVC_HZ;
                re += path.fir[i % 3][i / 3] * cos(phase);
                im += path.fir[i % 3][i / 3] * sin(phase);
            }
            return hypot(re, im) / 3;
        };
        pvc_set_t warm = plain;
        warm.warm = 3;
        pvc_path_set(&p, &warm);
        CHECK(fabs(response(p, 1500) - pow(10., 3. / 20)) < .03 && fabs(response(p, 6000) - 1) < .02, "warm shelf");
        pvc_path_init(&q, &warm);
        CHECK(!memcmp(p.fir, q.fir, sizeof p.fir), "warm on start and while playing");
        pvc_path_set(&p, &plain);
        CHECK(fabs(response(p, 1500) - 1) < .01, "back to flat");
    }
    double how;
    /* a low voice goes up by all of it, a high one stays; each period like the last one, the places where it went back
     * among them */
    for (const auto &c : { std::pair<double, double>{ 90, 1.25 }, { 120, 1.25 }, { 136, 1.25 }, { 148, 1 }, { 167.5, 1 }, { 190, 1 }, { 240, 1 }, { 310, 1 } }) {
        pvc_set_t s = plain;
        s.up = 25;
        pvc_path_init(&p, &s);
        const auto w = through(&p, c.first, 500);
        double least = 2, most = 0, low = 1e9;
        for (size_t at = 250 * PVC_OUT; at + 5000 < w.size(); at += 1500) {
            const double hz = pitch_of(w, at, &how);
            least = std::min(least, how), most = std::max(most, hz), low = std::min(low, hz);
        }
        const double to = c.first * c.second;
        CHECK(low > 0.985 * to && most < 1.015 * to && least > 0.9, "a voice of %.0f Hz: %.1f to %.1f Hz for %.1f, %.2f alike from one period to the next", c.first,
              low, most, to, least);
        CHECK((p.lift.backs > 10) == (c.second > 1), "%.0f Hz: it went back %u times in 2 s", c.first, p.lift.backs);
        CHECK(fabs(p.lift.pitch - c.first) < 0.02 * c.first, "its pitch: %.1f for %.1f", p.lift.pitch, c.first);
    }
    /* which one it is, is known before anything of it is said: the first pitch heard is the one it is to have */
    for (double hz : { 92.0, 115.0, 128.0, 180.0 }) {
        pvc_set_t s = plain;
        s.up = 25;
        pvc_path_init(&p, &s);
        const auto w = through(&p, hz, 120);
        const double first = pitch_of(w, (size_t)((ahead + 8) * PVC_OUT), &how), to = hz < 140 ? 1.25 * hz : hz;
        CHECK(fabs(first - to) < 0.03 * to, "the first of a voice of %.0f Hz: %.1f Hz for %.1f", hz, first, to);
    }
    /* a man who begins high and comes down; a woman who ends low: what most of it was */
    {
        pvc_set_t s = plain;
        s.up = 25;
        pvc_path_init(&p, &s);
        std::vector<float> x(PVC_IN);
        double ph = 0;
        auto say = [&](double from, double to, int blocks) {
            for (int b = 0; b < blocks; ++b) {
                const double hz = from + (to - from) * b / blocks;
                for (float &v : x) {
                    ph += hz / 16000;
                    double a = 0;
                    for (int h = 1; h < 12; ++h) a += sin(2 * M_PI * h * ph + h * h) / (1 + fabs(h * hz - 700) / 400);
                    v = (float)(0.06 * a);
                }
                float out[PVC_OUT];
                pvc_path_wave(&p, x.data(), out);
            }
        };
        say(190, 160, 80);
        CHECK(!p.lift.low, "he begins at 190 Hz: not low yet (%.0f)", p.lift.pitch);
        say(130, 105, 100);
        CHECK(p.lift.low, "and goes on at 130 to 105: low (a third under %.0f)", p.lift.deep);
        pvc_path_over(&p, PVC_VOICE_HIGH);
        say(230, 170, 300);
        say(135, 120, 40);
        CHECK(!p.lift.low, "she ends at 120 Hz after 1.2 s at 230 to 170: high (%.0f, a third under %.0f)", p.lift.pitch, p.lift.deep);
    }
    /* left as it is, it is so sample for sample, the look ahead and 73 samples later; `up` 0 does not even do that */
    {
        pvc_set_t s = plain;
        pvc_path_init(&q, &s);
        const auto w0 = through(&q, 220, 400);
        s.up = 25;
        pvc_path_init(&p, &s);
        const auto w1 = through(&p, 220, 400);
        double off = 0;
        const size_t late = 3 * (PVC_LIFT_AHEAD + 73);
        for (size_t i = 20000; i + late < w0.size(); ++i) off = std::max(off, fabs((double)w1[i + late] - w0[i]));
        CHECK(off < 1e-4, "a high voice is changed by %.5f", off);
    }
    /* as long as it was: a vowel that stops, and one 80 ms after it */
    {
        pvc_set_t s = plain;
        s.up = 25;
        pvc_path_init(&p, &s);
        through(&p, 110, 250);
        std::vector<float> w;
        for (int part = 0; part < 4; ++part) {
            const auto a = part == 1 ? std::vector<float>() : through(&p, 110, 50, 250 * PVC_IN);
            w.insert(w.end(), a.begin(), a.end());
            if (part != 1) continue;
            for (int b = 0; b < 20; ++b) {
                const float still[PVC_IN] = {};
                float out[PVC_OUT];
                pvc_path_wave(&p, still, out);
                w.insert(w.end(), out, out + PVC_OUT);
            }
        }
        int off = -1, on = -1;
        for (int i = (50 + ahead) * PVC_OUT; i < (100 + ahead) * PVC_OUT; i += 48) {
            double e = 0;
            for (int k = 0; k < 480; ++k) e += pow(w[(size_t)(i + k)], 2) / 480;
            if (e < 1e-4 && off < 0) off = i;
            if (e > 1e-4 && off >= 0 && on < 0) on = i;
        }
        off -= ahead * PVC_OUT, on -= ahead * PVC_OUT;
        CHECK(off >= 50 * PVC_OUT && off < 50 * PVC_OUT + (int)at_ms(26) && on > 70 * PVC_OUT - 480 && on < 70 * PVC_OUT + (int)at_ms(26),
              "a vowel ends %.1f ms late, the next one begins %.1f ms late", off / 48.0 - 200, on / 48.0 - 280);
    }
    /* the next over: whose voice it is may be told; not told, whoever spoke last speaks on, and another one has his own
     * within a second */
    {
        pvc_set_t s = plain;
        s.up = 25;
        pvc_path_init(&p, &s);
        double hz = 0;
        through(&p, 115, 400);
        pvc_path_over(&p, 0);
        hz = pitch_of(through(&p, 115, 100), (size_t)((ahead + 6) * PVC_OUT), &how);
        CHECK(fabs(hz - 1.25 * 115) < 2.5, "the same talker again: %.1f Hz", hz);
        pvc_path_over(&p, 0);
        hz = pitch_of(through(&p, 230, 300), 250 * PVC_OUT - 8000, &how);
        CHECK(fabs(hz - 230) < 3, "another one, a second after: %.1f Hz", hz);
        pvc_path_over(&p, 0);
        hz = pitch_of(through(&p, 115, 300), 250 * PVC_OUT - 8000, &how);
        CHECK(fabs(hz - 1.25 * 115) < 2.5, "and back: %.1f Hz", hz);
        for (int told : { PVC_VOICE_HIGH, PVC_VOICE_LOW }) {
            pvc_path_over(&p, told);
            CHECK(p.lift.rate == (told == PVC_VOICE_LOW ? 1.25f : 1.0f), "told %d: %.2f from its first sample on", told, p.lift.rate);
        }
    }
    /* a hiss and a silence have no pitch: nothing moves */
    {
        pvc_set_t s = plain;
        s.up = 25;
        pvc_path_init(&p, &s);
        std::mt19937 r(4);
        std::normal_distribution<double> nz;
        for (int b = 0; b < 2000; ++b) {
            float x[PVC_IN], out[PVC_OUT];
            for (float &v : x) v = b < 1000 ? (float)(0.06 * nz(r)) : 0;
            pvc_path_wave(&p, x, out);
        }
        CHECK(p.lift.rate == 1 && p.lift.n < 3, "a hiss: moved by %.2f, %u pitches", p.lift.rate, p.lift.n);
    }
    /* whatever comes, however it is set, it stays in what it keeps (the sanitizers see to that) and on the pin's scale */
    {
        pvc_set_t s = PVC_SET;
        pvc_path_init(&p, &s);
        std::mt19937 r(11);
        std::normal_distribution<double> nz;
        std::vector<float> past(PVC_BACK);
        for (float &v : past) v = (float)(0.1 * nz(r));
        double most = 0, hz = 100;
        uint32_t backs = 0;
        for (int b = 0; b < 60000; ++b) {
            float x[PVC_IN], out[PVC_OUT];
            if (r() % 40 == 0) hz = 60 + r() % 300;
            vowel(x, b * PVC_IN, b % 4 ? 0 : PVC_IN, hz);                       /* (one block of four: it is slow) */
            for (float &v : x) v = b % 4 == 0 ? v * (float)(r() % 20) : b % 400 < 40 ? 0 : (float)(0.1 * nz(r));
            switch (r() % 500) {
            case 0: s.up = (float)(r() % 61), s.net = (float)(r() % 2), s.drive = (float)(r() % 37) - 12, pvc_path_set(&p, &s); break;
            case 1: pvc_path_over(&p, (int)(r() % 3)); break;
            case 2: pvc_path_back(&p, past.data(), (int)(r() % (PVC_BACK + 1))); break;
            case 3: p.lift.low = r() % 2; break;
            }
            pvc_path_wave(&p, x, out);
            for (float v : out) most = std::isfinite(v) ? std::max(most, (double)fabsf(v)) : 99;
            backs = std::max(backs, p.lift.backs);
        }
        CHECK(most < 1.0001 && backs > 100, "anything at all: %.3f at the most, back %u times", most, backs);
    }
    /* in the player: an over with a notice in it, all of it said, all of it given back */
    fresh();
    s_set.up = 25;
    Over o = over_of(g_refOver.x);
    send(o.f);
    over_it({ { 1300, 1360 } }, true, 1900);
    over_it({ { 350, 650 } }, true, 3000);
    CHECK(s_t.n.notices == 2 && !s_t.n.cut && !s_t.n.bridged && !s_t.n.dry && s_t.n.frames + s_t.n.skipped == 100, "up, and two notices: %u, frames %u skipped %u cut %u",
          s_t.n.notices, s_t.n.frames, s_t.n.skipped, s_t.n.cut);
    given_back("up, and two notices", 1000);
    s_set.up = 0;
}

/* A talker of one pitch, as TALK's microphone has him: vowels of 400 ms, 100 between them. */
static std::vector<double> hums(double hz, int frames)
{
    std::vector<double> x((size_t)(frames * TALK_FRAME_N));
    for (size_t i = 0; i < x.size(); ++i) {
        const double in = (double)(i % 4000) / 4000, e = in < 0.8 ? std::min(1.0, std::min(in, 0.8 - in) * 50) : 0;
        for (int h = 1; h * hz < 3400; ++h) x[i] += 0.045 * e * sin(2 * M_PI * h * hz * (double)i / TALK_RATE + h * h) / (1 + fabs(h * hz - 700) / 400);
    }
    return x;
}

/* Who talks low is known again by his board, from the first word of his next over on. */
static void t_who(void)
{
    fresh();
    s_set.up = 25;
    uint8_t ids[12][3];
    for (int i = 0; i < 12; ++i) ids[i][0] = 0xA0, ids[i][1] = 1, ids[i][2] = (uint8_t)(10 + i);
    /* an over from ids[who] at hz; how it begins (as its first frame is taken) and how it is at its end */
    float begins = 0, ends = 0;
    auto from = [&](int who, double hz, int frames = 30) {
        g_from = who < 0 ? nullptr : ids[who];
        Over o = over_of(hums(hz, frames));
        g_from = nullptr;
        send(o.f);
        begins = ends = 0;
        for (int ms = 0; ms < frames * 40 + 500; ++ms) {
            ms_step();
            if (!s_b || !g_alive || LOAD(s_b->over) < 0) continue;
            if (!begins) begins = s_b->v.path.lift.rate;
            ends = s_b->v.path.lift.rate;
        }
        given_back("an over of one of them");
    };
    from(0, 112);
    CHECK(begins == 1 && ends == 1.25f, "a low voice never heard before: it begins at %.2f and ends at %.2f", begins, ends);
    from(1, 210);
    CHECK(begins == 1 && ends == 1, "a high one: %.2f, %.2f", begins, ends);
    from(0, 112);
    CHECK(begins == 1.25f && ends == 1.25f, "the low one again: %.2f, %.2f", begins, ends);
    from(1, 210);
    CHECK(begins == 1 && ends == 1, "the high one again: %.2f, %.2f", begins, ends);
    /* somebody else has the board now: his own within the over, and as it should be from the one after the next on */
    from(0, 220);
    CHECK(begins == 1.25f && ends == 1, "somebody else at that board: %.2f, %.2f", begins, ends);
    from(0, 220);
    from(0, 220);
    CHECK(begins == 1 && ends == 1, "known by now: %.2f, %.2f", begins, ends);
    /* nobody's (the bench's): as the last one, or not at all */
    from(-1, 112);
    CHECK(ends == 1.25f, "nobody's: %.2f", ends);
    /* too short to tell: what was known stays */
    from(1, 210, 3);
    from(1, 210);
    CHECK(begins == 1, "after a short one: %.2f", begins);
    /* eight are known; the one heard longest ago goes */
    for (int i = 2; i < 10; ++i) from(i, 112);
    from(3, 112);
    CHECK(begins == 1.25f, "one of the last eight: %.2f", begins);
    from(0, 112);
    CHECK(begins == 1, "one from before them: %.2f", begins);
    s_set.up = 0;
}

/* The net in the player. */
static void t_net(void)
{
    s_set = PVC_SET;  /* Exercise the complete shipping profile. */
    fresh();
    const auto x = speech(60, 21);
    Over o = over_of(x);
    send(o.f);
    run(3000);
    const int a = first_sound(), b = last_sound();
    /* (the 160 ms four frames take, the look ahead, the net's 28 ms) */
    CHECK(a > (int)at_ms(130) && a < (int)at_ms(340) && b > (int)at_ms(60 * 40 - 130 + 200) && s_t.n.frames == 60, "with the net: from %.0f to %.0f ms, frames %u", a / 48.0, b / 48.0, s_t.n.frames);
    const double loud = spl(rms(sound((size_t)a, (size_t)b))) - 14;
    CHECK(loud > 48 && loud < 60, "%.1f dB at 50 cm", loud);
    given_back("with the net");
    printf("with the net: first sound after %.0f ms, %.1f dB at 50 cm\n", a / 48.0, loud);
    /* its last word is said to its end: the over's last vowel, cut off by its end */
    fresh();
    std::vector<double> cut(x.begin(), x.begin() + 50 * TALK_FRAME_N);
    for (int i = 0; i < 3 * TALK_FRAME_N; ++i) cut[cut.size() - 1 - (size_t)i] = 0.12 * sin(2 * M_PI * 150 * i / TALK_RATE) + 0.08 * sin(2 * M_PI * 2400 * i / TALK_RATE);
    o = over_of(cut);
    send(o.f);
    run(2700);
    const double end = last_sound() / 48.0, due = 50 * 40 + 160 + 96 + 28 + 5;
    CHECK(end > due - 50 && end < due + 60, "its last sound at %.0f ms (about %.0f)", end, due);
    given_back("its last word");
    /* a notice: what was on its way, and what the net and the look ahead had of it, is said again */
    for (int at : { 900, 1370, 1800 }) {
        fresh();
        o = over_of(x);
        send(o.f);
        over_it({ { at, at + 80 } }, true, 3400);
        CHECK(s_t.n.notices == 1 && !s_t.n.cut && !s_t.n.bridged && s_t.n.frames + s_t.n.skipped == 60, "a notice at %d ms: %u, frames %u skipped %u cut %u", at,
              s_t.n.notices, s_t.n.frames, s_t.n.skipped, s_t.n.cut);
        given_back("a notice with the net", 600);
    }
    s_set.net = 0, s_set.up = 0, s_set.drive = 16;
}

/* ------------------------------------------------------------ the beeper measured */
static void t_sweep(void)
{
    fresh();
    std::string a = say_to("voice sweep 1000 8000 13");
    CHECK(a == "OK voice sweep: 13 pitches, 1000 to 8000 Hz\n" && M.on && M.tap, "%s", a.c_str());
    CHECK(say_to("voice sweep").compare(0, 3, "ERR") == 0, "a second one while it is on");
    Serial.s.clear();
    int ms = 0;
    for (; ms < 8000 && Serial.s.find("SWEEP {") == std::string::npos; ++ms) ms_step();
    a = Serial.s;
    CHECK(a.compare(0, 13, "SWEEP {\"hz\":[") == 0 && a.find("]}") != std::string::npos, "after %d ms: %s", ms, a.c_str());
    CHECK(!M.on && !M.tap && !M.hz, "the microphone %d, its reader %d, a note of %d Hz", M.on, M.tap != nullptr, M.hz);
    const char *hz = a.c_str() + 13, *db = strstr(a.c_str(), "\"db\":[") + 6;
    for (int i = 0; i < 13; ++i) {
        char *e;
        const double f = strtod(hz, &e);
        hz = e + 1;
        const double v = strtod(db, &e);
        db = e + 1;
        CHECK(fabs(f - 1000 * pow(8, i / 12.0)) < 1.1 && fabs(v - k_hears(f)) < 0.7, "%.0f Hz: %.1f dB for %.1f", f, v, k_hears(f));
    }
    mute(true);
    CHECK(say_to("voice sweep").compare(0, 3, "ERR") == 0 && !M.on, "with the BUZZER off");
    mute(false);
}

static void t_soak(void)
{
    for (uint32_t seed = 1; seed <= 12; ++seed) {
        std::mt19937 r(seed * 977);
        fresh();
        uint16_t seq = (uint16_t)r();
        int noteMs = 0, muteMs = 0, stuckMs = 0, portMs = 0;
        for (int round = 0; round < 8; ++round) {
            Over o = r() % 3 ? over_of(speech(2 + (int)(r() % 60), r()), (int)(r() % 200), seq) : opus_over((int)(r() % 140), 2 + (int)(r() % 59), (int)(r() % 200), seq);
            seq = (uint16_t)(seq + o.f.size() + r() % 3);
            std::vector<Post> f;
            const unsigned loss = r() % 40, shake = r() % 200;
            for (Post &p : o.f) {
                if (r() % 100 < loss) continue;
                p.us += (int64_t)(shake ? r() % shake : 0) * 1000;
                f.push_back(p);
                if (r() % 10 == 0) p.us += 30000, f.push_back(p);
            }
            if (r() % 2) f.push_back({ o.f.back().us + 500000, {}, o.over, {}, true }), f.back().f.ndata = -1;
            send(f);
            const int total = (int)o.f.size() * 40 + (int)(r() % 900);
            for (int ms = 0; ms < total; ++ms) {
                if (noteMs > 0 && !--noteMs) note(false), g_seq = g_toning = false;
                if (muteMs > 0 && !--muteMs) mute(false);
                if (stuckMs > 0 && !--stuckMs) g_stuck = false;
                if (portMs > 0 && !--portMs) P.taken = false;
                switch (r() % 3000) {
                case 0: case 1: case 2: note(true), g_seq = r() % 2, noteMs = 1 + (int)(r() % 300); break;
                case 3: mute(true), muteMs = 1 + (int)(r() % 900); break;
                case 4: g_stuck = true, stuckMs = 1 + (int)(r() % 80); break;
                case 5: piezo_voice_stop(); break;
                case 6: P.taken = true, portMs = 1 + (int)(r() % 900); break;
                case 7: g_fox = !g_fox; break;
                case 8: say_to("voice"); break;
                case 9: say_to(r() % 2 ? "voice set net 1" : "voice set net 0"); break;
                case 10: say_to(r() % 2 ? "voice set up 25" : "voice set up 0"); break;
                }
                ms_step();
            }
        }
        note(false), mute(false), g_seq = g_toning = g_stuck = g_fox = P.taken = false;
        run(4000);
        given_back("the soak", 1);
        CHECK(s_t.n.frames > 20, "seed %u: frames %u", seed, s_t.n.frames);
    }
}

int main(void)
{
    s_set.up = s_set.net = s_set.warm = 0;        /* (a voice moved up, or with the net in it, is another wave: t_up's, t_net's) */
    s_set.drive = 16;
    t_clean();
    t_order();
    t_lost();
    t_dry();
    t_edges();
    t_notice();
    t_muted();
    t_overs();
    t_trouble();
    t_opus();
    t_bench();
    t_up();
    t_who();
    t_net();
    t_sweep();
    t_soak();
    heap_caps_free(s_say);
    CHECK(g_mem.empty(), "%zu pieces of memory left", g_mem.size());
    if (g_alive) exit(1);                                                      /* (its thread would hold the end up) */
    printf("%d of %d checks passed\n", g_pass, g_pass + g_fail);
    return g_fail ? 1 : 0;
}
