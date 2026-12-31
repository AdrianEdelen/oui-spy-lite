/**
 * fpv_service.cpp - the C5 FPV receiver for the phone app, whichever app is
 * on screen:
 *   - `fpv ...` console verbs (USB or the Bluetooth console) become link
 *     CMD packets: chan, step, scan, survey, hop, stop, mode, smooth;
 *   - `FPV {json}` lines when the receiver locks onto video, once a second
 *     while it stays locked, and once when it lets go (with the USB feed);
 *   - `fpv stream 1` passes the link's ROW + INFO packets through, raw,
 *     between the console's text (the app splits them out by length):
 *     whole frames only, each followed by its INFO: USB every frame there is
 *     room for, Bluetooth at `fpv ble <fps>` (0 = INFO only, default 6).
 * Called from shell.cpp's packet handler (fpv_on_packet, fpv_on_info).
 */
#include <Arduino.h>
#include <esp_heap_caps.h>

#include "shell.h"
#include "fpv_lock.h"
#include "rb_out.h"
#include "rb_ble.h"
#include "rb_mesh.h"
#include "sd_log.h"

#define FPV_PKT_MAX   (LINK_OVERHEAD + LINK_ROW_MAX)
#define FRAME_BUF     (LINK_H * FPV_PKT_MAX)
#define BLE_TEXT_ROOM 1024                  /* left in the BLE queue for console lines */
#define USB_TEXT_ROOM 1024                  /* ... and in the USB one */

static bool s_stream;
static uint8_t s_bleFps = 6;
static uint32_t s_usbDrops, s_bleFrames;

static uint8_t *s_frame;                     /* the frame being collected for BLE */
static size_t s_frameLen;
static int s_frameNo = -1;
static uint32_t s_bleLastMs;

static bool s_locked;
static uint32_t s_lockPrintMs;

/* Bluetooth latency over completeness (`fpv bleq 1`): a frame is queued only
 * when what is still waiting is no more than console text, so the phone gets
 * the newest frame the link can take, never a backlog of old ones. */
#define BLE_FRESH_BACKLOG 2048
static bool s_bleFresh = false;              /* A/B: off until measured */
static uint32_t s_bleSkipFps, s_bleSkipRoom, s_bleSkipBusy, s_bleFrameBytes;
/* frames on their way: the byte count at their end and when they were queued */
#define BLE_INFLIGHT 16
static struct { uint64_t end; uint32_t ms; } s_inflight[BLE_INFLIGHT];
static unsigned s_inHead, s_inTail;
static uint32_t s_latN, s_latSum, s_latMax;

static void bleLatencyTick(void)
{
    if (s_inHead == s_inTail) return;
    rb_ble_stats_t st;
    rb_ble_stats(&st);
    uint32_t now = millis();
    while (s_inHead != s_inTail && st.sent_total >= s_inflight[s_inTail].end) {
        uint32_t l = now - s_inflight[s_inTail].ms;
        s_latN++;
        s_latSum += l;
        if (l > s_latMax) s_latMax = l;
        s_inTail = (s_inTail + 1) % BLE_INFLIGHT;
    }
    if (!rb_ble_ready()) s_inHead = s_inTail = 0;
}

/* ------------------------------------------------- Bluetooth half frames */
/* `fpv blefmt half` (the app asks for it over Bluetooth): the phone gets one
 * field at half width, 112 x 84, instead of the 224 x 168 link frame (about
 * 12 KB, which BLE carries at a few frames a second). Each even link row is
 * decoded, its pixel pairs averaged, and the row sent again as a ROW packet
 * with codec 2 (BLE_CODEC_NLH, the NL code over 112 pixels) or 3 (112 raw
 * bytes); the app draws it over rows b and b + 1, twice as wide. One field
 * means no combing on motion. The NL step adapts once a second: frames
 * dropped because the link was still busy make it coarser, a link keeping up
 * with the cap makes it finer. */
