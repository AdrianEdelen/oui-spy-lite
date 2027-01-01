/**
 * shell.h - master firmware shell for the OUI-SPY-RECON display.
 *
 * The shell owns the hardware and the shared services; everything the user
 * does is an App. The launcher lists the registered apps, a tap starts one;
 * the bottom button twice or a hold on the screen goes back one level, a
 * swipe down out to the app's page of tiles (the controls: shell.cpp,
 * "Input"). The C5VRX video link
 * is a service that runs no matter which app is active: the UART is always
 * drained and frames always decoded, so an app that wants the picture (or
 * the receiver's INFO) just reads the shared state.
 *
 * Adding an app:
 *   1. drop app_<name>.cpp next to this file, defining `const App k_app_<name>`
 *   2. add APP_DECLARE(<name>) to apps.h and APP_ENTRY(<name>) to the
 *      APP_LIST there
 *   3. done: it appears in the launcher and gets touch/button/tick events
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <Arduino.h>

#include "button_core.h"
#include "link_proto.h"

/* ------------------------------------------------------------ geometry */
/* JD9853A, 172x320 glass, landscape (the panel's 172 rows sit at RAM row 34;
 * shell keeps the orientation). */
#define LCD_W 320
#define LCD_H 172
#define LCD_ROW_GAP 34

#define IMG_W LINK_W                       /* 224, the link's frame width  */
#define IMG_H LINK_H                       /* 168 (FPV shows it at 7/8, app_video.cpp) */

#define PIN_LCD_CS    3
#define PIN_LCD_DC    4
#define PIN_LCD_RST   13
#define PIN_LCD_BL    12
#define PIN_SPI_SCLK  7
#define PIN_SPI_MOSI  9
#define PIN_SD_CS     43                   /* microSD on the LCD's SPI bus (map_tiles.cpp) */
#define PIN_SD_MISO   8                    /* the card's data out (D9, the XIAO's MISO) */
#define PIN_TP_SDA    5
#define PIN_TP_SCL    6
#define PIN_TP_INT    44                   /* active low */
#define PIN_BTN_A     11                   /* USR1: the upper button, the screen as it boots (flipped) */
#define PIN_BTN_B     42                   /* USR2: the lower one; turned round, the two swap (shell.cpp) */
#define PIN_LINK_RX   38
#define PIN_LINK_TX   39
#define PIN_BUZZER    40                   /* 3 V passive piezo to GND */

#define TP_ADDR       0x63                 /* AXS5106L */

#define LONG_PRESS_MS 700                  /* a hold on the screen */
/* The buttons (shell.cpp, "Input"): top and bottom as the screen faces. A press, a double and a
 * hold (BTN_HOLD_MS, BTN_DOUBLE_MS) are button_core.h's. */
#define BTN_REPEAT_MS 450                  /* a hold's step again this often while it is held */
#define BTN_SCREEN_MS 1000                 /* the top one held on the main menu: the screen off / on */
#define BTN_THEME_MS  1000                 /* the bottom one held there: the next theme, again this often */
#define SWIPE_PX      40

#ifndef SERIAL_STATUS
#define SERIAL_STATUS 0                    /* 1: link statistics on USB serial (env xiao147_debug) */
#endif

