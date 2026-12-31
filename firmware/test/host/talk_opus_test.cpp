/*
 * talk_opus_test - this Recon's own microphone over TALK as Opus: TALK whole (lib/recon_shell/src/talk.cpp, with
 * talk_core.c), its encoder's task (talk_opus.cpp) and Opus's encoder (lib/opus_enc) as the board has them. The task
 * takes turns with the test's loop and microphone; the clock, the memory, the radio and how long a packet takes are the
 * test's (test/host/opus_stub, talk_stub). What is on the air is read as the others read it, Opus by the Recon's own
 * decoder (lib/opus_dec), and held against what the TX chain made of the microphone.
 *
 *   an over    on the air as the apps' frames are, a packet each 40 ms, the first one soon after the press; nothing of
 *              the voice missing, from its first moment to its last, whatever its length; its END, and that again, alone
 *   in a conversation   the same, sealed, within a frame of the mesh's; a press right behind another: each over under
 *              its own key
 *   no encoder no PSRAM, no task, too little internal RAM: ADPCM, as soon as ever, all of it there; a voice still being
 *              said gives its memory back first: Opus
 *   slow       a packet late now and then, or all of them a little: the quick way, still Opus; stuck: the rest of the
 *              over as ADPCM, as an over of its own, nothing missing; twice running: ADPCM from then on, for five minutes
 *   switch     `talk codec adpcm`: as ever, no encoder made; kept in NVS
 *   bench      `talk codec time`: its numbers, nothing on the air; a press comes first
 *   the app    hears the microphone as before, between overs; echo: this board's own over out of its own beeper
 *   given back every byte after each of these but the one mutex; the radios' 44 KB never touched
 *   soak       minutes of all of it at random, with a loop that stalls
 */
#include <Arduino.h>
static inline bool isDigit(int c) { return c >= '0' && c <= '9'; }
#include "../../lib/recon_shell/src/talk.cpp"
#undef Serial

#include <condition_variable>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#include <esp_expression_with_stack.h>
#include <esp_timer.h>
#include <freertos/task.h>

#include "opus_dec.h"
#include "opus_enc.h"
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

typedef std::vector<int16_t> sound;

/* ------------------------------------------------------------ the board */
std::map<std::string, int> g_nvs;
static int64_t g_us = 100000000;
uint32_t millis(void) { return (uint32_t)(g_us / 1000); }
uint32_t micros(void) { return (uint32_t)g_us; }
int64_t esp_timer_get_time(void) { return g_us; }
static std::string g_out;                                         /* what the console said */
static bool g_host;                                               /* an app is here */
HostSerial Serial;
RbOut rb_out;
size_t RbOut::write(const uint8_t *b, size_t n) { g_out.append((const char *)b, n); return n; }
RbOut::operator bool() const { return g_host; }
bool rbmesh_buzzer_on(void) { return true; }
bool shell_booting(void) { return false; }
bool skl_running(void) { return false; }
void shell_beep(uint16_t, uint16_t) {}
int mbedtls_base64_decode(unsigned char *, size_t, size_t *, const unsigned char *, size_t) { return -1; }

/* memory: every piece counted, internal 96 KB free */
struct Piece { char *p; size_t n; bool internal; };
static std::vector<Piece> g_mem;
static size_t g_internal = 96 * 1024, g_least = 96 * 1024;
static bool g_noPsram;
static const char *g_stack;                                       /* the stack in PSRAM the task is on */
static void internal(long n)
{
    g_internal += (size_t)n;
    g_least = std::min(g_least, g_internal);
}
static void *take_mem(size_t n, uint32_t caps, bool clear)
{
    const bool in = caps & MALLOC_CAP_INTERNAL;
    if (!in && g_noPsram) return nullptr;
    char *p = (char *)malloc(n);
    memset(p, clear ? 0 : 0xA5, n);
    g_mem.push_back({ p, n, in });
    if (in) internal(-(long)n);
    return p;
}
void *heap_caps_malloc(size_t n, uint32_t caps) { return take_mem(n, caps, false); }
void *heap_caps_calloc(size_t c, size_t n, uint32_t caps) { return take_mem(c * n, caps, true); }
void heap_caps_free(void *p)
{
    if (!p) return;
    for (auto &m : g_mem)
        if (m.p == p) {
            CHECK(!(g_stack >= m.p && g_stack < m.p + m.n), "the task is on that stack");
            if (m.internal) internal((long)m.n);
            m = g_mem.back();
            g_mem.pop_back();
            free(p);
            return;
        }
    CHECK(false, "freed what was never taken");
}
size_t heap_caps_get_free_size(uint32_t caps) { return caps & MALLOC_CAP_INTERNAL ? g_internal : 6 * 1024 * 1024; }
static size_t psram(void)
{
    size_t n = 0;
    for (auto &m : g_mem) n += m.internal ? 0 : m.n;
    return n;
}
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return heap_caps_malloc(84, MALLOC_CAP_INTERNAL); }