#define BLE_CODEC_NLH  2u
#define BLE_CODEC_RAWH 3u
#define HALF_W (LINK_W / 2)
#define HALF_H (LINK_H / 2)
#define HALF_PKT_MAX (LINK_OVERHEAD + 3 + HALF_W)
static bool s_bleHalf;
static uint8_t *s_half;                      /* HALF_H rows of HALF_W pixels */
static uint8_t *s_halfBuf;                   /* the encoded frame */
static bool s_halfGot[HALF_H];
static int s_halfFrame = -1;
static int s_bleDelta = 3;
static link_encoder_t *s_halfEnc;
static uint32_t s_adaptMs, s_adaptFrames, s_adaptBusy, s_adaptUpMs;

static void halfRow(uint8_t a, uint8_t b, const uint8_t *p, int len)
{
    if ((b & 1) || b >= LINK_H) return;
    if (!s_half) s_half = (uint8_t *)heap_caps_malloc(HALF_W * HALF_H, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_half) return;
    if (a != s_halfFrame) {
        s_halfFrame = a;
        memset(s_halfGot, 0, sizeof(s_halfGot));
    }
    static uint8_t px[LINK_W];
    if (!link_row_decode(p, len, px)) return;
    uint8_t *d = s_half + (b / 2) * HALF_W;
    for (int x = 0; x < HALF_W; x++) d[x] = (uint8_t)((px[2 * x] + px[2 * x + 1] + 1) >> 1);
    s_halfGot[b / 2] = true;
}

/* link_row_encode over HALF_W pixels (same code, same tables). */
static int halfEncode(link_encoder_t *e, const uint8_t *px, uint8_t *out)
{
    const int k = e->k;
    const uint32_t one = 1u << k, mask = one - 1u;
    out[0] = BLE_CODEC_NLH;
    out[1] = (uint8_t)(e->delta | (k << 4));
    out[2] = px[0];
    uint8_t *p = out + 3;
    uint8_t *const limit = out + 1 + HALF_W - 4;
    uint32_t acc = 0u, sum = 0u;
    int n = 0, r = px[0], x = 1;
    for (; x < HALF_W && p < limit; ++x) {
        const link_nl_entry_t t = e->t[px[x] - r + 255];
        r = e->clamp[r + t.step + 32];
        const uint32_t v = t.code;
        sum += v;
        const uint32_t h = v >> k;
        if (h < (uint32_t)LINK_NL_ESC) {
            const int bits = (int)h + 1 + k;
            acc = (acc << bits) | one | (v & mask);
            n += bits;
        } else {
            acc = (acc << (LINK_NL_ESC + 9)) | v;
            n += LINK_NL_ESC + 9;
        }
        while (n >= 8) {
            n -= 8;
            *p++ = (uint8_t)(acc >> n);
        }
    }
    e->k = link_rice_k((uint32_t)(x - 1), sum);
    if (x == HALF_W) {
        if (n > 0) *p++ = (uint8_t)(acc << (8 - n));
        return (int)(p - out);
    }
    out[0] = BLE_CODEC_RAWH;
    memcpy(out + 1, px, HALF_W);
    return 1 + HALF_W;
}

