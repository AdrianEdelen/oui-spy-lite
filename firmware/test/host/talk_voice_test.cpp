/*
 * talk_voice_test - who says a voice that comes in over TALK: TALK whole (lib/recon_shell/src/talk.cpp, with
 * talk_core.c), frames as the radio hands them over, the Recon's own beeper (piezo_voice.h) and the app's link the
 * test's, which write down what they were given and when.
 *
 *   alone      no app: each frame to the beeper, once, in its over; the over's chirp before it, its roger after the
 *              voice is said, not when its last frame came
 *   an app     listening to TALK: it has every frame, the beeper none, the chirps as ever; one that says it is quiet:
 *              both; one that comes or goes in the middle of an over: no frame said twice, none by nobody
 *   off        VOICE off (kept in NVS), the BUZZER muted, the boot clip, the sound key: nothing to the beeper, the
 *              app's as it was
 *   in a conversation   a direct message's voice is the app's to say when one is here at all
 *   the talker its frames only: another's while one has the floor, copies, the mesh's test frames: never said
 *   a press    in the middle of a voice being said: that is over at once, no chirp of it after
 *   the mic    TALK's screen open, or the app hearing this board: off while a voice is said, on again after
 *   lost       an over that just stops: ended for the beeper too, its low blip after the voice
 *   two        overs one after another: the second's chirp waits until the first is said
 *   echo       this board's own over, back out of its own beeper
 */
#include <Arduino.h>
static inline bool isDigit(int c) { return c >= '0' && c <= '9'; }
#include "../../lib/recon_shell/src/talk.cpp"
#undef Serial

#include <cstdarg>
#include <vector>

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
std::map<std::string, int> g_nvs;
static uint32_t g_ms = 100000;
uint32_t millis(void) { return g_ms; }
uint32_t micros(void) { return g_ms * 1000; }
static std::string g_out;                                         /* what the console said */
static bool g_host;                                               /* someone reads it: an app is here */
HostSerial Serial;
RbOut rb_out;
size_t RbOut::write(const uint8_t *b, size_t n) { g_out.append((const char *)b, n); return n; }
RbOut::operator bool() const { return g_host; }

static bool g_buzzer = true, g_boot, g_key, g_mic;
static std::vector<std::pair<uint32_t, int>> g_beeps;             /* when, Hz */
static int g_micMoves;
bool rbmesh_buzzer_on(void) { return g_buzzer; }
bool shell_booting(void) { return g_boot; }
bool skl_running(void) { return g_key; }
void shell_beep(uint16_t hz, uint16_t) { g_beeps.push_back({ g_ms, hz }); }
void mic_set_tap(mic_tap_t) {}
void mic_want(int who, bool on)
{
    CHECK(who == MIC_BY_TALK, "asked for by %d", who);
    g_micMoves += on != g_mic;
    g_mic = on;
}

int mbedtls_base64_decode(unsigned char *, size_t, size_t *, const unsigned char *, size_t) { return -1; }

/* the radio: this board is AA0001, the mesh on channel 4, the C5 silent */
static int g_sent;
uint8_t rbmesh_channel(void) { return 4; }
RbMeshState rbmesh_state(void) { return RBM_UP; }
void meshSelfId(uint8_t out[3]) { out[0] = 0xAA, out[1] = 0, out[2] = 1; }
int8_t meshRxRssi() { return -60; }
uint32_t meshRxUs() { return 0; }
bool meshSealed() { return true; }
uint8_t meshSealVoice(const uint8_t *, uint8_t, uint8_t *) { return 0; }
bool meshSendVoice(const uint8_t *, uint8_t) { ++g_sent; return true; }
bool meshInjectFrame(const uint8_t *, uint8_t, int8_t, uint8_t) { return true; }
uint32_t meshInjSkipped() { return 0; }
void meshHoldRadio(uint32_t) {}
void meshVoiceAir(int, uint32_t *n, uint32_t *a, uint32_t *m) { *n = *a = *m = 0; }
void meshVoiceAirReset() {}
void shell_link_send(uint8_t, uint8_t, uint8_t, const uint8_t *, int) {}
void coscan_batt_quiet(void) {}

/* chat: a conversation's frame opens to what it carries (the test sends it open) */
void chat_service(void) {}
bool chat_wants_air(void) { return false; }
int chat_voice_tx(uint8_t, const uint8_t *, uint8_t *, uint16_t *) { return 1; }
int chat_voice_rx(const uint8_t *, const uint8_t *body, int len, uint8_t *plain, int cap)
{
    if (len > cap) return 0;
    memcpy(plain, body, (size_t)len);
    return len;
}
extern "C" int chat_voice_seal(const uint8_t *, const uint8_t *, const uint8_t *, int, uint16_t, const uint8_t *, uint8_t *, int) { return 0; }