/* the encoder's task: a thread that runs only while the test lets it */
static std::mutex g_m;
static std::condition_variable g_cv;
static bool g_its, g_alive, g_noTask;
static std::thread g_th;
static int64_t g_wake;                        /* it sleeps till then (us) */
static std::vector<int64_t> g_clears;         /* when what a task that went had is free again */
static int g_tasks;
static void give_turn(void)
{
    std::unique_lock<std::mutex> l(g_m);
    g_its = false;
    g_cv.notify_all();
    g_cv.wait(l, [] { return g_its; });
}
static void let_run(void)                     /* until it waits again, or is gone */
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
    g_clears.push_back(g_us + 3000);
}
int xTaskCreatePinnedToCore(void (*f)(void *), const char *, uint32_t stack, void *arg, unsigned prio, TaskHandle_t *, int core)
{
    if (g_noTask) return 0;
    CHECK(core == 0 && prio == 4 && stack == 3072 && !g_alive, "core %d, priority %u, %u bytes of stack, another one %d", core, prio, stack, g_alive);
    internal(-(long)(stack + 400));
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
    CHECK(!g_stack, "it goes while it is on the stack in PSRAM");
    std::unique_lock<std::mutex> l(g_m);
    g_alive = g_its = false;
    g_cv.notify_all();
}
static int g_busy;                            /* packets since it last let others run */
void vTaskDelay(TickType_t t) { g_wake = g_us + (int64_t)t * 1000, g_busy = 0, give_turn(); }
uint32_t uxTaskGetStackHighWaterMark(TaskHandle_t) { return g_stack ? 4321 : 1234; }
void esp_execute_shared_stack_function(SemaphoreHandle_t lock, void *stack, size_t n, shared_stack_function f)
{
    CHECK(lock && !((uintptr_t)stack & 15) && n == OPUS_ENC_STACK, "its stack: %zu bytes at %p", n, stack);
    memset(stack, 0xA5, n);                   /* (the sanitizer: all of it is its own) */
    g_stack = (const char *)stack;
    f();
    g_stack = nullptr;
}
/* the encoder itself, and the time it takes there (talk_opus.cpp is built with this one for its own) */
static int g_cost = 12000, g_quick = 11000;   /* us: a packet, one the quick way */
static int g_packets, g_quicks;
extern "C" int timed_opus_enc_run(void *mem, const int16_t *pcm, uint8_t *out, int complexity)
{
    CHECK(g_stack, "not on the large stack");
    CHECK(++g_busy < 2, "%d packets and no rest: the idle task's watchdog", g_busy);
    const int n = opus_enc_run(mem, pcm, out, complexity);
    ++(complexity ? g_packets : g_quicks);
    g_wake = g_us + (complexity ? g_cost : g_quick);
    give_turn();
    return n;
}

/* the microphone: a voice, round and round, read 16 ms at a time; what the chain makes of the reads that are an over's */
struct Over { uint8_t sess; bool wide; sound pcm; int64_t from; };
static std::vector<Over> g_overs;
static sound g_voice;                         /* 32 kHz */
static size_t g_at;
static bool g_mic;
static int64_t g_micNext;
void mic_set_tap(mic_tap_t) {}
void mic_want(int who, bool on)
{
    CHECK(who == MIC_BY_TALK, "asked for by %d", who);
    if (on && !g_mic) g_micNext = g_us + 216000;                  /* its first 200 ms are dropped (mic.cpp) */
    g_mic = on;
}
static void mic_read(void)
{
    int16_t b[512];
    for (auto &v : b) v = g_voice[g_at], g_at = (g_at + 1) % g_voice.size();
    const bool was = s_txActive;
    talk_mic_tap(b, 512, TALK_MIC_RATE);
    if (!was && s_txActive) g_overs.push_back({ s_txSessW, s_wideOn, sound(s_wideOn ? 256 : 0), g_us });   /* (Opus begins with a read of silence) */
    else if (was && s_txActive) g_overs.back().pcm.insert(g_overs.back().pcm.end(), s_tapOut, s_tapOut + (s_wideOn ? 256 : 128));
}

/* the radio: this board is AA0001, the mesh on channel 4, the C5 silent; what went out */
struct Frame { int64_t at; std::vector<uint8_t> b; int key; talk_frame_t f; uint8_t ck, to[3]; };
static std::vector<Frame> g_air;
static bool g_radioFull;
uint8_t rbmesh_channel(void) { return 4; }
RbMeshState rbmesh_state(void) { return RBM_UP; }
void meshSelfId(uint8_t out[3]) { out[0] = 0xAA, out[1] = 0, out[2] = 1; }
int8_t meshRxRssi() { return -60; }
uint32_t meshRxUs() { return 0; }
bool meshSealed() { return true; }
uint8_t meshSealVoice(const uint8_t *, uint8_t, uint8_t *) { return 0; }
enum { SEAL = 18 };                                               /* a conversation's own (chat_core.c) */
bool meshSendVoice(const uint8_t *body, uint8_t len)
{
    if (g_radioFull) return false;
    CHECK(len + 42 <= 250, "%d bytes sealed", len + 42);          /* the mesh's: its header, the node's id, the seal */
    Frame f = {};
    f.at = g_us, f.key = -1;
    const bool conv = body[0] == 0xEE;
    f.b.assign(body + (conv ? 2 : 0), body + len - (conv ? SEAL - 2 : 0));
    if (conv) f.key = body[1];
    g_air.push_back(f);
    Frame &g = g_air.back();
    const bool ok = conv ? talk_frame2_parse(g.b.data(), (int)g.b.size(), &g.f, &g.ck, g.to) : talk_frame_parse(g.b.data(), (int)g.b.size(), &g.f);
    CHECK(ok, "what went out is no frame");
    return true;
}
bool meshInjectFrame(const uint8_t *, uint8_t, int8_t, uint8_t) { return true; }
uint32_t meshInjSkipped() { return 0; }
void meshHoldRadio(uint32_t) {}
void meshVoiceAir(int, uint32_t *n, uint32_t *a, uint32_t *m) { *n = *a = *m = 0; }
void meshVoiceAirReset() {}
void shell_link_send(uint8_t, uint8_t, uint8_t, const uint8_t *, int) {}
void coscan_batt_quiet(void) {}

/* chat: a conversation's key is its id's first byte, its seal that and SEAL - 1 bytes more */
void chat_service(void) {}
bool chat_wants_air(void) { return false; }
int chat_voice_tx(uint8_t, const uint8_t *to, uint8_t *vk, uint16_t *ep) { memset(vk, to[0], 32), *ep = 1; return 1; }
int chat_voice_rx(const uint8_t *, const uint8_t *, int, uint8_t *, int) { return 0; }
extern "C" int chat_voice_seal(const uint8_t *vk, const uint8_t *, const uint8_t *plain, int n, uint16_t, const uint8_t *, uint8_t *out, int cap)
{
    if (n + SEAL > cap) return 0;
    memset(out, 0, (size_t)(n + SEAL));
    out[0] = 0xEE, out[1] = vk[0];
    memcpy(out + 2, plain, (size_t)n);
    return n + SEAL;
}