/* The collected field as ROW packets into s_halfBuf; returns the bytes. */
static size_t halfFrame(uint8_t a)
{
    if (!s_half || s_halfFrame != a) return 0;
    if (!s_halfBuf) s_halfBuf = (uint8_t *)heap_caps_malloc(HALF_H * HALF_PKT_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_halfEnc) s_halfEnc = (link_encoder_t *)heap_caps_calloc(1, sizeof(link_encoder_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_halfBuf || !s_halfEnc) return 0;
    if (s_halfEnc->delta != s_bleDelta) link_encoder_set_delta(s_halfEnc, s_bleDelta);
    size_t len = 0;
    uint8_t pay[1 + HALF_W];
    for (int y = 0; y < HALF_H; y++) {
        if (!s_halfGot[y]) continue;
        int m = halfEncode(s_halfEnc, s_half + y * HALF_W, pay);
        int n = link_packet(s_halfBuf + len, LINK_T_ROW, a, (uint8_t)(2 * y), pay, m);
        if (n > 0) len += (size_t)n;
    }
    s_halfFrame = -1;
    return len;
}

/* Once a second: the NL step for the link. */
static void halfAdapt(uint32_t now)
{
    if (now - s_adaptMs < 1000) return;
    uint32_t frames = s_adaptFrames, busy = s_adaptBusy;
    s_adaptMs = now;
    s_adaptFrames = s_adaptBusy = 0;
    if (busy > frames / 4 && s_bleDelta < 10) {
        s_bleDelta++;                        /* the link falls behind: smaller frames */
        s_adaptUpMs = now;
    } else if (busy == 0 && frames + 1 >= s_bleFps && s_bleDelta > 1 && now - s_adaptUpMs > 3000) {
        s_bleDelta--;                        /* keeping up with the cap for 3 s: finer */
        s_adaptUpMs = now;
    }
}

/* The phone asked for video (C5 co-scan: the C5 runs FPV only while it is wanted). The phone
 * app asks again every 5 s while its FPV screen is on view (`fpv stream 1 <secs>`): a phone that
 * stops asking (another screen, the app in the background or closed, the link gone, a lost
 * `fpv stream 0`) gives the C5 back to the scanner when its last ask runs out. Before, the video
 * stayed on until `fpv stream 0` came, and a phone that never sent it kept the C5 on FPV, and
 * the wardrive blank, for as long as the Recon ran. A bare `fpv stream 1` (older apps) does
 * not run out. */
static uint32_t s_streamUntil;              /* when the phone's last ask runs out, 0 never */

bool fpv_stream_on(void)
{
    if (s_stream && s_streamUntil && (int32_t)(millis() - s_streamUntil) >= 0) {
        s_stream = false;
        s_streamUntil = 0;
        s_frameLen = 0;
        rb_out.println("[FPV] the phone stopped asking for video: the C5 goes back to scanning");
    }
    return s_stream;
}

void fpv_stream_set(bool on)
{
    s_streamUntil = 0;
    if (s_stream == on) return;
    s_stream = on;
    s_frameLen = 0;
}

void fpv_on_packet(uint8_t type, uint8_t a, uint8_t b, const uint8_t *p, int len)
{
    if (!s_stream || (type != LINK_T_ROW && type != LINK_T_INFO)) return;
    static uint8_t pkt[LINK_PKT_MAX];
    int n = link_packet(pkt, type, a, b, p, len);
    if (n <= 0) return;
    bool usb = rb_out.usb(), ble = rb_ble_ready();
    if (type == LINK_T_ROW) {
        /* rows are collected; the frame goes out whole when its INFO closes it */
        if (!usb && !(ble && s_bleFps)) return;
        if (ble && s_bleHalf) halfRow(a, b, p, len);
        if (!s_frame) s_frame = (uint8_t *)heap_caps_malloc(FRAME_BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_frame) return;
        if (a != s_frameNo) {                /* a new frame: the last one lost its INFO */
            s_frameNo = a;
            s_frameLen = 0;
        }
        if (s_frameLen + (size_t)n <= FRAME_BUF) {
            memcpy(s_frame + s_frameLen, pkt, (size_t)n);
            s_frameLen += (size_t)n;
        }
        return;
    }
    /* INFO closes the frame. Each way out takes the whole frame and then its
     * INFO, or (no room) the INFO alone: never part of a frame. Rows passed on
     * one by one overran USB, and a lost INFO froze the picture on the phone. */
    size_t frame = s_frameNo == a ? s_frameLen : 0;
    if (usb) {
        if (frame && rb_out_usb_room() >= frame + (size_t)n + USB_TEXT_ROOM) {
            if (!rb_out_usb_packet(s_frame, frame)) s_usbDrops++;
        } else if (frame) {
            s_usbDrops++;
        }
        if (!rb_out_usb_packet(pkt, (size_t)n)) s_usbDrops++;
    }
    if (ble) {
        uint32_t now = millis();
        rb_ble_stats_t st;
        rb_ble_stats(&st);
        const uint8_t *fbuf = s_frame;
        if (s_bleHalf) halfAdapt(now);
        if (frame && s_bleFps) {
            bool busy = (s_bleFresh || s_bleHalf) && st.queued > BLE_FRESH_BACKLOG;
            if (now - s_bleLastMs < 1000u / s_bleFps) s_bleSkipFps++;
            else if (busy) {
                s_bleSkipBusy++;
                s_adaptBusy++;
            } else if (s_bleHalf && !(frame = halfFrame(a), fbuf = s_halfBuf, frame)) {
                /* no field rows this frame */
            } else if (rb_ble_room() < frame + (size_t)n + BLE_TEXT_ROOM) s_bleSkipRoom++;
            else if (rb_ble_packet(fbuf, frame)) {
                s_adaptFrames++;
                s_bleLastMs = now;
                s_bleFrames++;
                s_bleFrameBytes += frame;
                if (rb_ble_packet(pkt, (size_t)n)) {
                    unsigned next = (s_inHead + 1) % BLE_INFLIGHT;
                    if (next != s_inTail) {
                        s_inflight[s_inHead].end = st.put_total + frame + (size_t)n;
                        s_inflight[s_inHead].ms = now;
                        s_inHead = next;
                    }
                }
                s_frameLen = 0;
                s_frameNo = -1;
                return;
            }
        }
        rb_ble_packet(pkt, (size_t)n);
    }
    s_frameLen = 0;
    s_frameNo = -1;
}

static void printLock(bool lock)
{
    if (!(bool)rb_out || !rbmesh_feed_on()) return;
    char ch[3], id[7];
    link_channel_name(shell_info[LINK_INFO_CHANNEL], ch);
    rbmesh_self_id(id);
    float level = shell_signal_level();
    rb_out.printf("FPV {\"mhz\":%u,\"ch\":\"%s\",\"idx\":%d,\"lock\":%d,\"power\":%u,\"gain\":%u,\"clip\":%u,"
                  "\"video\":%d,\"level\":%.2f,\"locks\":%u,\"node\":\"%s\"}\n",
                  shell_info_mhz(), ch, shell_tuned_channel(), lock ? 1 : 0, (unsigned)shell_info[LINK_INFO_POWER],
                  (unsigned)shell_info[LINK_INFO_GAIN], (unsigned)shell_info[LINK_INFO_CLIP], lock ? 1 : 0,
                  level < 0 ? 0.0f : level, (unsigned)shell_info[LINK_INFO_LOCKS], id);
}

/* Video found / lost, for LIVE (app_live.cpp): newest last. */
#define FPV_EV_N 16
static FpvEvent s_ev[FPV_EV_N];
static uint32_t s_evN;

static void fpv_event(bool lock)
{
    FpvEvent &e = s_ev[s_evN % FPV_EV_N];
    e.ms = millis();
    e.lock = lock;
    link_channel_name(shell_info[LINK_INFO_CHANNEL], e.ch);
    e.mhz = shell_info_mhz();
    float lv = shell_signal_level();
    e.level = (uint8_t)(lv < 0 ? 0 : lv > 1 ? 100 : lv * 100);
    s_evN++;
    sdlog_fpv(lock, e.ch, e.mhz, e.level);   /* the card log (fpv.csv) */
}

uint32_t fpv_event_seq(void) { return s_evN; }

bool fpv_event_get(int i, FpvEvent *out)
{
    if (i < 0 || i >= FPV_EV_N || (uint32_t)i >= s_evN) return false;
    *out = s_ev[(s_evN - 1 - i) % FPV_EV_N];
    return true;
}

/* The receiver's frames as its INFOs tell them, for `fpv linkstat`: counts since the start. */
static struct {
    uint32_t infos, video;                  /* INFOs; those of a locked picture */
    uint32_t rows, late, nosync;            /* over the locked ones: rows captured, lost to lateness, without sync */
    uint32_t jitter_sum, jitter_max;        /* their sync-edge error, 4 ns units */
} s_rx;

void fpv_on_info(void)
{
    bleLatencyTick();
    uint8_t f = shell_info[LINK_INFO_FLAGS];
    bool locked = fpv_synced(f & LINK_F_VIDEO, f & LINK_F_SCANNING,
                             shell_info[LINK_INFO_ROWS], shell_info[LINK_INFO_ERROR]);
    s_rx.infos++;
    if (locked) {
        s_rx.video++;
        s_rx.rows += shell_info[LINK_INFO_ROWS];
        s_rx.late += shell_info[LINK_INFO_LATE];
        s_rx.nosync += shell_info[LINK_INFO_NOSYNC];
        s_rx.jitter_sum += shell_info[LINK_INFO_JITTER];
        if (shell_info[LINK_INFO_JITTER] > s_rx.jitter_max) s_rx.jitter_max = shell_info[LINK_INFO_JITTER];
    }
    uint32_t now = millis();
    if (locked != s_locked) fpv_event(locked);
    if (locked && (!s_locked || now - s_lockPrintMs >= 1000)) {
        printLock(true);
        s_lockPrintMs = now;
    } else if (!locked && s_locked) {
        printLock(false);
    }
    s_locked = locked;
}

/* "R6" (band letter, 1-8) or an index 0..47. -1 = not a channel. */
static int parseChannel(const char *s)
{
    static const char k_bands[] = "RABEFL";
    if (!s || !*s) return -1;
    const char *b = strchr(k_bands, toupper((unsigned char)s[0]));
    if (b && s[1] >= '1' && s[1] <= '8' && !s[2]) return (int)(b - k_bands) * 8 + (s[1] - '1');
    char *end;
    long v = strtol(s, &end, 10);
    return *end == 0 && end != s && v >= 0 && v < 48 ? (int)v : -1;
}

bool shell_fpv_command(const char *rest)
{
    char verb[12] = "", arg[12] = "", arg2[12] = "";
    sscanf(rest ? rest : "", "%11s %11s %11s", verb, arg, arg2);
    String v(verb);
    v.toLowerCase();
    if (!v.length() || v == "status") {
        char ch[16];
        shell_channel_text(ch, sizeof(ch));
        rb_out.printf("OK fpv %s lock=%d link=%s stream=%d ble=%u usbdrops=%lu bleframes=%lu\n", ch, s_locked && millis()-shell_info_ms<1500 ? 1 : 0,
                      shell_have_info && millis() - shell_info_ms < 2000 ? "up" : "down", s_stream ? 1 : 0,
                      (unsigned)s_bleFps, (unsigned long)s_usbDrops, (unsigned long)s_bleFrames);
        return true;
    }
    if (v == "chan") {
        int idx = parseChannel(arg);
        if (idx < 0) { rb_out.println("ERR usage: fpv chan R6|<index 0-47>"); return true; }
        shell_link_command(LINK_CMD_CHANNEL_SET, (uint8_t)idx);
        char name[3];
        link_channel_name((uint8_t)idx, name);
        rb_out.printf("OK fpv chan %s %u\n", name, shell_channel_nominal_mhz(idx));
        return true;
    }
    if (v == "step") {
        int n = atoi(arg);
        if (!n || n < -47 || n > 47) { rb_out.println("ERR usage: fpv step <+-n>"); return true; }
        shell_link_command(LINK_CMD_CHANNEL_STEP, (uint8_t)(int8_t)n);
        rb_out.printf("OK fpv step %d\n", n);
        return true;
    }
    struct { const char *name; uint8_t cmd; } plain[] = {
        { "scan", LINK_CMD_SCAN_START }, { "survey", LINK_CMD_SURVEY }, { "hop", LINK_CMD_HOP }, { "stop", LINK_CMD_SCAN_STOP },
    };
    for (auto &c : plain) {
        if (v != c.name) continue;
        shell_link_command(c.cmd, 0);
        rb_out.printf("OK fpv %s\n", c.name);
        return true;
    }
    if (v == "mode") {
        static const char *k[] = { "auto", "fine", "raw" };
        for (uint8_t m = 0; m < LINK_MODE_COUNT; m++) {
            if (strcasecmp(arg, k[m])) continue;
            shell_link_command(LINK_CMD_MODE, m);
            rb_out.printf("OK fpv mode %s\n", k[m]);
            return true;
        }
        rb_out.println("ERR usage: fpv mode auto|fine|raw");
        return true;
    }
    if (v == "smooth" || v == "stream") {
        if (strcmp(arg, "0") && strcmp(arg, "1")) {
            if (v == "stream") rb_out.println("ERR usage: fpv stream 0|1 [secs]");
            else rb_out.printf("ERR usage: fpv %s 0|1\n", verb);
            return true;
        }
        bool on = arg[0] == '1';
        if (v == "smooth") shell_link_command(LINK_CMD_SMOOTHING, on ? 1 : 0);
        else {
            if (s_stream != on) s_frameLen = 0;
            s_stream = on;
            long secs = on && arg2[0] ? strtol(arg2, nullptr, 10) : 0;   /* `fpv stream 1 <secs>`: asked for that long */
            s_streamUntil = secs > 0 ? (millis() + (uint32_t)(secs < 5 ? 5 : secs > 120 ? 120 : secs) * 1000u) | 1 : 0;
        }
        rb_out.printf("OK fpv %s %d\n", v.c_str(), on ? 1 : 0);
        return true;
    }
    if (v == "auto") {
        if (strcmp(arg, "0") && strcmp(arg, "1")) { rb_out.println("ERR usage: fpv auto 0|1"); return true; }
        shell_link_command(LINK_CMD_HUNT, arg[0] == '1');
        rb_out.printf("OK fpv auto %c\n", arg[0]);
        return true;
    }
    if (v == "agc") {
        if (strcasecmp(arg, "calm") && strcasecmp(arg, "fast")) { rb_out.println("ERR usage: fpv agc calm|fast"); return true; }
        shell_link_command(LINK_CMD_AGC, strcasecmp(arg, "fast") != 0);
        rb_out.printf("OK fpv agc %s\n", arg);
        return true;
    }
    if (v == "blestat") {
        /* since the last blestat: what the Bluetooth link carried */
        static uint32_t t0, f0, n0, s0, k0, sf0, sr0, sb0, fb0;
        static uint64_t b0;
        bleLatencyTick();
        rb_ble_stats_t st;
        rb_ble_stats(&st);
        uint32_t now = millis(), dt = now - t0 ? now - t0 : 1;
        uint32_t fr = s_bleFrames - f0;
        rb_out.printf("OK fpv blestat ms=%lu kBps=%.1f fps=%.1f frameB=%lu lat_ms=%lu max_ms=%lu skip fps=%lu busy=%lu room=%lu "
                      "notify/s=%lu stall/s=%lu tick/s=%lu queued=%u mtu=%u itvl_us=%lu phy=%u/%u link=%d q=%d cap=%u fmt=%s delta=%d\n",
                      (unsigned long)dt, (double)(st.sent_total - b0) / dt, fr * 1000.0 / dt,
                      (unsigned long)(fr ? (s_bleFrameBytes - fb0) / fr : 0), (unsigned long)(s_latN ? s_latSum / s_latN : 0),
                      (unsigned long)s_latMax, (unsigned long)(s_bleSkipFps - sf0), (unsigned long)(s_bleSkipBusy - sb0),
                      (unsigned long)(s_bleSkipRoom - sr0), (unsigned long)((st.notifies - n0) * 1000ul / dt),
                      (unsigned long)((st.stalls - s0) * 1000ul / dt), (unsigned long)((st.ticks - k0) * 1000ul / dt),
                      (unsigned)st.queued, (unsigned)st.mtu, (unsigned long)st.itvl_us, (unsigned)st.tx_phy, (unsigned)st.rx_phy,
                      rb_ble_fast() ? 1 : 0, s_bleFresh ? 1 : 0, (unsigned)s_bleFps,
                      s_bleHalf ? "half" : "full", s_bleDelta);
        t0 = now; f0 = s_bleFrames; n0 = st.notifies; s0 = st.stalls; k0 = st.ticks; b0 = st.sent_total;
        sf0 = s_bleSkipFps; sr0 = s_bleSkipRoom; sb0 = s_bleSkipBusy; fb0 = s_bleFrameBytes;
        s_latN = s_latSum = s_latMax = 0;
        return true;
    }
    if (v == "linkstat") {
        /* since the last linkstat: the link from the C5 as the loop took it in, and the picture as the
         * receiver's INFOs tell it (a bench's numbers: `fpv linkread one|all`) */
        static uint32_t t0, b0, c0, r0, w0, fr0, i0, v0, rw0, l0, n0, j0;
        shell_link_stats_t ls;
        shell_link_stats(&ls);
        uint32_t now = millis(), dt = now - t0 ? now - t0 : 1;
        uint32_t vid = s_rx.video - v0;
        rb_out.printf("OK fpv linkstat ms=%lu kBps=%.1f fps=%.1f crc=%lu badrows=%lu rows/s=%lu ring_max=%lu ring_full=%lu "
                      "read=%s infos=%lu video=%lu rows=%.1f late=%.2f nosync=%.2f jitter_ns=%.0f jitter_max_ns=%lu\n",
                      (unsigned long)dt, (double)(ls.bytes - b0) / dt, (ls.frames - fr0) * 1000.0 / dt,
                      (unsigned long)(ls.crc_errors - c0), (unsigned long)(ls.bad_rows - w0),
                      (unsigned long)((ls.rows - r0) * 1000ull / dt), (unsigned long)ls.ring_most, (unsigned long)ls.ring_full,
                      shell_link_reading_one() ? "one" : "all", (unsigned long)(s_rx.infos - i0), (unsigned long)vid,
                      vid ? (double)(s_rx.rows - rw0) / vid : 0.0, vid ? (double)(s_rx.late - l0) / vid : 0.0,
                      vid ? (double)(s_rx.nosync - n0) / vid : 0.0, vid ? 4.0 * (s_rx.jitter_sum - j0) / vid : 0.0,
                      (unsigned long)(4u * s_rx.jitter_max));
        t0 = now; b0 = ls.bytes; c0 = ls.crc_errors; r0 = ls.rows; w0 = ls.bad_rows; fr0 = ls.frames;
        i0 = s_rx.infos; v0 = s_rx.video; rw0 = s_rx.rows; l0 = s_rx.late; n0 = s_rx.nosync; j0 = s_rx.jitter_sum;
        s_rx.jitter_max = 0;
        return true;
    }
    if (v == "linkread") {
        if (strcasecmp(arg, "one") && strcasecmp(arg, "all")) { rb_out.println("ERR usage: fpv linkread one|all"); return true; }
        shell_link_read_one(!strcasecmp(arg, "one"));
        rb_out.printf("OK fpv linkread %s\n", shell_link_reading_one() ? "one" : "all");
        return true;
    }
    if (v == "blefmt") {
        if (strcasecmp(arg, "half") && strcasecmp(arg, "full")) { rb_out.println("ERR usage: fpv blefmt half|full"); return true; }
        s_bleHalf = !strcasecmp(arg, "half");
        rb_out.printf("OK fpv blefmt %s\n", s_bleHalf ? "half" : "full");
        return true;
    }
    if (v == "blelink" || v == "bleq") {
        if (strcmp(arg, "0") && strcmp(arg, "1")) { rb_out.printf("ERR usage: fpv %s 0|1\n", verb); return true; }
        if (v == "blelink") rb_ble_set_fast(arg[0] == '1');
        else s_bleFresh = arg[0] == '1';
        rb_out.printf("OK fpv %s %c\n", v.c_str(), arg[0]);
        return true;
    }
    if (v == "ble") {
        int fps = atoi(arg);
        if (!arg[0] || fps < 0 || fps > 30) { rb_out.println("ERR usage: fpv ble <fps 0-30> (0 = INFO only)"); return true; }
        s_bleFps = (uint8_t)fps;
        rb_out.printf("OK fpv ble %d\n", fps);
        return true;
    }
    rb_out.println("ERR usage: fpv [status|chan R6|step n|scan|survey|hop|stop|mode auto|fine|raw|smooth 0|1|stream 0|1|ble <fps>|blestat|blelink 0|1|bleq 0|1|blefmt half|full|auto 0|1|agc calm|fast|linkstat|linkread one|all]");
    return true;
}