/* the app's link: the frames it was given */
struct Got { uint32_t ms; int kind, sess, seq, over; };
static std::vector<Got> g_app, g_said;
bool rb_ble_ready(void) { return false; }
void rb_ble_stats(rb_ble_stats_t *s) { memset(s, 0, sizeof *s); }
size_t rb_ble_room(void) { return 0; }
bool rb_ble_packet(const uint8_t *, size_t) { return false; }
size_t rb_out_usb_room(void) { return g_host ? 8192 : 0; }
bool rb_out_usb_packet(const uint8_t *p, size_t)
{
    const uint8_t *body = p + LINK_HEADER + 5;
    g_app.push_back({ g_ms, p[4], body[1], body[2] | body[3] << 8, 0 });
    return true;
}

/* the beeper: it says what it was given 130 ms later, 40 ms a frame, one over after another, as piezo_voice.cpp does */
static uint8_t g_over;
static std::vector<std::pair<uint32_t, int>> g_say;               /* a frame of it: said till, its over */
static std::vector<int> g_ended;
static int g_stops, g_serviced;
static void say_tick(void)
{
    while (!g_say.empty() && (int32_t)(g_ms - g_say.front().first) >= 0) g_say.erase(g_say.begin());
}
uint8_t piezo_voice_next(const uint8_t *) { return ++g_over; }
bool piezo_voice_busy(void) { say_tick(); return !g_say.empty(); }
int piezo_voice_over(void) { say_tick(); return g_say.empty() ? -1 : g_say.front().second; }
void piezo_voice_frame(const talk_frame_t &f, uint8_t over)
{
    say_tick();
    CHECK(!g_mic || s_screen || s_monOn, "the microphone is on");
    g_said.push_back({ g_ms, 0, f.sess, f.seq, over });
    const uint32_t from = g_say.empty() ? g_ms + 130 : g_say.back().first;
    if (f.ndata) g_say.push_back({ from + TALK_FRAME_MS, over });
}
void piezo_voice_end(uint8_t over) { g_ended.push_back(over); }
void piezo_voice_stop(void) { ++g_stops; g_say.clear(); }
void piezo_voice_service(uint32_t) { ++g_serviced; }
bool piezo_voice_console(const String &, const String &) { return false; }

/* no encoder here (talk_opus_test has it): this board's own voice goes as ADPCM */
bool talk_opus_start(void) { return false; }
void talk_opus_stop(void) {}
bool talk_opus_here(void) { return false; }
void talk_opus_service(uint32_t) {}
void talk_opus_numbers(char *out, size_t cap) { snprintf(out, cap, "{}"); }
bool talk_opus_time(int) { return false; }