/* the app's link: the frames it was given */
struct Got { int kind, codec, sess, seq, n; };
static std::vector<Got> g_app, g_said;
bool rb_ble_ready(void) { return false; }
void rb_ble_stats(rb_ble_stats_t *s) { memset(s, 0, sizeof *s); }
size_t rb_ble_room(void) { return 0; }
bool rb_ble_packet(const uint8_t *, size_t) { return false; }
size_t rb_out_usb_room(void) { return g_host ? 8192 : 0; }
bool rb_out_usb_packet(const uint8_t *p, size_t n)
{
    const uint8_t *b = p + LINK_HEADER + 5;
    g_app.push_back({ p[3], b[0] & 15, b[1], b[2] | b[3] << 8, (int)(n - LINK_OVERHEAD - 5) });
    return true;
}

/* the beeper: a voice being said has some of internal RAM, and gives it back a while after it is told to stop */
static size_t g_beeper;
static int64_t g_beeperGone = -1;
static int g_beeperTakes = 8;                 /* ms */
static uint8_t g_beeperOver;
uint8_t piezo_voice_next(const uint8_t *) { return ++g_beeperOver; }
bool piezo_voice_busy(void) { return g_beeper != 0; }
int piezo_voice_over(void) { return g_beeper ? g_beeperOver : -1; }
void piezo_voice_frame(const talk_frame_t &f, uint8_t over) { g_said.push_back({ over, f.codec, f.sess, f.seq, f.ndata }); }
void piezo_voice_end(uint8_t) {}
void piezo_voice_stop(void) { if (g_beeper) g_beeperGone = g_us + g_beeperTakes * 1000; }
void piezo_voice_service(uint32_t)
{
    if (g_beeperGone < 0 || g_us < g_beeperGone) return;
    internal((long)g_beeper);
    g_beeper = 0, g_beeperGone = -1;
}
bool piezo_voice_console(const String &, const String &) { return false; }

/* ------------------------------------------------------------ the test's hands */
static int g_loop = 5;                        /* ms from one pass of the loop to the next */
static int64_t g_loopNext;
static int g_passes;
static void run(int ms)
{
    for (; ms > 0; --ms) {
        g_us += 1000;
        if (!g_clears.empty() && g_us >= g_clears[0]) internal(3072 + 400), g_clears.erase(g_clears.begin());
        if (g_mic && g_us >= g_micNext) mic_read(), g_micNext += 16000;
        if (g_us >= g_loopNext) talk_service(), ++g_passes, g_loopNext = g_us + g_loop * 1000;
        for (int k = 0; g_alive && g_us >= g_wake; ++k) {
            CHECK(k < 100, "it never waits");
            if (k == 100) exit(1);
            let_run();
        }
    }
}
static std::string cmd(const char *rest)
{
    g_out.clear();
    CHECK(talk_console(String("talk"), String(rest)), "talk %s", rest);
    return g_out;
}
static bool said(const char *what) { return g_out.find(what) != std::string::npos; }
static long number(const std::string &s, const char *name, int nth = 0)   /* "name":7 or "name":[7,8] */
{
    size_t at = s.find(std::string("\"") + name + "\":");
    if (at == std::string::npos) return -1;
    at += strlen(name) + 3;
    if (s[at] == '[') ++at;
    for (; nth; --nth) at = s.find(',', at) + 1;
    return atol(s.c_str() + at);
}

/* A press for so long, and all of it gone. When it was. */
static void press(bool on) { talk_ptt(TALK_BY_BUTTON, on); }
static int64_t talk(int ms, int after = 700)
{
    const int64_t t = g_us;
    press(true);
    run(ms);
    press(false);
    CHECK(talk_voice_air() && talk_holds_radio(), "an over on, and the mesh does not know");
    run(after);
    return t;
}
static size_t g_psram;                        /* TALK's own, always there */
static void quiet(void)                       /* done: everything given back, and written down afresh */
{
    run(400);
    CHECK(!own_over() && talk_state() == TALK_IDLE && !s_endAgainAt, "not done");
    CHECK(!g_alive && !talk_opus_here() && psram() == g_psram, "the encoder's task %d, %zu bytes of PSRAM more", g_alive, psram() - g_psram);
    CHECK(g_internal == 96 * 1024 - 84 || (!g_tasks && g_internal == 96 * 1024), "%zu bytes of internal RAM", g_internal);
    CHECK(g_least >= 44 * 1024, "the radios' RAM: %zu left", g_least);
    g_air.clear(), g_overs.clear(), g_app.clear(), g_said.clear(), g_out.clear();
    g_packets = g_quicks = 0;
    g_least = g_internal;
}

/* ------------------------------------------------------------ the others */
/* dB of b's error against a, 20 ms at a time where a says something; b is so many samples behind. */
static double close_to(const sound &a, const sound &b, size_t behind, size_t from = 0, size_t to = ~(size_t)0)
{
    double sum = 0;
    int n = 0;
    for (size_t o = from; o + 320 + behind <= b.size() && o + 320 <= a.size() && o < to; o += 320) {
        double s = 0, e = 0;
        for (size_t i = o; i < o + 320; ++i) {
            const double x = a[i], y = b[i + behind];
            s += x * x, e += (x - y) * (x - y);
        }
        if (s < 320 * 300.0 * 300.0) continue;
        sum += std::min(std::max(10 * log10(s / (e + 1)), -10.0), 35.0), ++n;
    }
    return n ? sum / n : 99;
}
static size_t g_lag;                          /* Opus's, there and back */
static void find_lag(void)
{
    sound s(100 * OPUS_ENC_N), h(s.size());
    talker(s.data(), (int)s.size());
    std::vector<uint8_t> e(opus_enc_size()), d(opus_dec_size());
    opus_enc_start(e.data());
    opus_dec_start(d.data());
    for (size_t k = 0; k < 100; ++k) {
        uint8_t p[OPUS_ENC_BYTES];
        const int n = opus_enc_run(e.data(), &s[k * OPUS_ENC_N], p, 1);
        opus_dec_run(d.data(), p, n, &h[k * OPUS_ENC_N], OPUS_ENC_N, false);
    }
    double most = -1e30;
    for (size_t l = 0; l < 400; ++l) {
        double c = 0;
        for (size_t i = 8000; i < 40000; ++i) c += (double)s[i] * h[i + l];
        if (c > most) most = c, g_lag = l;
    }
}