/* ------------------------------------------------------------- colours */
static inline uint16_t rgb565_swapped(uint8_t r, uint8_t g, uint8_t b)
{
    uint16_t c = (uint16_t)(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
    return (uint16_t)((c >> 8) | (c << 8));
}
typedef struct { uint8_t r, g, b; } rgb_t;
static inline uint16_t rgb(rgb_t c) { return rgb565_swapped(c.r, c.g, c.b); }
static inline rgb_t rgb_mix(rgb_t a, rgb_t b, float t)
{
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    rgb_t o = { (uint8_t)(a.r + (b.r - a.r) * t), (uint8_t)(a.g + (b.g - a.g) * t), (uint8_t)(a.b + (b.b - a.b) * t) };
    return o;
}
/* The phone app's palette (app lib/theme.dart, class C): a dark instrument
 * panel, quiet surfaces, neon only for what it means. */
static const rgb_t K_NAVY    = { 14, 17, 22 };     /* panel */
static const rgb_t K_CYAN    = { 46, 230, 214 };   /* accent (theme 1's; this cyan whatever the theme) */
static const rgb_t K_GREEN   = { 61, 255, 154 };   /* green */
static const rgb_t K_MAGENTA = { 255, 61, 168 };   /* hot */
#define C_BLACK   rgb565_swapped(7, 9, 12)        /* bg */
#define C_WHITE   rgb565_swapped(232, 237, 243)   /* text */
#define C_DIM     rgb565_swapped(180, 192, 206)   /* soft: secondary text, still readable (the app's muted is too faint here) */
#define C_DARK    rgb565_swapped(85, 96, 111)     /* faint: frames, rules, off marks (line2 vanished on this panel) */
#define C_PANEL   rgb565_swapped(21, 26, 33)      /* panel2: raised surfaces */
#define C_GREEN   rgb565_swapped(61, 255, 154)
#define C_RED     rgb565_swapped(255, 77, 94)
#define C_YELLOW  rgb565_swapped(255, 181, 71)    /* amber */
/* The screen's theme (ui_theme.cpp, SETTINGS > DISPLAY > THEME): two colours.
 * C_CYAN is the accent: frames, icons, highlights, an app's name in its
 * header. It was the one accent before there were themes, so everything drawn
 * in it follows the theme (theme 1 keeps it cyan). C_TITLE names things: tile
 * titles, a header's page, menu labels (white in theme 1). Every app draws in
 * these two. Red and yellow keep their meaning in every theme: red an alert,
 * yellow armed or held. The few colours that stay put whatever the theme
 * (WARDRIVE's security column, where WPA2 is rgb(K_CYAN); the battery's
 * charge) are listed in ui_theme.cpp. */
extern uint16_t ui_accent_px, ui_title_px;
#define C_ACCENT  ((uint16_t)ui_accent_px)
#define C_TITLE   ((uint16_t)ui_title_px)
#define C_CYAN    C_ACCENT
#define C_MAGENTA rgb565_swapped(255, 61, 168)    /* hot */
#define C_VIOLET  rgb565_swapped(167, 139, 250)   /* BLE */
#define C_SKY     rgb565_swapped(92, 200, 255)    /* Wi-Fi */
/* One colour per kind of radio, from the app's palette (theme.dart). The
 * screens draw every kind in the theme's colours (LIVE's tags in the accent,
 * an ALPR camera red); these stay to match the app's names for them. */
#define C_R_BLE   rgb565_swapped(77, 163, 255)    /* meDefault blue: Bluetooth */
#define C_R_WIFI  rgb565_swapped(61, 255, 154)    /* green: Wi-Fi */
#define C_R_ZB    rgb565_swapped(167, 139, 250)   /* violet: Zigbee / 802.15.4 */
#define C_R_RID   rgb565_swapped(255, 61, 168)    /* hot: Remote ID drones */
#define C_R_FPV   rgb565_swapped(255, 148, 71)    /* orange: 5.8 GHz video */
/* ... and per kind of device within a radio (LIVE rows): */
#define C_T_STA   rgb565_swapped(92, 200, 255)    /* sky: a Wi-Fi client (probes, data) */
#define C_T_TRK   rgb565_swapped(255, 138, 208)   /* pink: a BLE tracker (AirTag, Tile, SmartTag) */
#define C_T_LORA  rgb565_swapped(103, 234, 148)   /* green: a Meshtastic node (its BLE advert) */
#define C_T_ALPR  rgb565_swapped(255, 77, 94)     /* red: Flock / ALPR cameras */
#define C_T_AXON  rgb565_swapped(255, 181, 71)    /* amber: Axon body cams and the like */
#define C_T_META  rgb565_swapped(196, 181, 253)   /* purple: smart glasses (Meta) */
#define C_T_DET   rgb565_swapped(166, 240, 74)    /* lime: another detector match */

/* ---------------------------------------------------------------- input */
/* A button (button_core.h): SHORT a press (held back BTN_DOUBLE_MS: a second may follow), DOUBLE
 * two in a row, LONG held (BTN_HOLD_MS). Apps see SHORT, and LONG only with own_holds; DOUBLE and
 * every other hold are the shell's. */
typedef enum { TOUCH_NONE, TOUCH_TAP, TOUCH_HOLD, TOUCH_SWIPE_LEFT, TOUCH_SWIPE_RIGHT, TOUCH_SWIPE_DOWN, TOUCH_SWIPE_UP } touch_event_t;

/* ------------------------------------------------------------------ app */
typedef struct App {
    const char *name;                        /* launcher label */
    void (*enter)(void);                     /* became the active app: draw your UI */
    void (*exit)(void);                      /* leaving (may be NULL) */
    void (*tick)(void);                      /* every loop pass while active */
    bool (*touch)(touch_event_t ev, int x, int y);   /* event delivered; return true if consumed */
    bool (*button)(int btn, bool long_press);        /* the top button 0, the bottom one 1 */
    /* The module's own controls for the buttons held (FPV): button(btn, true) once a hold
     * (shell_button_held says when it is let go), and the screen held is its own too.
     * Otherwise a hold zooms a list or the map on the screen (ui_zoom.h). */
    bool own_holds;
    /* The buttons' holds only (SDR: they scroll the spectrum); the screen held stays the shell's
     * (back one level). */
    bool own_button_holds;
    /* Its own holds, the screen's and the buttons', only while this says so (PRESENCE: while a radar
     * is open, its hold steps through its views; on its cards a hold is the shell's again). */
    bool (*holds_now)(void);
    /* Back one level (the bottom button twice, a hold on the screen): true when the app went back
     * one level within itself (a submenu to its menu, a detail to its list, a map to the list it
     * came from), as its own back (a BACK block, a swipe right) does; false at its top level, and
     * the shell goes out to its page of tiles. NULL: one level, always the top. The shell closes the
     * keyboard or a key card before asking (a level of its own, as its CANCEL). */
    bool (*back)(void);
} App;

/* The top (0) or bottom (1) button still held down, as the screen faces: for a module with its
 * own holds, which gets button(btn, true) as the hold starts and nothing as it ends. */
bool shell_button_held(int i);

/* ------------------------------------------------------- shell services */
/* Display: the frame buffer for lcd_draw stays valid until the call returns
 * (it blocks on the DMA done semaphore). */
void shell_lcd_draw(int x0, int y0, int w, int h, const uint16_t *pixels);
/* The same from a buffer with rows `stride` pixels apart (part of a bigger
 * canvas). Every write is clipped to the screen, kept in the shell's copy
 * of the screen, and gets the overlays (ui_kit.h: toast, PIN box) on top,
 * so nothing an app draws ever covers them. */
void shell_lcd_blit(int x0, int y0, int w, int h, const uint16_t *pixels, int stride);
/* The same, but only what differs from the shell's copy of the screen goes out (a map panned under
 * still buttons: the map). Nothing changed, nothing is sent. The copy is what the panel has under the
 * overlays (every write keeps it, but shell_lcd_stream's: paint the screen whole after those). */
void shell_lcd_blit_changed(int x0, int y0, int w, int h, const uint16_t *pixels, int stride);
void shell_lcd_fill(int x0, int y0, int w, int h, uint16_t color);
/* The panel's writes through the strip since the last reset (`mapperf`): how many, their pixels, and
 * where their time went (us): waiting for the bus (the SD card shares it), copying rows into the
 * strip, waiting for the wire; the rest is each strip's commands. */
typedef struct {
    uint32_t calls, px, us, lockUs, fillUs, waitUs;
    uint32_t strips, dmaUs;      /* the strips sent, and each one's time on the wire (queued to sent) */
    uint32_t spiHz;              /* the bus clock as the last write left it */
} shell_lcd_perf_t;
void shell_lcd_perf(shell_lcd_perf_t *out, bool reset);
/* Strips going out while the next one is drawn: each call waits for the strip
 * before it, starts this one and returns. The pixels are in internal DMA RAM and stay as they
 * are until the next call or shell_lcd_stream_end(), which waits for the last one. Not clipped,
 * no overlays, not kept in the shell's copy of the screen: paint the screen again after. */
void shell_lcd_stream(int x0, int y0, int w, int h, const uint16_t *pixels);
void shell_lcd_stream_end(void);
void shell_lcd_text(int x0, int y0, const char *text, int s, uint16_t fg, uint16_t bg, int maxc);
void shell_text_to(uint16_t *buf, int stride, int bw, int bh, int x0, int y0, const char *text, int s, uint16_t fg);
int  shell_text_w(const char *text, int s);
bool shell_flipped(void);
bool shell_touch_ok(void);
void shell_set_flipped(bool flipped);        /* reorients the panel; apps redraw on enter anyway */

/* The LCD's SPI bus is shared with the microSD slot: whoever uses it from
 * another task (the map's tile loader) holds this lock around each access.
 * The shell's own panel writes take it too. Recursive. */
void shell_spi_lock(void);
void shell_spi_unlock(void);

/* The panel, its light and the card, and nothing else of the shell's: the app stick's start (app_stick.cpp, RB_APP_STICK).
 * first draws what is there when the light goes on. */
void shell_screen_only(void (*first)(void));

/* Dragging (the map): a touch that starts inside this rectangle is a drag,
 * not a swipe. While it is down shell_drag gives where it started and where
 * the finger is now; when it lifts the app gets TOUCH_TAP if it moved less
 * than SHELL_DRAG_TAP px, else nothing. Cleared when the app changes; w = 0
 * turns it off. */
#define SHELL_DRAG_TAP 10
void shell_drag_area(int x, int y, int w, int h);
bool shell_drag(int *x0, int *y0, int *x, int *y);
/* The fingers on a drag area now: 0 none, 1 or 2 (x2, y2 the second); gen
 * changes whenever a finger lands or lifts, so a pan or pinch takes new
 * anchors then (point 1 can become the other finger). A touch that had two
 * fingers is never a tap or a swipe. */
int shell_touches(int *x1, int *y1, int *x2, int *y2, uint32_t *gen);
/* The MAP moves, under a finger or as we drive: what can wait a moment lets its frames go first. The
 * map says so each pass (it lasts 150 ms past the last); meanwhile the loop gives the C5's bytes 1 ms to
 * come, not 5, the mesh's frames go one a pass (rbmesh_hurry) and the card's log holds, 3 s at most
 * (sdlog_tick). */
void shell_hurry(void);
bool shell_hurrying(void);
/* The same wherever the touch began (a list's pinch, ui_zoom.h: lists are
 * not drag areas, or only part of one). *multi: this touch has had two
 * fingers, so it will be no tap and no swipe, and a list must not scroll
 * with it either. */
int shell_fingers(int *x1, int *y1, int *x2, int *y2, uint32_t *gen, bool *multi);

/* A keypad on the screen (SETTINGS > CODE): two quick taps are two presses of its keys, not the
 * double tap to the main menu, as with the keyboard. Cleared when the app changes. */
void shell_keypad(bool on);

/* The screen as the shell last drew it, on USB: "SHOT 320 172", then one
 * line of hex RGB565 (panel byte order) per row, then "SHOT END". */
void shell_screenshot(void);

/* A pixel buffer for shell_lcd_draw / shell_text_to, in PSRAM when there is
 * some (internal RAM is left to the radios). */
uint16_t *shell_px_alloc(size_t px);

/* The power-on clip (boot_art.cpp): the sticker, the board's art, the OUI SPY RECON banner, 3.7 s,
 * silent, the motor still, on a task of its own while the rest of the start runs behind it. Started by
 * shell_init (false: no room to play it); playing; whether the rest of the start is done, when a tap or a
 * button skips what is left of it; and over: ended now if it still plays, its RAM given back, its first
 * frame on the panel and its end in esp_timer us (both 0: not played). Its last frame stays up. */
void shell_glass_boot_frame(int frame);
bool shell_boot_art_start(void);
bool shell_boot_art_on(void);
void shell_boot_art_ready(bool ready);
void shell_boot_art_free(int64_t *first_us, int64_t *end_us);
/* Its strips, whole rows, from its task alone: each call waits for the strip before it, starts this one and
 * returns; the pixels (internal DMA RAM) stay as they are until the next call or the end. No shell_spi_lock:
 * the SD card's commands go between them. */
void shell_clip_strip(int y, int h, const uint16_t *pixels);
void shell_clip_strip_end(void);
/* Behind the clip (from shell_init until the first screen is up with its chime): everything runs but the
 * keys and the glass, what is drawn waits in the shell's copy of the screen, nothing sounds or buzzes. */
bool shell_booting(void);

/* A short message in a block at the bottom of the screen (drawn once, over
 * whatever is there, until its time is up; ui_kit.h). */
void shell_toast(const char *text, uint16_t color, uint32_t ms);
void shell_redraw(void);                     /* the active app (or home) draws itself again */
bool shell_glass_drawing(void);
const char *shell_glass_app(void);
int shell_glass_orientation(void);
uint32_t shell_glass_frames(void);
uint32_t shell_glass_render_us(void);
const char *shell_game_display_label();
int shell_glass_mode(void);
void shell_glass_mode_set(int mode);
void shell_glass_orientation_set(int n);
bool shell_at_home(void);                    /* the home screen is up (no app) */
int shell_active_app(void);                  /* the app on screen (apps.h APP_IDX_*), -1 at home */

/* Buzzer. Every sound here goes through the board's BUZZER gate (lib/oui_mesh/src/rb_buzz.h): nothing while
 * it is muted, at once, a sequence, a run or the tracker's beat half played included. Every note puts the
 * buzzer's pin back on its channel if a mode let go of it (a mode does as it stops), so the shell's sounds
 * follow any mode. */
void shell_chirp_lock(void);                 /* the lock chirp (video app) */
void shell_chime_on_it(void);                /* a soft two-note chime: the fox hunt has its target */
void shell_chime_key(void);                  /* four rising notes: a fleet key given or taken by sound */
void shell_chime_net(void);                  /* three rising notes: FREEDRIVER found a network whose internet works */
void shell_beep(uint16_t hz, uint16_t ms);   /* single UI beep */
/* Notes of the shell's are on: a beep, a notice, a chime, a run, the rests between them too. From any task:
 * what plays on the buzzer only while nothing else does (piezo_voice.cpp) asks here. */
bool shell_sounding(void);
/* The detection sounds (det_sound_core.h, played by feedback.cpp): caught (a threat's arpeggio climbs
 * higher), the heartbeat while it is heard, lost when nothing is left. */
void shell_sound_arrive(bool threat);
void shell_sound_beat(void);
void shell_sound_lost(void);
#include "ouispy_exp.h"
void shell_sound_cat(uint8_t cat);
#if OUISPY_EXP_CUSTOM_ALERT_TONES
struct RbNote;
void shell_sound_tone(uint8_t toneIdx);
bool shell_sound_seq(const RbNote *notes, uint8_t count);
#endif
/* A run of n tones (n <= 96) of step_ms each, at full volume (the sound key's frames, skey_link.cpp):
 * each step starts at its own time from the run's start, so the last ends within the timer's latency
 * of n x step_ms, where notes timed one from the other drift by that latency each. The buzzer is the
 * run's until it ends: a beep meanwhile is dropped, the tracker's beat waits. A new pitch changes only
 * the timer's divider (no rasp between tones); the pin goes back on the buzzer's channel at any step a
 * mode let go of it. hz is copied. False: a run is still playing (or nothing to play). shell_tones_stop:
 * a run cut short, quiet when it returns. */
bool shell_tones(const uint16_t *hz, int n, uint16_t step_ms);
bool shell_tones_busy(void);
void shell_tones_stop(void);
/* The motion tracker's beat on the buzzer (tracker_core.h), on a timer of its own so it keeps time however
 * the screen draws: on while a tracker is on view (tracker_view.cpp); each frame, whether someone is there,
 * the tone's pitch and how often it comes for the nearest (over the radar's range), and whether it may sound (the caller minds the Buzzer switch and the
 * tracker's own); the time since its last knock, for the wave that goes out on it. */
void shell_tracker_sound(bool on);
void shell_tracker_contact(bool contact, uint16_t tone_hz, uint32_t every_us, bool audible);
uint32_t shell_tracker_since_knock_ms(void);

#if defined(RB_DOOM) && RB_DOOM
/* A game on the screen (DOOM, app_doom.cpp).
 * The buttons and the glass: while on, both are the game's own (doom_ctl.h says what each press and touch
 * means to it: nothing is held back to see whether a second one follows). So meanwhile the top one twice turns
 * no lights off, the bottom one twice does not leave, both together do not go to the main menu, the top one
 * held 5 s does not restart the board, and no swipe or double tap leaves either. They are the shell's again
 * while the pairing PIN's box is up or the screen is off, and from the moment the game lets go. Returns where
 * it all is kept for the game to read; stays there for good. (Its sound: app_doom_sound.h.) */
struct doom_inputs;
struct doom_inputs *shell_game_buttons(bool on);
/* What waits on the C5's link now, in the middle of a pass: a picture takes 25 ms and more to the glass, and the moves
 * of the others in a match are not to wait for it. From the loop's task, outside a packet's own handling. */
void shell_link_look(void);
#endif

/* The smooth font's data (font_aa_data.h, its one copy here), for drawing code of its own
 * (tracker_core.c): its pixels, each size's offset into them, the sizes it has. */
void shell_font_aa(const uint8_t **px, const uint32_t **off, int *smin, int *smax);
bool shell_proximity(void);                  /* proximity beeper flag */
void shell_set_proximity(bool on);

/* Link service state (updated no matter which app runs). */
extern uint8_t  shell_info[LINK_INFO_LEN];   /* last INFO from the receiver */
extern bool     shell_have_info;
extern uint32_t shell_info_ms;               /* when it arrived */
extern uint16_t *shell_fb;                   /* IMG_W x IMG_H RGB565, the latest whole frame (it moves: never kept) */
extern uint32_t shell_last_frame_ms;         /* when the last frame was completed */
extern uint32_t shell_last_good_ms;          /* when the last valid packet arrived */
extern uint32_t shell_link_heard_ms;         /* the same, untouched by the rate follower (which sets
                                               * shell_last_good_ms to judge the link afresh): how long
                                               * the C5 has really said nothing (sdr_link.cpp's probe) */
extern uint32_t shell_link_errors;           /* crc errors + undecodable rows */
uint32_t shell_link_crc_errors(void);        /* the link's packets with a bad CRC since the start (bytes lost on the way) */

void shell_link_command(uint8_t cmd, uint8_t arg);
uint8_t  shell_picture_mode(void);
int      shell_tuned_channel(void);
unsigned shell_info_mhz(void);
void     shell_channel_text(char *out, size_t n);       /* "R6 5843" of the tuned channel */
unsigned shell_channel_nominal_mhz(int idx);
const char *shell_error_text(uint8_t e);

/* Carrier level of the locked channel, 0..1 (the proximity beeper's); <0
 * without video. */
float shell_signal_level(void);

/* The receiver for the phone app (fpv_service.cpp): the `fpv ...` console
 * verbs (rest = what follows "fpv"; always answers OK/ERR), and the packet
 * hooks the link service calls. */
bool shell_fpv_command(const char *rest);
void fpv_on_packet(uint8_t type, uint8_t a, uint8_t b, const uint8_t *p, int len);
void fpv_on_info(void);
/* Video found / lost on the C5's 5.8 GHz receiver, for LIVE: 0 = newest. */
struct FpvEvent { uint32_t ms; bool lock; char ch[3]; uint16_t mhz; uint8_t level; };
uint32_t fpv_event_seq(void);
bool fpv_event_get(int i, FpvEvent *out);

/* True once for each INFO received, oldest first, with shell_info set to that one while it is
 * looked at (a pass can bring several): an app loops on it in its tick to react to every
 * change of the receiver's state (a survey's channels, a lock). Called until false, it leaves
 * shell_info at the newest. Ones that waited over a second behind a newer one are passed by. */
bool shell_info_fresh(void);
/* True when a frame was completed since the last read (flag clears); shell_fb holds it whole. */
bool shell_frame_fresh(void);
/* The C5 link as the loop took it in, for `fpv linkstat`: counts since the start, but ring_most,
 * the most that waited in the UART's buffer at a pass's start since the last call. */
typedef struct {
    uint32_t bytes;          /* taken in */
    uint32_t crc_errors;     /* packets that failed their CRC (bytes lost or garbled on the way) */
    uint32_t bad_rows;       /* rows that would not decode */
    uint32_t rows;           /* rows decoded into the picture */
    uint32_t frames;         /* whole frames */
    uint32_t ring_most;      /* bytes */
    uint32_t ring_full;      /* passes that found the buffer an eighth from overflowing */
} shell_link_stats_t;
void shell_link_stats(shell_link_stats_t *out);
/* `fpv linkread one`: the board's own packets one 4 KB read a pass, as before the link was read
 * whole (a bench A/B; the default, all that waited, is `fpv linkread all`). */
void shell_link_read_one(bool on);
bool shell_link_reading_one(void);

/* Background work that runs on every shell loop pass, whichever app is
 * active (weak, empty by default; Unified Blue's running mode lives here).
 * Keep it short: the C5 link is drained in the same loop. */
void shell_service_tick(void);

/* Send one link packet to the C5 (link_proto.h framing; payload up to
 * LINK_PAYLOAD_MAX bytes). Blocks while the UART's TX buffer is full. */
void shell_inject_touch(int ev, int x, int y);   /* USB testing: uitap / uiswipe */
/* USB testing (uipinch): two fingers on a level line through x, y, read in
 * place of the controller's reports (the same touch_poll a finger goes
 * through): one lands, the second joins, they move px apart (in) or px
 * together (out), about 0.3 s in all, then they lift. False while a touch
 * is down or a pinch is still running. */
bool shell_inject_pinch(int x, int y, bool in, int px);
/* USB testing (uidrag): one finger from (x0, y0) to (x1, y1) over about 0.25 s, then lifted, as
 * the controller would report it: a drag, a swipe, a pull from the top. False while a touch is on. */
bool shell_inject_drag(int x0, int y0, int x1, int y1);
void shell_home(void);                          /* USB testing: uiopen home */
/* Apps opened and the main menu shown so far (shell_launch, home): a menu row whose action
 * changed it opened something else (SETTINGS > ABOUT), and the menu leaves the screen to that. */
uint32_t shell_screen_seq(void);
/* USB testing (uibtn): the top (0) or bottom (1) button pressed as a finger would, through
 * the same debounce and gestures: kind 0 a press, 1 two presses, 2 held for ms. False while
 * one is still running. */
bool shell_inject_button(int which, int kind, int ms);
/* The backlight's brightness, 0 (100 %) .. SHELL_BRIGHT_LEVELS - 1 (12 %), and BATTERY SAVE (the screen
 * 25 % at most, the front and back lights off; scans and notices as they were). Both kept. */
#define SHELL_BRIGHT_LEVELS 5
int shell_bright(void);
int shell_bright_pct(void);                  /* the backlight now, % (BATTERY SAVE counted) */
void shell_set_bright(int level);
bool shell_batt_save(void);
void shell_set_batt_save(bool on);
/* The screen off (backlight and panel) or on again: the top button held on the main menu
 * (BTN_SCREEN_MS) turns it off, held again turns it on. While it is off the touch screen and
 * every other press do nothing; the radios, the log and the phone carry on. */
void shell_screen_set(bool on);
bool shell_screen_on(void);
void shell_link_send(uint8_t type, uint8_t a, uint8_t b, const uint8_t *payload, int len);

/* The C5 link handed to another protocol (sdr_link.cpp: ESP-SDR's command lines at
 * its own baud rate, SDR.md). While a sink is set, every byte from the C5 goes to it
 * instead of the packet parser, the shell sends no link packets of its own
 * (shell_link_send and shell_link_command drop them) and leaves the baud rate alone.
 * NULL gives the link back at the link's own rate. */
typedef void (*shell_link_sink_t)(const uint8_t *data, int n);
void shell_link_divert(shell_link_sink_t sink, uint32_t baud);
bool shell_link_diverted(void);
/* The link's rate held for ms: a C5 restart the S3 asked for (c5_ota.cpp) prints its ROM
 * banner at 115200, garbage at the link's rate, and the rate follower switched away from the
 * one the new image speaks, then back a few seconds later. */
void shell_link_hold_rate(uint32_t ms);
void shell_link_raw(const uint8_t *data, int n);   /* to the C5 as they are; only while diverted */
/* The diverted link read by its new owner's own task (sdr_link.cpp's): the loop stops reading it
 * until the next shell_link_divert (which always starts with the loop reading). shell_link_read:
 * that task's read, whatever has come (up to n bytes), waiting up to wait_ms for the first. */
void shell_link_self_read(bool on);
int shell_link_read(uint8_t *buf, int n, uint32_t wait_ms);
/* Called in every loop pass right after the link's bytes are taken (and their packets handled), before the
 * pass's other work, while an app is active: what came in them to the screen at once (SENSORS: a thermal
 * camera's newest picture). The app sets it as it opens and clears it (NULL) as it closes. */
void shell_link_hook(void (*fn)(void));

/* A LINK_T_OTA_ACK answer from the C5 (link_ota.h; weak, ignored by
 * default; oui_mesh/src/c5_ota.cpp relays C5 firmware updates). */
void shell_link_ota_ack(uint8_t a, uint8_t b, const uint8_t *p, int len);

/* A LINK_T_TALK packet from the C5 (link_proto.h: what it heard on TALK's channel, its state; weak,
 * ignored by default; talk.cpp takes them). Called from the shell loop. */
void shell_link_talk(uint8_t a, uint8_t b, const uint8_t *p, int len);

/* A LINK_T_LINE text line from the C5 (kind = LINK_LINE_*), not NUL
 * terminated (weak, ignored by default). Called from the shell loop. */
void shell_link_line(uint8_t kind, const char *text, int len);

/* The app the shell opens after bring-up (registry index). */
#ifndef SHELL_BOOT_APP
#define SHELL_BOOT_APP 0
#endif

/* Shell bring-up and the main loop (called from setup(); never returns). */
void shell_clock_load(void);
void shell_init(void);
void shell_run(void);