/* ------------------------------------------------------------ the test's hands */
static std::string cmd(const char *rest)
{
    g_out.clear();
    CHECK(talk_console(String("talk"), String(rest)), "talk %s", rest);
    return g_out;
}
/* The loop for ms, a pass each 5. */
static void run(uint32_t ms)
{
    for (uint32_t e = g_ms + ms; (int32_t)(e - g_ms) > 0; g_ms += 5) {
        talk_service();
        CHECK(!(g_mic && piezo_voice_busy()) || s_txOn || s_txActive, "the microphone listens to the beeper");
    }
}
static const uint8_t k_bob[3] = { 0xBB, 0, 2 }, k_cat[3] = { 0xCC, 0, 3 };
static uint8_t g_sess = 40;
/* A frame from the air. */
static void rx(const uint8_t *who, uint8_t sess, int seq, bool end, int codec = TALK_CODEC_ADPCM, bool dm = false)
{
    uint8_t data[160] = { 0 };
    if (codec == TALK_CODEC_OPUS) memset(data, 0x48, sizeof data);
    talk_frame_t f = {};
    f.codec = (uint8_t)codec;
    f.sess = sess;
    f.seq = (uint16_t)seq;
    f.flags = end ? TALK_F_END : 0;
    f.data = data;
    f.ndata = codec == TALK_CODEC_ADPCM ? 160 : 95;
    uint8_t b[TALK_BODY_MAX], c[TALK_BODY2_MAX];
    int n = talk_frame_build(&f, b, sizeof b);
    CHECK(n > 0, "no frame");
    if (dm) {
        const uint8_t me[3] = { 0xAA, 0, 1 };
        n = talk_frame_to_conv(b, n, TALK_CK_DM, me, c, sizeof c);
        CHECK(n > 0, "no frame of a conversation's");
    }
    meshOnVoice(who, dm ? c : b, (uint8_t)n);
}
/* An over of n frames from who, its last with its END unless cut. */
static uint8_t over(const uint8_t *who, int n, bool cut = false, int codec = TALK_CODEC_ADPCM, bool dm = false)
{
    const uint8_t s = ++g_sess;
    for (int k = 0; k < n; ++k) {
        rx(who, s, k, !cut && k == n - 1, codec, dm);
        run(40);
    }
    return s;
}
static void quiet(void)                                           /* everything done, and written down afresh */
{
    run(3000);
    CHECK(!piezo_voice_busy() && talk_state() == TALK_IDLE && !talk_toning() && s_later < 0, "not done: %d %d", piezo_voice_busy(), talk_state());
    g_app.clear(), g_said.clear(), g_beeps.clear(), g_ended.clear();
    g_stops = g_micMoves = g_sent = 0;
}
/* n frames, every one, in order, all of one over and one talk session. */
static bool all_of(const std::vector<Got> &g, uint8_t sess, int n, int from = 0)
{
    if ((int)g.size() != n) return false;
    for (int k = 0; k < n; ++k)
        if (g[(size_t)k].sess != sess || g[(size_t)k].seq != from + k || g[(size_t)k].over != g[0].over) return false;
    return true;
}
enum { IN = 3200, IN2 = 4400, ROGER = 4000, ROGER2 = 3000, BLIP = 2400, BUSY = 2000 };
static int beeps(int hz)
{
    int n = 0;
    for (auto &b : g_beeps) n += b.second == hz;
    return n;
}
static uint32_t beep_at(int hz)
{
    for (auto &b : g_beeps)
        if (b.second == hz) return b.first;
    return 0;
}