/* An over as it came over the air: its frames, in order, and the sound of them. */
struct Heard {
    int frames = 0, opus = 0, adpcm = 0, ends = 0, overs = 0;     /* (frames with a voice in them; of either kind) */
    size_t bytes = 0, most = 0;
    int64_t first = 0, gap = 0;                                   /* when its first one went; the longest wait between two */
    sound wide, narrow;                                           /* Opus's, 16 kHz; then ADPCM's, 8 */
};
static bool of(const Frame &f, uint8_t sess) { return f.f.sess == sess || f.f.sess == (uint8_t)(sess ^ 0x80); }
static Heard hear(uint8_t sess)
{
    Heard h;
    std::vector<uint8_t> d(opus_dec_size());
    opus_dec_start(d.data());
    int next = 0, done = 0, sess_now = -1, codec = 0;
    int64_t last = 0;
    bool ended = false;
    for (const Frame &a : g_air) {
        if (!of(a, sess)) continue;
        const talk_frame_t &f = a.f;
        const bool end = f.flags & TALK_F_END;
        if (f.sess != sess_now) {                                 /* it begins, or goes on as another one */
            CHECK(sess_now < 0 ? f.sess == sess && !f.seq : ended, "over %d begins at %d, the one before ended %d", f.sess, f.seq, ended);
            sess_now = f.sess, codec = f.codec;
            ended = false;
            ++h.overs;
        }
        CHECK(f.codec == codec, "over %d, frame %d: codec %d after %d", f.sess, f.seq, f.codec, codec);
        if (ended) {                                              /* the END again */
            CHECK(end && !f.ndata && f.seq == done, "after its END: frame %d, %d bytes", f.seq, f.ndata);
            ++h.ends;
            continue;
        }
        CHECK(f.seq == next, "over %d, frame %d after %d", f.sess, f.seq, next - 1);
        if (end) ended = true, ++h.ends, done = f.seq + 1;
        if (f.ndata) {                                            /* (an END alone has no number of its own in what follows) */
            if (!h.frames++) h.first = a.at;
            else h.gap = std::max(h.gap, a.at - last);
            last = a.at;
            next = f.seq + 1;
            if (codec == TALK_CODEC_OPUS) {
                const uint8_t head[5] = { 0x12, f.sess, (uint8_t)f.seq, (uint8_t)(f.seq >> 8), (uint8_t)(end ? 1 : 0) };
                CHECK(a.ck || !memcmp(a.b.data(), head, 5), "its header is not the apps'");
                CHECK(f.ndata <= 160 && a.b.size() == (size_t)(f.ndata + (a.ck ? 9 : 5)), "%d bytes in a body of %zu", f.ndata, a.b.size());
                h.wide.resize(h.wide.size() + 640);
                const int n = opus_dec_run(d.data(), f.data, f.ndata, &h.wide[h.wide.size() - 640], 640, false);
                CHECK(n == 640, "frame %d reads as %d samples", f.seq, n);
                ++h.opus;
                h.bytes += (size_t)f.ndata;
                h.most = std::max(h.most, (size_t)f.ndata);
            } else {
                const int n = talk_frame_samples(&f);
                h.narrow.resize(h.narrow.size() + (size_t)n);
                talk_adpcm_t st = f.st;
                talk_adpcm_decode(&st, f.data, n, &h.narrow[h.narrow.size() - (size_t)n]);
                ++h.adpcm;
            }
        }
    }
    CHECK(ended, "over %d has no END", sess);
    return h;
}

/* An over held against what the chain made of it: every sample there, as it was. */
static Heard whole(const Over &o, const char *what, double opus = 6, double adpcm = 13)
{
    const Heard h = hear(o.sess);
    const size_t full = o.wide ? 640 : 320, n = o.wide ? o.pcm.size() / full + 1 : (o.pcm.size() + full - 1) / full;
    CHECK(h.frames == (int)n, "%s: %d frames of %zu", what, h.frames, n);             /* (Opus's last one always has some silence) */
    CHECK(h.frames, "%s: a silent over", what);
    if (h.wide.size()) {
        const double d = close_to(o.pcm, h.wide, g_lag), b = close_to(o.pcm, h.wide, g_lag, 0, 3200);
        CHECK(d > opus, "%s: as Opus %.1f dB from what was said", what, d);
        CHECK(b > std::min(opus, 2.0) - 2, "%s: its first 200 ms %.1f dB", what, b);
    }
    if (h.narrow.size()) {                                        /* from where Opus left it */
        sound ref;
        if (o.wide) {
            talk_half_t half;
            talk_half_init(&half);
            sound x(o.pcm.begin() + (long)h.wide.size(), o.pcm.end());
            x.resize((x.size() + 639) / 640 * 640);
            std::vector<float> y(x.size() / 2 + 1);
            const int m = talk_half_run(&half, x.data(), (int)x.size(), y.data());
            for (int i = 0; i < m; ++i) ref.push_back((int16_t)(y[(size_t)i] * 32767));
        } else {
            ref = o.pcm;
        }
        const double d = close_to(ref, h.narrow, 0);
        CHECK(d > adpcm, "%s: as ADPCM %.1f dB from what was said", what, d);
    }
    return h;
}

int main(int argc, char **argv)                                   /* ([seed] [turns]: more of what is at random) */
{
    find_lag();
    /* the talker at arm's length, some noise under it, at the microphone's rate */
    {
        sound s(250 * 640);
        talker(s.data(), (int)s.size());
        std::mt19937 r(5);
        std::normal_distribution<double> g;
        for (size_t i = 0; i < s.size(); ++i) {
            const double a = s[i], b = s[(i + 1) % s.size()];
            g_voice.push_back((int16_t)lrint(0.14 * a + 9 * g(r)));
            g_voice.push_back((int16_t)lrint(0.14 * (a + b) / 2 + 9 * g(r)));
        }
    }
    cmd("");
    CHECK(said("\"own\":{\"codec\":\"opus\",\"slow\":0,\"adpcm\":0,\"enc\":{\"frames\":0,"), "%s", g_out.c_str());
    g_psram = psram();
    CHECK(g_internal == 96 * 1024, "nothing of internal RAM taken: %zu", g_internal);
    talk_screen(true);
    run(3000);
    CHECK(g_mic && s_wideOn && g_air.empty(), "the microphone for TALK's screen, 16 kHz (%d), %zu frames", s_wideOn, g_air.size());
    quiet();

    /* ------------------------------------------------------------ an over */
    {
        const int64_t t = talk(4000);
        CHECK(g_overs.size() == 1, "%zu overs", g_overs.size());
        const Heard h = whole(g_overs[0], "an over");
        CHECK(h.opus == h.frames && h.overs == 1 && h.ends == 2 && g_tasks == 1, "%d of %d frames, %d overs, %d ENDs, %d tasks", h.opus, h.frames, h.overs, h.ends, g_tasks);
        CHECK(h.first - t < 80000 && h.gap <= 60000, "the first after %d ms, at most %d from one to the next", (int)((h.first - t) / 1000), (int)(h.gap / 1000));
        CHECK(g_packets == h.frames && !g_quicks, "%d packets, %d the quick way", g_packets, g_quicks);
        CHECK(g_least == 96 * 1024 - 84 - 3472, "internal RAM: %zu taken", 96 * 1024 - g_least);
        printf("an over of 4 s: %d frames of Opus, the first %.0f ms after the press, %.1f bytes a packet (%zu at most), %.1f dB from what was said\n", h.frames,
               (double)(h.first - t) / 1000, (double)h.bytes / h.opus, h.most, close_to(g_overs[0].pcm, h.wide, g_lag));
        std::string s = cmd("");
        s = s.substr(s.find("\"own\""));
        CHECK(number(s, "frames") == h.frames && !number(s, "late") && !number(s, "quick") && number(s, "bytes") == (long)(h.bytes / (size_t)h.opus) &&
                  number(s, "bytes", 1) == (long)h.most && number(s, "us") == 12000 && number(s, "us", 1) == 12000 && number(s, "stack") == 4321 &&
                  number(s, "stack", 1) == 1234 && !number(s, "no_ram"), "the status line: %s", s.c_str());
    }
    quiet();
    /* whatever its length; the first packet's time from a press at any moment */
    {
        double sum = 0, far = 0;
        int n = 0;
        for (int ms = 90; ms < 420; ms += 7, ++n) {
            run(3 + ms % 11);
            const int64_t t = talk(ms);
            const Heard h = whole(g_overs[0], "a short one", 1.0);        /* (it may be an s alone) */
            CHECK(h.opus == h.frames && h.ends == 2, "%d ms: %d of %d frames, %d ENDs", ms, h.opus, h.frames, h.ends);
            sum += (double)(h.first - t) / 1000, far = std::max(far, (double)(h.first - t) / 1000);
            quiet();
        }
        CHECK(sum / n < 62 && far < 75, "the first packet %.0f ms after the press, %.0f at most", sum / n, far);
        printf("the first packet, a press at any moment: %.0f ms after it, %.0f at most\n", sum / n, far);
    }
    /* no room in the ring as it ends (the loop stopped in the middle of a pass): its END waits */
    press(true);
    run(500);
    g_loopNext = g_us + 450000;
    run(400);
    s_txOn = false;
    run(40);
    CHECK(s_txActive && s_txDropFull, "the ring was not full: %u dropped", s_txDropFull);
    press(false);
    run(700);
    {
        int ends = 0;
        for (const Frame &f : g_air) ends += f.f.ndata && f.f.flags & TALK_F_END;
        CHECK(!s_txActive && ends == 1 && g_air.back().f.flags & TALK_F_END, "%d ENDs", ends);
    }
    s_txDropFull = 0;
    quiet();
    /* a tap on the button: nothing but its END, as before */
    talk(8);
    CHECK(g_air.size() <= 3, "a tap: %zu frames", g_air.size());
    quiet();

    /* ------------------------------------------------------------ in a conversation */
    for (const char *to : { "BB0102", "gCC0304" }) {
        const bool grp = to[0] == 'g';
        cmd((std::string("ptt on ") + to).c_str());
        run(1500);
        cmd("ptt off");
        run(500);
        const Heard h = whole(g_overs[0], to);
        CHECK(h.opus == h.frames && h.ends == 2, "%s: %d of %d frames", to, h.opus, h.frames);
        for (const Frame &f : g_air)
            CHECK(f.key == (grp ? 0xCC : 0xBB) && f.ck == (grp ? TALK_CK_GRP : TALK_CK_DM) && f.to[0] == f.key && f.b[0] == 0x22, "%s: key %02x, %02x", to, f.key, f.b[0]);
        quiet();
    }
    /* one right behind the other, the first's last frames still being packed: to the fleet, then to somebody alone */
    g_cost = 30000;
    for (int gap : { 2, 6, 20, 33, 60, 100 }) {
        press(true);
        run(700);
        press(false);
        run(gap);
        cmd("ptt on BB0102");
        run(700);
        cmd("ptt off");
        run(700);
        CHECK(g_overs.size() == 2 || (gap < 6 && g_overs.size() == 1), "%d ms between: %zu overs", gap, g_overs.size());
        for (const Over &o : g_overs) whole(o, "one of two");
        if (g_overs.size() == 2)
            for (const Frame &f : g_air) CHECK(f.key == (of(f, g_overs[0].sess) ? -1 : 0xBB), "%d ms between: over %d under key %d", gap, f.f.sess, f.key);
        quiet();
    }
    /* three quick ones with the encoder far behind: to somebody alone, to the fleet, to a group */
    for (int gap : { 8, 20, 40 }) {
        g_cost = 130000, g_quick = 110000;
        for (const char *to : { "ptt on BB0102", "ptt on", "ptt on gCC0304" }) {
            cmd(to);
            run(to[6] ? 200 : 40);
            cmd("ptt off");
            run(gap);
        }
        g_cost = 12000, g_quick = 11000;
        run(1200);
        CHECK(g_overs.size() == 3, "%d ms between: %zu overs", gap, g_overs.size());
        for (size_t k = 0; k < g_overs.size(); ++k) {
            whole(g_overs[k], "one of three", 1.0, 3.0);
            for (const Frame &f : g_air) CHECK(!of(f, g_overs[k].sess) || f.key == (k ? k == 1 ? -1 : 0xCC : 0xBB), "%d ms between: the %zu. over under key %d", gap, k + 1, f.key);
        }
        cmd("codec opus");                                        /* (late twice: it would be ADPCM now) */
        run(100);
        quiet();
    }
    /* four of them, the encoder stuck and the loop slow: all of them wait for it at once, and there is room for that */
    g_loop = 45;
    for (int ms = 0; ms < 400; ms += 7) {
        const int on = 60 + ms % 90, off = 8 + ms % 31;
        g_cost = g_quick = 600000;
        for (int k = 0; k < 4; ++k) talk(on, off);
        g_cost = 12000, g_quick = 11000;
        run(1200);
        CHECK(g_overs.size() && !s_txDropFull, "%d ms each, %d between: %zu overs, %u frames found no room", on, off, g_overs.size(), s_txDropFull);
        for (const Over &o : g_overs) whole(o, "one of four", -2, 0);
        s_txDropFull = 0;
        cmd("codec opus");
        run(100);
        quiet();
    }
    g_loop = 5;
    run(50);

    /* ------------------------------------------------------------ no encoder */
    /* none to be had: ADPCM from the start, its own chain */
    for (bool *no : { &g_noPsram, &g_noTask }) {
        *no = true;
        const long before = number(cmd(""), "no_ram");
        const int64_t t = talk(1500);
        *no = false;
        const Heard h = whole(g_overs[0], "no memory");
        CHECK(!g_overs[0].wide && h.adpcm == h.frames && h.overs == 1 && h.first - t < 80000, "%d of %d frames, the first after %d ms", h.adpcm, h.frames, (int)((h.first - t) / 1000));
        CHECK(number(cmd(""), "no_ram") == before + 1, "counted: %s", g_out.c_str());
        quiet();
    }
    /* the radios need the RAM: the same, from what the 16 kHz chain makes of it */
    {
        const size_t had = g_internal;
        g_internal = 48 * 1024 - 1;
        const int64_t t = talk(1500);
        CHECK(g_least >= 48 * 1024 - 1, "taken all the same: %zu", g_least);
        g_internal = had;
        const Heard h = whole(g_overs[0], "no RAM");
        CHECK(g_overs[0].wide && h.adpcm == h.frames && h.overs == 1 && h.first - t < 80000, "%d of %d frames, the first after %d ms", h.adpcm, h.frames, (int)((h.first - t) / 1000));
        CHECK(said("TALK: no memory for Opus's encoder: this over goes as ADPCM"), "%s", g_out.c_str());
        quiet();
        g_internal = 48 * 1024;                                   /* just enough */
        talk(600);
        g_internal += had - 48 * 1024;
        CHECK(whole(g_overs[0], "just enough").opus, "with 48 KB there is one");
        quiet();
    }
    /* a voice is being said: what it has is given back first */
    for (int ms : { 5, 60, 140, 400 }) {
        talk_screen(false);
        g_beeper = 49 * 1024, g_beeperTakes = ms;
        internal(-(long)g_beeper);
        const int64_t t = g_us;
        press(true);
        g_mic = true, g_micNext = g_us + 9000;                    /* (as if it had been on: the worst there is) */
        run(1500);
        press(false);
        run(700);
        const Heard h = whole(g_overs[0], "a voice before it");
        CHECK((ms < 150 ? h.opus : h.adpcm) == h.frames && h.overs == 1, "its RAM back after %d ms: %d frames of Opus, %d of ADPCM", ms, h.opus, h.adpcm);
        CHECK(h.first - t < 1000 * (ms < 60 ? 95 : ms < 150 ? ms + 40 : 190), "... the first after %d ms", (int)((h.first - t) / 1000));
        talk_screen(true);
        run(300);
        quiet();
    }
    run(3000);

    /* ------------------------------------------------------------ slow */
    /* one packet that takes long, now and then */
    const long late = number(cmd(""), "late"), quick = number(g_out, "quick");
    press(true);
    run(700);
    g_cost = 170000;
    run(40);
    g_cost = 12000;
    run(1500);
    press(false);
    run(700);
    {
        const Heard h = whole(g_overs[0], "a late one");
        CHECK(h.opus == h.frames && g_quicks > 0 && g_quicks < 8, "%d of %d frames, %d the quick way", h.opus, h.frames, g_quicks);
        CHECK(number(cmd(""), "late") > late + 1 && number(g_out, "quick") == quick + g_quicks, "counted: %s", g_out.c_str());
    }
    quiet();
    /* every one of them a little more than there is time for: the quick way in between */
    g_cost = 46000, g_quick = 20000;
    talk(6000);
    {
        const Heard h = whole(g_overs[0], "all of them late");
        CHECK(h.opus == h.frames && g_quicks > 5 && g_packets > 50 && h.gap < 120000, "%d of %d frames, %d the quick way, %d not, at most %d ms between two", h.opus, h.frames,
              g_quicks, g_packets, (int)(h.gap / 1000));
        printf("46 ms a packet, 20 the quick way: %d of %d that way, all sent\n", g_quicks, h.frames);
    }
    g_cost = 12000, g_quick = 11000;
    quiet();
    /* stuck in the middle: the rest of it as ADPCM, and after two like that, the next ones from the start */
    for (int k = 0; k < 2; ++k) {
        g_out.clear();
        press(true);
        run(1000);
        g_cost = g_quick = 900000;
        run(1200);
        press(false);
        run(300);
        g_cost = 12000, g_quick = 11000;
        run(700);
        const Heard h = whole(g_overs[0], "stuck");
        CHECK(h.overs == 2 && h.opus > 18 && h.adpcm > 20 && h.gap < 300000, "%d frames of Opus, %d of ADPCM, at most %d ms between two", h.opus, h.adpcm, (int)(h.gap / 1000));
        CHECK(said("TALK: Opus's encoder is behind: this over goes on as ADPCM"), "%s", g_out.c_str());
        if (!k) printf("the encoder stuck after a second: %d frames of Opus, %d of ADPCM, %d ms between two at most\n", h.opus, h.adpcm, (int)(h.gap / 1000));
        CHECK(number(cmd(""), "slow") == k + 1, "counted: %s", g_out.c_str());
        quiet();
    }
    /* a frame it had packed already as its over went on without it: as ADPCM too, and once */
    {
        txslot_t &f = s_ring[3];
        uint8_t packet[90] = { 0x50, 7 };
        talk_frame_t o = {};
        o.codec = TALK_CODEC_OPUS, o.sess = f.sess = 99, o.seq = f.seq = 12, o.data = packet, o.ndata = sizeof packet;
        f.dest = DEST_AIR, f.end = false, f.ms = millis();
        f.len = (uint8_t)talk_frame_build(&o, f.body, sizeof f.body);
        for (int k = 0; k < TALK_WIDE_N; ++k) s_pcm[3 * TALK_WIDE_N + k] = (int16_t)(k * 40);
        s_slot[3] = SLOT_READY;
        CHECK(slot_ready(3, millis()) && (f.body[0] & 15) == TALK_CODEC_OPUS, "as it is while it is the encoder's over");
        s_here = 99, s_hereP->sess = 99 ^ 0x80;
        talk_frame_t a;
        CHECK(slot_ready(3, millis()) && talk_frame_parse(f.body, f.len, &a) && a.codec == TALK_CODEC_ADPCM && a.sess == (99 ^ 0x80) && a.seq == 12 && a.ndata == 160,
              "codec %d, over %d, frame %d", f.body[0] & 15, f.body[1], f.body[2]);
        const std::vector<uint8_t> once(f.body, f.body + f.len);
        CHECK(slot_ready(3, millis()) && !memcmp(once.data(), f.body, once.size()), "packed again");
        s_here = -1;
    }
    CHECK(cmd("codec").find("OK talk codec opus (its encoder was too slow: ADPCM for 5 minutes") == 0, "%s", g_out.c_str());
    g_tasks = 0;
    run(100);
    talk(800);
    CHECK(!g_overs[0].wide && whole(g_overs[0], "after two").adpcm && !g_tasks, "ADPCM from the start: %d tasks", g_tasks);
    g_tasks = 1;
    quiet();
    g_us += 5 * 60 * 1000 * 1000LL;                               /* five minutes on */
    g_micNext = g_loopNext = g_us;
    run(1000);
    CHECK(cmd("codec") == "OK talk codec opus\r\n" || g_out == "OK talk codec opus\n", "%s", g_out.c_str());
    talk(800);
    CHECK(whole(g_overs[0], "five minutes on").opus && number(cmd(""), "slow") == 0, "Opus again: %s", g_out.c_str());
    quiet();

    /* ------------------------------------------------------------ the switch */
    CHECK(cmd("codec adpcm").find("OK talk codec adpcm") == 0 && g_nvs.count("opus") && !g_nvs["opus"], "kept: %s", g_out.c_str());
    g_tasks = 0;
    run(100);
    talk(1200);
    CHECK(!s_wideOn && !g_overs[0].wide && whole(g_overs[0], "switched off").adpcm && !g_tasks, "as ever: %d tasks", g_tasks);
    CHECK(cmd("").find("\"own\":{\"codec\":\"adpcm\"") != std::string::npos, "%s", g_out.c_str());
    g_tasks = 1;
    quiet();
    CHECK(cmd("codec opus").find("OK talk codec opus") == 0 && g_nvs["opus"] == 1, "%s", g_out.c_str());
    CHECK(cmd("codec mp3").find("ERR usage: talk") == 0, "%s", g_out.c_str());
    run(100);
    CHECK(s_wideOn, "its chain runs before the press");
    quiet();

    /* ------------------------------------------------------------ the bench */
    CHECK(cmd("codec time").find("OK talk codec time") == 0, "%s", g_out.c_str());
    run(1000);
    CHECK(cmd("codec time").find("ERR") == 0, "one at a time: %s", g_out.c_str());
    run(1800);
    CHECK(said("TALK OPUS {\"complexity\":1,\"frames\":63,\"us\":[12000,12000],\"of\":40000,\"over\":0,") && g_air.empty(), "%s", g_out.c_str());
    CHECK(number(g_out, "psram") == (long)(16 + OPUS_ENC_STACK + opus_enc_size()) && number(g_out, "bytes") > 60 && number(g_out, "bytes", 1) <= 160, "%s", g_out.c_str());
    printf("%s", g_out.c_str() + g_out.find("TALK OPUS"));
    quiet();
    g_cost = 50000;
    CHECK(cmd("codec time 8").find("OK") == 0, "%s", g_out.c_str());
    run(4000);
    CHECK(said("\"complexity\":8,\"frames\":63,\"us\":[50000,50000],\"of\":40000,\"over\":63,"), "%s", g_out.c_str());
    g_cost = 12000;
    quiet();
    g_noPsram = true;
    CHECK(cmd("codec time 3").find("ERR talk codec time") == 0, "%s", g_out.c_str());
    g_noPsram = false;
    quiet();
    cmd("codec time");                                            /* a press in the middle of it */
    run(700);
    {
        g_out.clear();
        const int64_t t = talk(900);
        const Heard h = whole(g_overs[0], "over the bench");
        CHECK(h.opus == h.frames && h.first - t < 140000, "%d of %d frames, the first after %d ms", h.opus, h.frames, (int)((h.first - t) / 1000));
        CHECK(said("TALK OPUS {\"complexity\":1,\"frames\":1") || said("TALK OPUS {\"complexity\":1,\"frames\":2"), "cut short: %s", g_out.c_str());
    }
    quiet();
    press(true);
    run(200);
    CHECK(cmd("codec time").find("ERR") == 0, "not in an over: %s", g_out.c_str());
    press(false);
    run(600);
    quiet();

    /* ------------------------------------------------------------ the app, and the echo */
    g_host = true;
    cmd("app 20 mic");
    for (int ms = 0; ms < 1000; ++ms) {
        run(1);
        CHECK(!talk_voice_air() && !own_over(), "nothing is on the air: the mesh need not wait");
    }
    CHECK(!s_wideOn && g_app.size() > 20 && g_app.back().kind == LINK_VOICE_MINE && g_app.back().codec == TALK_CODEC_ADPCM && g_air.empty(), "the app hears it: %zu frames", g_app.size());
    {
        const size_t n = g_app.size();
        talk(1000);
        const Heard h = whole(g_overs[0], "while the app listens");
        CHECK(h.opus == h.frames, "%d of %d frames", h.opus, h.frames);
        CHECK(g_app.size() > n + 10 && g_app.back().kind == LINK_VOICE_MINE && g_app.back().codec == TALK_CODEC_ADPCM && !s_wideOn, "and again after it: %zu after %zu", g_app.size(), n);
    }
    cmd("app 0");
    g_host = false;
    run(300);
    quiet();
    cmd("echo on");
    talk(2000, 3000);
    g_psram += ECHO_MAX * (TALK_BODY_MAX + 1);                    /* (what it is kept in stays) */
    CHECK(g_air.empty() && g_said.size() == g_overs[0].pcm.size() / 640 + 1, "its own over back: %zu frames of %zu samples, %zu on the air", g_said.size(), g_overs[0].pcm.size(), g_air.size());
    for (size_t k = 0; k < g_said.size(); ++k)
        CHECK(g_said[k].codec == TALK_CODEC_OPUS && g_said[k].seq == (int)k && g_said[k].n > 2 && g_said[k].kind == g_said[0].kind, "frame %zu of it: %d, codec %d", k, g_said[k].seq, g_said[k].codec);
    quiet();
    press(true);                                                  /* ... one that went on as ADPCM: two for the beeper too */
    run(700);
    g_cost = g_quick = 900000;
    run(700);
    press(false);
    run(300);
    g_cost = 12000, g_quick = 11000;
    run(3000);
    CHECK(g_said.size() == g_overs[0].pcm.size() / 640 + 1 && g_said.back().codec == TALK_CODEC_ADPCM && g_said.back().kind == g_said[0].kind + 1, "%zu frames, the last codec %d",
          g_said.size(), g_said.empty() ? 0 : g_said.back().codec);
    cmd("echo off");
    cmd("codec opus");
    quiet();

    /* ------------------------------------------------------------ at random */
    {
        std::mt19937 r(argc > 1 ? (unsigned)atoi(argv[1]) : 11);
        const int turns = argc > 2 ? atoi(argv[2]) : 260;
        auto pick = [&](int a, int b) { return a + (int)(r() % (unsigned)(b - a + 1)); };
        int overs = 0, opus = 0, adpcm = 0, frames = 0;
        for (int turn = 0; turn < turns; ++turn) {
            const int what = pick(0, 9);
            const size_t had = g_internal;
            g_loop = pick(1, 12);
            g_cost = what == 0 ? pick(30000, 60000) : pick(9000, 20000);
            g_quick = pick(8000, 14000);
            if (what == 1) g_internal = (size_t)pick(40, 50) * 1024, g_least = g_internal;
            if (what == 2) g_noPsram = true;
            if (what == 3) cmd("codec time");
            cmd(what == 4 ? "codec adpcm" : "codec opus");
            g_out.clear();
            const int presses = pick(1, 3);
            for (int k = 0; k < presses; ++k) {
                press(true);
                for (int left = pick(80, 900); left > 0;) {
                    const int d = pick(1, 200);
                    run(d), left -= d;
                    if (what == 5 && pick(0, 5) == 0) g_cost = g_quick = pick(50, 600) * 1000;       /* stuck for a while */
                    else if (what == 5) g_cost = 12000, g_quick = 11000;
                    if (what == 6 && pick(0, 2) == 0 && g_passes) g_loopNext = g_us + pick(20, 200) * 1000, g_passes = 0;   /* the loop is elsewhere */
                    if (what == 7 && g_passes) g_radioFull = !g_radioFull && pick(0, 3) == 0, g_passes = 0;
                }
                press(false);
                g_radioFull = false;
                run(pick(1, 90));
            }
            g_cost = 12000, g_quick = 11000;
            run(1200);
            g_noPsram = false;
            if (what == 1) g_internal = had;
            for (const Over &o : g_overs) {
                if (o.pcm.empty()) continue;
                const Heard h = whole(o, "at random", o.pcm.size() > 12000 ? 1.0 : -2.0, 3.0);   /* (a short one may be an s alone) */
                ++overs, opus += h.opus, adpcm += h.adpcm, frames += h.frames;
            }
            CHECK(!s_txDropFull, "turn %d (%d): %u frames found no room", turn, what, s_txDropFull);
            s_txDropFull = 0;
            run(1500);
            g_least = g_internal;
            quiet();
        }
        cmd("codec opus");
        CHECK(overs > turns && opus > adpcm && adpcm > 100, "%d overs, %d frames of Opus, %d of ADPCM", overs, opus, adpcm);
        printf("at random: %d overs, %d frames, %d of them Opus, %d ADPCM, none lost\n", overs, frames, opus, adpcm);
    }

    printf("%zu bytes of PSRAM while an over is on, %zu of TALK's always; %d of %d checks passed\n", 16 + OPUS_ENC_STACK + opus_enc_size(), g_psram, g_pass, g_pass + g_fail);
    return g_fail != 0;
}