int main(void)
{
    run(50);
    quiet();

    /* alone */
    uint32_t t0 = g_ms;
    uint8_t s = over(k_bob, 25);
    CHECK(all_of(g_said, s, 25) && g_app.empty(), "to the beeper %zu, to an app %zu", g_said.size(), g_app.size());
    CHECK(beep_at(IN) == t0 && beeps(IN2) == 1, "the over's chirp at %d ms", (int)(beep_at(IN) - t0));
    CHECK(g_ended.size() == 1 && g_ended[0] == g_said[0].over && !beeps(ROGER), "its end told %zu times; %d rogers in the middle of the voice", g_ended.size(), beeps(ROGER));
    run(600);
    CHECK(beeps(ROGER) == 1 && beeps(ROGER2) == 1 && !beeps(BLIP) && beep_at(ROGER) >= t0 + 130 + 1000 && beep_at(ROGER) < t0 + 130 + 1000 + 20,
          "its roger %d ms after it began", (int)(beep_at(ROGER) - t0));
    quiet();
    /* ... an app's microphone (Opus), the END by itself after it */
    s = over(k_bob, 25, true, TALK_CODEC_OPUS);
    rx(k_bob, s, 25, true);
    CHECK(all_of(g_said, s, 26), "an app's voice: %zu frames", g_said.size());
    quiet();
    /* ... a frame by both radios, and the same over's END twice */
    s = ++g_sess;
    for (int k = 0; k < 10; ++k) {
        rx(k_bob, s, k, k == 9);
        rx(k_bob, s, k, k == 9);
        run(40);
        if (k == 9) rx(k_bob, s, 10, true);
    }
    run(200);
    CHECK(all_of(g_said, s, 10), "each frame twice: %zu said", g_said.size());
    quiet();

    /* another one talks while one has the floor; the mesh's test frames */
    s = ++g_sess;
    for (int k = 0; k < 20; ++k) {
        rx(k_bob, s, k, k == 19);
        rx(k_cat, 99, 5 + k, false);
        rx(k_bob, 98, k, false, TALK_CODEC_TEST);
        run(40);
    }
    CHECK(g_said.size() >= 20 && all_of({ g_said.begin(), g_said.begin() + 20 }, s, 20), "the floor's talker alone: %zu", g_said.size());
    quiet();

    /* an app that listens */
    g_host = true;
    cmd("app 10");
    CHECK(talk_app_plays(), "the app plays it");
    t0 = g_ms;
    s = over(k_bob, 25);
    run(20);
    CHECK(all_of(g_app, s, 25) && g_said.empty(), "to the app %zu, to the beeper %zu", g_app.size(), g_said.size());
    CHECK(beep_at(IN) == t0 && beeps(ROGER) == 1 && beep_at(ROGER) < t0 + 1000 + 20, "the chirps as they were: %d, roger after %d ms", beeps(IN), (int)(beep_at(ROGER) - t0));
    cmd("app 0");
    quiet();
    /* ... that says it is quiet: it shows it, this board says it */
    cmd("app 10 quiet");
    CHECK(!talk_app_plays(), "it does not play it");
    s = over(k_bob, 25);
    CHECK(all_of(g_app, s, 25) && all_of(g_said, s, 25), "both: the app %zu, the beeper %zu", g_app.size(), g_said.size());
    cmd("app 0");
    quiet();
    /* ... here, but on another page */
    s = over(k_bob, 25);
    CHECK(all_of(g_said, s, 25) && g_app.empty(), "not listening: the beeper %zu, the app %zu", g_said.size(), g_app.size());
    quiet();
    /* ... that comes in the middle of an over, and one that goes: every frame said once, by the one or the other */
    s = ++g_sess;
    for (int k = 0; k < 60; ++k) {
        if (k == 20) {
            g_stops = 0;
            cmd("app 1");                                         /* (its lease runs out by itself: it went away) */
            CHECK(g_stops == 1 && !piezo_voice_busy(), "the beeper is done where the app begins");
        }
        rx(k_bob, s, k, k == 59);
        run(40);
    }
    CHECK(g_app.size() >= 24 && g_app.size() <= 26 && g_app.size() + g_said.size() == 60, "the app %zu and the beeper %zu of 60", g_app.size(), g_said.size());
    CHECK(all_of(g_app, s, (int)g_app.size(), 20) && g_said[19].seq == 19 && g_said[20].seq == 20 + (int)g_app.size(), "one takes over from the other");
    quiet();

    /* a conversation's voice: the app's when one is here at all */
    s = over(k_bob, 25, false, TALK_CODEC_ADPCM, true);
    CHECK(all_of(g_app, s, 25) && g_said.empty(), "a direct message: the app %zu, the beeper %zu", g_app.size(), g_said.size());
    quiet();
    g_host = false;
    s = over(k_bob, 25, false, TALK_CODEC_OPUS, true);
    CHECK(all_of(g_said, s, 25) && g_app.empty(), "... with no app: the beeper %zu, the app %zu", g_said.size(), g_app.size());
    quiet();

    /* VOICE off, and kept so */
    CHECK(cmd("voice off") == "OK talk voice off\r\n" || g_out == "OK talk voice off\n", "%s", g_out.c_str());
    CHECK(!talk_voice() && g_nvs.count("voice") && !g_nvs["voice"], "kept");
    CHECK(cmd("").find("\"voice\":0,") != std::string::npos, "in the status line: %s", g_out.c_str());
    t0 = g_ms;
    over(k_bob, 25);
    run(20);
    CHECK(g_said.empty() && beep_at(IN) == t0 && beeps(ROGER) == 1 && beep_at(ROGER) < t0 + 1000 + 20, "VOICE off: %zu said, %d and %d chirps", g_said.size(), beeps(IN), beeps(ROGER));
    cmd("voice on");
    CHECK(talk_voice() && g_nvs["voice"] && cmd("").find("\"voice\":1,") != std::string::npos, "on again");
    quiet();
    /* ... in the middle of one */
    s = ++g_sess;
    for (int k = 0; k < 30; ++k) {
        rx(k_bob, s, k, k == 29);
        if (k == 10) {
            talk_set_voice(false);
            CHECK(!piezo_voice_busy(), "quiet at once");
        }
        run(40);
    }
    CHECK(g_said.size() == 11, "till then %zu", g_said.size());
    talk_set_voice(true);
    quiet();

    /* the BUZZER muted, the boot clip, the sound key */
    for (bool *off : { &g_buzzer, &g_boot, &g_key }) {
        *off = !*off;
        over(k_bob, 15);
        CHECK(g_said.empty(), "%d: %zu said", (int)(off == &g_buzzer), g_said.size());
        CHECK(off != &g_buzzer || g_beeps.empty(), "muted: %zu beeps", g_beeps.size());
        *off = !*off;
        quiet();
    }

    /* CHIRP off: the voice alone */
    cmd("chirp off");
    s = over(k_bob, 15);
    run(600);
    CHECK(all_of(g_said, s, 15) && g_beeps.empty(), "%zu said, %zu beeps", g_said.size(), g_beeps.size());
    cmd("chirp on");
    quiet();

    /* a press while a voice is said: refused while its talker has the floor, theirs alone after */
    s = ++g_sess;
    for (int k = 0; k < 20; ++k) rx(k_bob, s, k, k == 19), run(40);
    CHECK(piezo_voice_busy() && talk_state() == TALK_IDLE && !beeps(ROGER), "the last of it is still being said");
    talk_ptt(TALK_BY_BUTTON, true);
    run(5);
    CHECK(g_stops == 1 && !piezo_voice_busy() && talk_state() == TALK_TX && g_mic, "this board talks: the voice stopped %d times, the microphone %d", g_stops, g_mic);
    run(800);
    CHECK(!beeps(ROGER), "no roger in the middle of its own over");
    talk_ptt(TALK_BY_BUTTON, false);
    run(50);
    CHECK(!g_mic && talk_state() == TALK_IDLE, "let go: the microphone %d", g_mic);
    quiet();
    /* ... refused, the voice goes on */
    s = ++g_sess;
    for (int k = 0; k < 20; ++k) {
        rx(k_bob, s, k, k == 19);
        if (k == 8) talk_ptt(TALK_BY_BUTTON, true);
        if (k == 12) talk_ptt(TALK_BY_BUTTON, false);
        run(40);
        CHECK(!g_mic, "the microphone on, at %d", k);
    }
    CHECK(all_of(g_said, s, 20) && !g_stops && beeps(BUSY) == 2, "refused: %zu said, stopped %d times, %d busy notes", g_said.size(), g_stops, beeps(BUSY));
    quiet();

    /* the microphone: on for TALK's screen, off while a voice is said */
    talk_screen(true);
    run(20);
    CHECK(g_mic && g_micMoves == 1, "the screen's: %d", g_mic);
    over(k_bob, 20);
    CHECK(!g_mic, "off in the middle of it");
    run(600);
    CHECK(g_mic && g_micMoves == 3, "on again after: %d, moved %d times", g_mic, g_micMoves);
    g_host = true;
    cmd("app 10");
    g_micMoves = 0;
    over(k_bob, 20);
    CHECK(g_mic && !g_micMoves, "an app says it: the microphone stays (%d)", g_micMoves);
    cmd("app 0");
    g_host = false;
    talk_screen(false);
    quiet();

    /* one that just stops */
    over(k_bob, 20, true);
    run(440);
    CHECK(talk_state() == TALK_RX && g_ended.empty(), "not yet");
    run(100);
    CHECK(talk_state() == TALK_IDLE && g_ended.size() == 1 && g_ended[0] == g_said[0].over && beeps(BLIP) == 1 && !beeps(ROGER), "ended %zu times, %d low blips, %d rogers",
          g_ended.size(), beeps(BLIP), beeps(ROGER));
    quiet();

    /* two, the second right behind the first: its chirp as the first one is said */
    t0 = g_ms;
    over(k_bob, 20);
    const uint8_t first = g_over;
    s = ++g_sess;
    rx(k_cat, s, 0, false);
    run(5);
    CHECK(g_over == (uint8_t)(first + 1) && beeps(IN) == 1, "another over for the beeper (%d after %d), %d chirps", g_over, first, beeps(IN));
    run(35);
    for (int k = 1; k < 20; ++k) rx(k_cat, s, k, k == 19), run(40);
    run(600);
    CHECK(beeps(IN) == 2 && !beeps(BLIP) && beeps(ROGER) == 1, "%d chirps, %d rogers", beeps(IN), beeps(ROGER));
    uint32_t second = 0;
    for (auto &b : g_beeps)
        if (b.second == IN) second = b.first;
    CHECK(second >= t0 + 130 + 800 && second < t0 + 130 + 800 + 20, "the second's chirp %d ms after the first began", (int)(second - t0));
    quiet();

    /* its own over back (talk echo): out of the beeper too */
    cmd("echo on");
    talk_ptt(TALK_BY_BUTTON, true);
    run(20);
    std::vector<int16_t> pcm(1024, 1000);
    for (int k = 0; k < 40; ++k) talk_mic_tap(pcm.data(), 1024, TALK_MIC_RATE), run(30);
    CHECK(g_said.empty() && !g_sent, "nothing yet, nothing on the air (%d)", g_sent);
    talk_ptt(TALK_BY_BUTTON, false);
    run(10);
    talk_mic_tap(pcm.data(), 1024, TALK_MIC_RATE);
    run(2000);
    const int n = (int)g_said.size();
    CHECK(n > 28 && n < 34 && all_of(g_said, g_said[0].sess, n) && !g_sent, "its own over back: %d frames, %d sent", n, g_sent);
    cmd("echo off");
    quiet();

    CHECK(g_serviced > 1000, "the beeper's own turn, each pass");
    printf("%d of %d checks passed\n", g_pass, g_pass + g_fail);
    return g_fail != 0;
}
