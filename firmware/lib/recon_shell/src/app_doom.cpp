/**
 * app_doom.cpp - DOOM, the game (id Software, 1993; PureDOOM by Daivuk, lib/doom), as a module: MODULES >
 * DOOM, after FREEDRIVER. Only in a build with RB_DOOM (env recon_doom: lib/doom/README.md).
 *
 * The game file is on the card, in a folder named doom: doom1.wad, the free shareware one, or doom.wad or
 * doom2.wad (the fullest first). DOOM has the screen down to the bottom bar, which stays as on every screen.
 * Missing, cut short or no card: a screen says what goes where, and CHECK AGAIN looks again.
 *
 * Every opening asks first how the Recon is going to be held: standing on its BOTTOM (USR1) or lying on its
 * BACK (USR2), a button or a touch. The game loads behind the question, so it is there with the answer: DOOM's
 * title, its main menu up, as DOOM starts. The game as it was left is the first line of LOAD GAME.
 *
 * Playing it (doom_ctl.h; READ THIS! in DOOM's menu says it any time):
 *
 *     tilt            turn and walk, the further the faster, from how the Recon was held as play began
 *     USR1            open a door, a switch; held, the tilt steps sideways
 *     USR2            shoot, at once and for as long as it is held; held 2 s with no fight on, whether to quit
 *     a swipe         left, right: the weapon; up: the map; down: DOOM's menu
 *     USR1 or a finger held 2 s: DOOM's main menu, from a menu the one before it, from the first one back to
 *                     the game or, with none on, out of DOOM; 4 s: out of DOOM from anywhere, the game saved
 *     in its menus    USR1 up, USR2 down, held half a second: pick. Or a finger: what it touches is highlighted,
 *                     and picked after half a second
 *
 * (USR1 the upper button, USR2 the lower, whichever way up the screen is.) While DOOM is on the screen the
 * two and the glass are its own (shell_game_buttons): USR1 twice is two doors, not the lights off, USR2 twice
 * two shots, not the way out, and USR1 held is no restart. Whatever else the Recon does goes on: what it finds
 * rolls in on the bottom bar, and its toasts come up over that, as on every screen. A tap on either asks whether
 * to leave the game for the module that has it: a drone's SKY SPY, a camera's FLOCK, and so on (k_to).
 *
 * It is heard, felt and seen: its own music and recordings on the beeper (app_doom_sound.h; DOOM's SOUND VOLUME
 * menu, SETTINGS > BUZZER), the motor for shots, hits, blasts, by how near they are (doom_feel.h); the front
 * light is the room's the player is in, and what happens there over it; the back light the health.
 *
 * NEW GAME has DEATHMATCH and CO-OP too: two to four Recons that have that page up find each other by themselves and
 * play together over the C5's radio (app_doom_air.h; doom_net.h says how).
 *
 * Leaving keeps the game: whichever way out, it is saved on the card as it stands (/sd/doom/doom1/).
 *
 * How it runs. The engine has a task of its own on core 0, at the loop's priority, so the radios go first;
 * the loop only sends finished pictures to the panel (20 to 25 ms for a whole one, the rows that changed)
 * and reads the buttons. Closed, it takes nothing but flash: its variables (384 KB, doom_window.h), its heap
 * (up to 1.7 MB), its recordings (550 KB) and its pictures are PSRAM taken as it opens, the MAP's decoded tiles
 * let go for them; 12 KB of internal RAM are its stack and the card's buffer, 18 KB its sound's. All of it goes
 * back when it has saved.
 *
 * Console: `doom` one line, DOOM {...}, since the last `doom`: pictures and tics a second; where a picture's time
 * went (each_ms: the game's tics, its view, a menu over it, waiting for the glass, its rows); the longest tic, draw,
 * push and loop pass; free memory, the tilt, what a tap on the bar is for. While it is played:
 * `doom tilt [dead|turn|walk|turncurve|walkcurve|turntop|walktop VALUE]` what the tilt feels like (doom_ctl.h
 * doom_nums_t; alone: the numbers, and what the sensor says); `doom gamma 0-5` and `doom light 0-6` how bright;
 * `doom low 0|1` half the columns;
 * `doom feel 0|1` the motor and the lights; `doom fx NAME [how far | how hard]` one effect, any time;
 * `doom sound [...]` (app_doom_sound.h), `doom sfx NAME` one of the game file's recordings, while it is open
 * (barexp for DSBAREXP); `doom air [1-11]` a match's radio (app_doom_air.h), its numbers in the `doom` line too: how
 * many play, the tics from a move to its tic, how often it stood still and how long at most, ms. `uiopen app N` opens
 * it as a tap does.
 *
 * WOLFENSTEIN 3D (lib/wolf, RB_WOLF: env recon_games) is played by the same module under a tile of its own: all of the
 * above is how it is held, worked, heard, felt, seen, left and played together, too. What is a game's own is in game_t.
 * Its eight files lie in /sd/wolf3d, where its saves go. One game at a time is open; `doom` is about that one.
 */
#if defined(RB_DOOM) && RB_DOOM

#include "app_doom.h"
#include "app_doom_air.h"
#include "app_doom_sound.h"

#include <ctype.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <esp_heap_caps.h>
#include <esp_random.h>
#include <freertos/semphr.h>

#include "apps.h"
#include "blue_live.h"
#include "det_kind.h"
#include "doom_ctl.h"
#include "doom_feel.h"
#include "doom_port.h"
#include "doom_window.h"
#if defined(RB_WOLF) && RB_WOLF
#include "wolf_port.h"
#endif
#if defined(RB_QUAKE) && RB_QUAKE
#include <esp_ota_ops.h>
#include "mesh_ota.h"
#include "quake_port.h"
#include "quake_window.h"
#include "rb_detlog.h"
#include "rb_wardrive.h"
#endif
#include "feedback.h"
#include "haptic.h"
#include "imu.h"
#include "launcher.h"
#include "map_tiles.h"
#include "game_map_frame.h"
#include "game_alloc.h"
#include "mesh.h"
#include "mode_ctl.h"
#include "rb_capture.h"
#include "rb_dash.h"
#include "rb_mesh.h"
#include "shell.h"
#include "talk.h"
#include "ui_bar.h"
#include "ui_kit.h"

#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console: the phone sees `doom` answer */

#ifndef DOOM_CARD                     /* (the host test's is a folder) */
#define DOOM_CARD  "/sd"
#endif
#define DOOM_DIR   DOOM_CARD "/doom"
static const char *const k_files[] = { "doom2.wad", "doom.wad", "doom1.wad" };

#define STACK      8192              /* internal: the game's own calls 2.8 KB, the card's the rest */
#define IO_N       4096              /* internal: one read or write of the card, the bus held for no longer */
#define SOUND_IN   (18 * 1024)       /* internal: the sound's task, its state and what is on its way out */
#define KEEP_IN    (40 * 1024)       /* internal RAM the radios keep */
#define KEEP_PS    (400 * 1024)      /* PSRAM left for everything else */
#define ZONE_MIN   (900 * 1024)      /* DOOM's heap: a level and its pictures; more is fewer reads off the card */
#define ZONE_MAX   (1700 * 1024)
#define REST_NEEDS (64 * 1024 + 264192 + 64000 + DOOM_W * DOOM_H * 2 + 160 * 1024)   /* its screens, the picture, the directory */
#define SOUNDS_MAX (1500 * 1024)     /* its recordings: 547 KB in the shareware file, the fullest game's 1.2 MB */

#define NEWS_LEN   48                /* what the Recon's bar says, or a toast */
#define NEWS_LATE  1500              /* a tap counts for so long after it has gone, ms */

/* Where a tap on that leads: a firmware's own screen, as its tile opens it, or a module. */
enum { TO_NONE, TO_DRONES, TO_CAMERAS, TO_POLICE, TO_FINDS, TO_NET, TO_SENSORS, TO_TALK };
static const struct { const char *mode; int app; const char *name; } k_to[] = {
    { "", -1, "" }, { "skyspy", -1, "SKY SPY" }, { "flock-wifi", -1, "FLOCK" }, { "axeoff", -1, "AXEOFF" }, { "detector", -1, "DETECTOR" },
    { "", APP_IDX_freedriver, "FREEDRIVER" }, { "", APP_IDX_sensors, "SENSORS" },
    { "", APP_IDX_talk, "TALK" },
};

#define ROWS_AIR   37                /* a match: so many rows of the picture between two looks at the link, 6 ms */
#define GLOW_MS    66                /* the room's light on the LED is said again no sooner than this */

/* What is one game's own. */
typedef struct {
    const char *name;                 /* "DOOM" */
    const char *files, *folder;       /* what is put on the card, and where: for the screen that says so */
    const char *made;                 /* the folder its saves' folder lies in, made with it; NULL: there is none */
    bool (*find)(struct Run *r);      /* its files on the card: path, dir */
    int (*check)(doom_host_t *h, char *name, size_t namelen);          /* DOOM_WAD_* */
    int (*run)(doom_host_t *h);       /* DOOM_LEFT .. */
    size_t zone;                      /* 0: it has a heap of its own size; else all it ever takes */
    const doom_window_t *big;         /* it wants all there is: zone is the least, the window its own, the flash's spare slot with it */
    uint32_t stack;
    uint16_t loads;                   /* KB it reads before its first picture, for LOADING's bar; 0: no bar */
} game_t;
extern const game_t k_doom;

/* A saved game's file, or the settings' (doom_port.c opens one at a time, or two). */
struct Sv {
    int fd;
    bool on, wr, ok;
    uint32_t gen;                     /* the card's mount it is on */
    char path[48];
};

/* One opening of the module: made by the loop, freed by the loop once the task is done with it. */
struct Run {
    doom_host_t h;
    const game_t *g;
    doom_sound_t *sound;              /* NULL: no memory for it */
    doom_air_t *air;                  /* ... for matches */
    SemaphoreHandle_t shown;          /* the picture is on the glass */
    uint8_t *io;
    doom_inputs_t *in;                /* the buttons and the glass (shell.cpp) */
    uint8_t why;                      /* WHY_*: how it went, once done */
    int how;                          /* DOOM_LEFT ... */

    /* the loop tells the task */
    volatile bool leave, hold, recentre;
    volatile bool ours;               /* the buttons and the glass are the game's */
    /* the task tells the loop */
    GameAlloc allocations;
    SemaphoreHandle_t allocLock;
    GameMapFrame mapFrame;
    bool mapEnabled;
    volatile bool fresh;              /* out and rows are a picture for the glass */
    volatile bool done;               /* the task is over; nothing of it touches this any more */
    uint32_t rows[(DOOM_H + 31) / 32];
    portMUX_TYPE lit;                 /* ... the lights: */
    doom_glow_t glow[2];
    doom_flash_t flash[4];            /* a ring: flashPut, flashGot count on */
    volatile uint8_t flashPut, flashGot;
    volatile bool glows;              /* glow is the game's: it has begun */
    doom_glow_t said[2];              /* the loop's: the lights as they are, */
    uint32_t saidMs, flashAt;         /* ... since then, the last flash ... */
    uint16_t flashMs;                 /* ... and how long it takes */

    /* the task's own */
    uint32_t levelStart, levelBytes, levelTick;
    bool levelScreen;
    int wad;
    uint32_t gen, pos, ioAt, ioN;     /* the card's mount, the file's place, what io holds */
    uint32_t napMs;
    Sv sv[4];                         /* two of its saved games, and Quake 2's sounds and music, open all the while */
    doom_tilt_t tilt;
    doom_hands_t hands;
    doom_gate_t gate;                 /* which event has the front light */
    int16_t turn, walk;               /* (for `doom`) */
    float deg[2];
    uint16_t felt;
    uint8_t lastFx, lastPower;
    uint32_t stackFree;               /* (for `doom`) */
    char path[32], dir[24], name[24];
    uint8_t to;                       /* TO_*: what the question on the screen leads to */
    char asks[NEWS_LEN + 80];         /* ... and its words */
#if defined(RB_QUAKE) && RB_QUAKE
    TaskHandle_t helper;              /* the other core's part of a picture (h_help) */
    void (*help)(void *arg);
    void *helpArg;
    int helpIs;                       /* HELP_* */
    TaskHandle_t carder;              /* reads the card meanwhile (h_later) */
    void (*card)(void *arg);          /* ... this; NULL: nothing, it waits */
    volatile bool cardOver;
    SemaphoreHandle_t cardLock;       /* ... and the game's task reads it as well: one of them at a time */
    uint32_t helps, misses;           /* asked, it did not come; for `doom` */
    const esp_partition_t *slot;      /* the flash's spare slot, this game's while it is open (mesh_ota.h) */
    spi_flash_mmap_handle_t slotMap;
#endif
};

enum { V_ASK, V_GAME, V_TELL };
enum { WHY_OK, WHY_NOCARD, WHY_NOFILE, WHY_NOT, WHY_SHORT, WHY_ADDON, WHY_READ, WHY_MEMORY, WHY_STOPPED, WHY_FORMAT, WHY_SLOT };

static Run *s_run;
static const game_t *s_g = &k_doom;   /* the one on the screen, or the last that was */
static bool s_open;                   /* the module is on the screen */
static bool s_mine;                   /* ... and s_run is this opening's (not the last one, still saving) */
static uint8_t s_view;
static uint8_t s_pos;                 /* how it is held, as picked: DOOM_ON_BOTTOM, DOOM_ON_BACK */
static bool s_up;                     /* V_GAME: its first picture is on the glass */
static bool s_again;                  /* the card was mounted again for this opening */
static uint8_t s_why;                 /* V_TELL: WHY_* */
static char s_words[96];              /* ... DOOM's own, or the file's name */
static uint8_t s_gamma = 4, s_light = 3, s_low;      /* `doom gamma`, `doom light`, `doom low`: a small screen, seen by day */
static bool s_feel = true;            /* `doom feel` */
static doom_nums_t s_nums = DOOM_NUMS;               /* `doom tilt` */

/* What a tap on the Recon's bar is for: what it says there, or the toast over it. */
static struct {
    portMUX_TYPE mux;
    char text[NEWS_LEN];
    uint8_t to;                       /* TO_* */
    uint32_t until;                   /* it counts until then; 0: nothing was there */
    uint32_t toast;                   /* a toast is up until then */
} s_news = { portMUX_INITIALIZER_UNLOCKED, "", TO_NONE, 0, 0 };

/* for `doom`: counted from one `doom` to the next, but the least free stack, the last game's */
static uint32_t s_stack;
static struct {
    uint32_t since, frames, tics, pushed;
    uint32_t push_us, pass_us, last_us;
} s_perf;

/* ---------------------------------------------------- what the game calls (its task) */

static void *game_alloc(Run *r, size_t n, uint32_t caps)
{
    xSemaphoreTake(r->allocLock, portMAX_DELAY);
    void *p = r->allocations.take(n, caps);
    xSemaphoreGive(r->allocLock);
    return p;
}

static void *h_mem(void *c, size_t n)
{
    Run *r = (Run *)c;
    void *p = game_alloc(r, n, MALLOC_CAP_SPIRAM);
    /* no one piece as big as the heap was to be: a smaller one (the port reads h.zone after this) */
    const size_t least = r->g->big ? 1536 * 1024 : ZONE_MIN;      /* (Quake 2 takes a second piece with it) */
    while (!p && n == r->h.zone && n >= least + 65536) {
        r->h.zone = n -= 65536;
        p = game_alloc(r, n, MALLOC_CAP_SPIRAM);
    }
    return p;
}

static void h_free(void *c, void *p) {
    Run *r = (Run *)c;
    xSemaphoreTake(r->allocLock, portMAX_DELAY);
    r->allocations.drop(p);
    xSemaphoreGive(r->allocLock);
}

/* The core's idle task, and anything of this priority, has a turn: at least this often while the card is
 * read on end (the task watchdog looks at it). */
static void breathe(Run *r, uint32_t ms)
{
    if (millis() - r->napMs < ms) return;
    vTaskDelay(1);
    r->napMs = millis();
}

/* The game file still open on the card as it is mounted now? Held: the bus lock. A card mounted again took
 * the open file with it (its number may be another file's by now, so it is not closed): opened again, if it
 * is the same one. */
static bool wad_here(Run *r)
{
    if (r->gen == map_sd_gen()) return r->wad >= 0;
    r->gen = map_sd_gen();
    r->pos = r->ioN = 0;
    r->wad = open(r->path, O_RDONLY);
    struct stat st;
    if (r->wad >= 0 && fstat(r->wad, &st) == 0 && (uint32_t)st.st_size == r->h.wad_size) return true;
    if (r->wad >= 0) close(r->wad);
    r->wad = -1;
    return false;
}

/* Whole sectors into io (the card's DMA has to have internal RAM), then on to where they go. */
static bool wad_read(Run *r, uint32_t off, void *to, uint32_t n)
{
    uint8_t *d = (uint8_t *)to;
    int bad = 0;
    while (n) {
        if (off >= r->ioAt && off < r->ioAt + r->ioN) {
            uint32_t k = r->ioAt + r->ioN - off;
            if (k > n) k = n;
            memcpy(d, r->io + (off - r->ioAt), k);
            off += k, d += k, n -= k;
            continue;
        }
        const uint32_t at = off & ~511u;
        uint32_t want = (off - at + n + 511) & ~511u;
        if (want > IO_N) want = IO_N;
        if (want > r->h.wad_size - at) want = r->h.wad_size - at;
        r->ioN = 0;
        shell_spi_lock();
        bool ok = wad_here(r);
        if (ok && r->pos != at) ok = lseek(r->wad, (off_t)at, SEEK_SET) == (off_t)at;
        const int got = ok ? (int)read(r->wad, r->io, want) : -1;
        shell_spi_unlock();
        if (got != (int)want || off >= at + want) {
            r->pos = ~0u;
            if (++bad == 3 || r->leave) return false;
            vTaskDelay(pdMS_TO_TICKS(40));       /* a card that missed one: again */
            continue;
        }
        r->pos = at + want;
        r->ioAt = at;
        r->ioN = want;
        breathe(r, 60);
    }
    return true;
}

/* The card, when the game's task and the one behind it (h_later) both read it: one at a time, they share io. The one
 * behind rests after each piece: the screen is on the same wires, and its next rows go first. */
struct CardTurn {
    Run *r;
    explicit CardTurn(Run *run) : r(run)
    {
#if defined(RB_QUAKE) && RB_QUAKE
        if (r->h.later) xSemaphoreTake(r->cardLock, portMAX_DELAY);
#endif
    }
    ~CardTurn()
    {
#if defined(RB_QUAKE) && RB_QUAKE
        if (!r->h.later) return;
        xSemaphoreGive(r->cardLock);
        if (xTaskGetCurrentTaskHandle() == r->carder) vTaskDelay(pdMS_TO_TICKS(6));
#endif
    }
};

static bool h_wad_read(void *c, uint32_t off, void *to, uint32_t n)
{
    CardTurn turn((Run *)c);
    return wad_read((Run *)c, off, to, n);
}

/* A file is written beside the old one and takes its place once all of it is on the card: name.ds~ while it
 * is written, name.ds! when it is whole, then name.dsg. Power cut anywhere in between, one of the last two
 * is there. */
static char *beside(char *t, const char *path, char last)
{
    strcpy(t, path);
    t[strlen(t) - 1] = last;
    return t;
}

static bool sv_here(const Sv *f) { return f->gen == map_sd_gen(); }      /* (held: the bus lock) */

static void *h_open(void *c, const char *name, bool write)
{
    Run *r = (Run *)c;
    Sv *f = nullptr;
    for (Sv &v : r->sv) if (!f && !v.on) f = &v;
    char t[sizeof f->path];
    if (!f || strlen(r->dir) + 1 + strlen(name) >= sizeof f->path) return nullptr;
    snprintf(f->path, sizeof f->path, "%s/%s", r->dir, name);
    shell_spi_lock();
    f->gen = map_sd_gen();
    if (write) {
        if (r->g->made) mkdir(r->g->made, 0775);
        mkdir(r->dir, 0775);
        f->fd = open(beside(t, f->path, '~'), O_WRONLY | O_CREAT | O_TRUNC, 0664);
    } else {
        f->fd = open(f->path, O_RDONLY);
        if (f->fd < 0) f->fd = open(beside(t, f->path, '!'), O_RDONLY);
    }
    shell_spi_unlock();
    if (f->fd < 0) return nullptr;
    f->on = f->ok = true;
    f->wr = write;
    return f;
}

static int h_size(void *, void *p)
{
    Sv *f = (Sv *)p;
    struct stat st;
    shell_spi_lock();
    const bool ok = sv_here(f) && fstat(f->fd, &st) == 0;
    shell_spi_unlock();
    return ok ? (int)st.st_size : 0;
}

static bool h_seek(void *, void *p, int off)
{
    Sv *f = (Sv *)p;
    shell_spi_lock();
    const bool ok = sv_here(f) && lseek(f->fd, off, SEEK_SET) == off;
    shell_spi_unlock();
    return ok;
}

static int moved(Run *r, Sv *f, uint8_t *to, const uint8_t *from, int n)
{
    int done = 0;
    r->ioN = 0;                                  /* io is this file's now */
    while (done < n) {
        int k = n - done < IO_N ? n - done : IO_N, got = -1;
        if (from) memcpy(r->io, from + done, (size_t)k);
        shell_spi_lock();
        if (sv_here(f)) got = from ? (int)write(f->fd, r->io, (size_t)k) : (int)read(f->fd, r->io, (size_t)k);
        shell_spi_unlock();
        if (got <= 0) break;
        if (to) memcpy(to + done, r->io, (size_t)got);
        done += got;
        breathe(r, 60);
        if (got < k) break;
    }
    if (from && done < n) f->ok = false;
    return done;
}
static int h_read(void *c, void *f, void *to, int n) { CardTurn turn((Run *)c); return moved((Run *)c, (Sv *)f, (uint8_t *)to, nullptr, n); }
static int h_write(void *c, void *f, const void *from, int n) { CardTurn turn((Run *)c); return moved((Run *)c, (Sv *)f, nullptr, (const uint8_t *)from, n); }

static bool h_close(void *, void *p)
{
    Sv *f = (Sv *)p;
    char a[sizeof f->path], b[sizeof f->path];
    beside(a, f->path, '~');
    beside(b, f->path, '!');
    shell_spi_lock();
    const bool there = sv_here(f);
    bool ok = f->ok && there;
    if (there && close(f->fd) != 0) ok = false;      /* (what FATFS still held is written here) */
    shell_spi_unlock();
    f->on = false;
    if (!f->wr || !there) return ok;
    shell_spi_lock();
    if (ok) {
        unlink(b);
        ok = rename(a, b) == 0;
    }
    if (!ok) unlink(a);
    shell_spi_unlock();
    if (!ok) return false;
    shell_spi_lock();
    unlink(f->path);
    ok = rename(b, f->path) == 0;
    shell_spi_unlock();
    return ok;
}

static uint32_t h_ms(void *) { return millis(); }
static uint32_t h_us(void *) { return micros(); }
static void h_nap(void *c, uint32_t ms)
{
    Run *r = (Run *)c;
    const TickType_t t = pdMS_TO_TICKS(ms);
    vTaskDelay(t ? t : 1);
    r->napMs = millis();
    if (!(r->h.frames & 63)) r->stackFree = uxTaskGetStackHighWaterMark(nullptr);
}

static void h_centre(void *c)
{
    Run *r = (Run *)c;
    float up[3];
    imu_up(up);
    r->tilt.flipped = shell_flipped();
    doom_tilt_centre(&r->tilt, up);
}

static int h_want(void *c)
{
    Run *r = (Run *)c;
    if (r->leave) return DOOM_LEAVE;
    if (r->hold) return DOOM_HOLD;
    if (r->recentre) {                           /* the PIN's box was over it, the screen was off */
        r->recentre = false;
        h_centre(c);
    }
    return DOOM_GO;
}

static bool news_on(uint32_t now) { const uint32_t until = s_news.until; return until && (int32_t)(until - now) > 0; }

static void h_pad(void *c, int at, int line, doom_pad_t *p)
{
    Run *r = (Run *)c;
    if (!r->ours) {                              /* until its first picture is up the buttons are still the shell's: what is there is the last game's */
        memset(p, 0, sizeof *p);
        p->x = p->y = -1;
        return;
    }
    doom_nums_t k = s_nums;
    int16_t turn, walk;
    float up[3];
    doom_tilt_sense(&k, r->h.sense);
    if (shell_flipped() != r->tilt.flipped) h_centre(c);       /* turned round from the phone */
    imu_up(up);
    doom_tilt_read(&r->tilt, &k, up, &turn, &walk, r->deg);
    const uint32_t now = millis();
    doom_hands_read(&r->hands, r->in, at, line, turn, news_on(now), now, p);
    doom_pad_tilt(p, turn, walk);
    r->turn = turn;
    r->walk = walk;
}

/* Something happened in the game: the motor at once, the front light through the loop (the link's sender). */
static void h_fx(void *c, int fx, int how, doom_rgb_t tint)
{
    Run *r = (Run *)c;
    const int power = doom_fx_power(fx, how);
    doom_buzz_t b;
    doom_flash_t f;
    if (!s_feel || power <= 0) return;
    r->felt++;
    r->lastFx = (uint8_t)fx;
    r->lastPower = (uint8_t)power;
    if (doom_fx_buzz(fx, power, &b)) haptic_game_buzz(&b);
    if (!doom_fx_flash(fx, power, tint, &f) || !doom_flash_gate(&r->gate, fx, millis())) return;
    portENTER_CRITICAL(&r->lit);
    if ((uint8_t)(r->flashPut - r->flashGot) < 4) r->flash[r->flashPut % 4] = f, r->flashPut = (uint8_t)(r->flashPut + 1);
    portEXIT_CRITICAL(&r->lit);
}

static void h_glow(void *c, const doom_glow_t g[2])
{
    Run *r = (Run *)c;
    portENTER_CRITICAL(&r->lit);
    r->glow[0] = g[0];
    r->glow[1] = g[1];
    r->glows = true;
    portEXIT_CRITICAL(&r->lit);
}

// Only the engine reads the world. Neither task waits for the other to finish a map.
static int displayChoice; // 0 normal Glass output, 1 level map, 2 full game
bool app_game_open() { return s_open; }
int app_game_display() {
    if (!s_open) return 0;
    const char *unit = shell_game_display_label();
    if (unit && !strcmp(unit,"LCD") && (displayChoice || !shell_glass_app())) return 1;
    return s_view == V_GAME ? displayChoice : 0;
}
static void level_snapshot(void *ctx, void (*draw)(uint8_t *)) {
    Run *r = (Run *)ctx;
    if (!__atomic_load_n(&r->mapEnabled, __ATOMIC_ACQUIRE)) return;
    r->mapFrame.update(millis(), draw);
}
bool app_game_map(uint8_t *out) {
    Run *r=s_run;
    return s_mine && r && app_game_display()==1 && !r->levelScreen &&
           r->mapFrame.copy(out);
}

static bool h_turn(void *c)
{
    Run *r = (Run *)c;
    if (__atomic_load_n(&r->mapEnabled, __ATOMIC_ACQUIRE)) r->mapFrame.turn(millis());
    while (__atomic_load_n(&r->fresh, __ATOMIC_ACQUIRE)) {
        if (r->leave) return false;
        xSemaphoreTake(r->shown, pdMS_TO_TICKS(50));
        r->napMs = millis();
    }
    return true;
}

static void h_show(void *c, const uint32_t *rows)
{
    Run *r = (Run *)c;
    memcpy(r->rows, rows, sizeof r->rows);
    __atomic_store_n(&r->fresh, true, __ATOMIC_RELEASE);
}

/* ------------------------------------------------ a tap on the Recon's bar */

static void news_is(const char *t, uint8_t to, uint32_t until)
{
    portENTER_CRITICAL(&s_news.mux);
    strlcpy(s_news.text, t, sizeof s_news.text);
    s_news.to = to;
    s_news.until = until ? until : 1;
    portEXIT_CRITICAL(&s_news.mux);
}

static uint8_t det_to(void)           /* the newest detection's module */
{
    const DashDet *d = dash_last_alert();
    return !d ? TO_FINDS : blue_live_det_shows("axeoff", *d) ? TO_POLICE : blue_live_det_shows("flock-wifi", *d) ? TO_CAMERAS : TO_FINDS;
}

void app_doom_toast(const char *t, uint32_t ms)
{
    if (!s_open || s_view != V_GAME || !t || !t[0]) return;
    const bool band = (t[0] == '2' || t[0] == '5') && t[1] == 'G';         /* ("5G HIT ...", "5G DRONE ...") */
    s_news.toast = (millis() + ms) | 1;
    news_is(t, band && !strncmp(t + 2, " DRONE ", 7) ? TO_DRONES : band && !strncmp(t + 2, " HIT ", 5) ? det_to()
             : !strncmp(t, "INTERNET WORKS", 14) ? TO_NET : !strncmp(t, "BEAM BROKEN", 11) ? TO_SENSORS
             : strstr(t, " WANTS TO TALK") ? TO_TALK : TO_NONE, s_news.toast + NEWS_LATE);
}

/* What the bar says now (the loop, as it draws it). */
static void news_look(void)
{
    static uint32_t looked;
    const uint32_t now = millis();
    char t[NEWS_LEN];
    if (now - looked < 100) return;
    looked = now;
    if (s_news.toast && (int32_t)(s_news.toast - now) > 0) return;          /* (a toast is over it) */
    s_news.toast = 0;
    const int kind = ui_bar_alert(t, sizeof t);
    if (kind) news_is(t, kind == 1 ? TO_DRONES : kind == 2 ? det_to() : TO_NONE, now + NEWS_LATE);
}

/* The firmware whose screen that is; -1: not in this image, or a module's. */
static int to_mode(uint8_t to)
{
    for (int i = 0; k_to[to].mode[0] && i < blue_mode_count(); ++i)
        if (!strcmp(blue_mode_id(i), k_to[to].mode)) return i;
    return -1;
}

/* The bar was tapped: the question whether to go to the module that has what it says. */
static const char *h_news(void *c)
{
    Run *r = (Run *)c;
    char t[NEWS_LEN];
    portENTER_CRITICAL(&s_news.mux);
    strlcpy(t, s_news.text, sizeof t);
    const uint8_t to = s_news.to;
    portEXIT_CRITICAL(&s_news.mux);
    const int mode = to_mode(to), runs = blue_mode_running();
    if (!news_on(millis()) || (mode < 0 && k_to[to].app < 0)) return nullptr;        /* nothing there, or nowhere to go for it */
    const char *stops = mode >= 0 && runs >= 0 && runs != mode ? blue_mode_name(runs) : nullptr;
    int n = snprintf(r->asks, sizeof r->asks, "%.40s\n\ngo to %s?", t, k_to[to].name);
    if (r->h.playing || stops) n += snprintf(r->asks + n, sizeof r->asks - n, "\n%s", r->h.playing ? "the game is saved" : "");
    if (stops) snprintf(r->asks + n, sizeof r->asks - n, "%s%s stops", r->h.playing ? ", " : "", stops);
    r->to = to;
    return r->asks;
}

static void h_snd_hold(void *c, bool on) { doom_sound_hold(((Run *)c)->sound, on); }

/* ------------------------------------------------ matches with other Recons */

static int h_air(void *c, bool on) { return doom_air_want(((Run *)c)->air, on); }
static void h_send(void *c, const void *p, int n) { doom_air_send(((Run *)c)->air, p, n); }
static int h_recv(void *c, void *p, int cap) { return doom_air_recv(((Run *)c)->air, p, cap); }
static uint32_t h_dice(void *) { return esp_random(); }

/* What the others call this Recon: its own name if a match's page has room for all of it (48 pixels, DOOM's letters are
 * 8, a few of them 9) and DOOM the letters, else its number, as the mesh shows it. */
static void own_name(doom_host_t *h)
{
    uint8_t id[3];
    meshSelfId(id);
    h->id = (uint32_t)id[0] << 16 | id[1] << 8 | id[2];
    String a = rbmesh_alias();
    a.trim();
    int wide = 0;
    for (unsigned i = 0; i < a.length(); ++i) wide += a[i] < ' ' || a[i] > 'z' ? 100 : strchr("MWXmwx@%", a[i]) ? 9 : 8;
    if (wide && wide <= 50) strlcpy(h->name, a.c_str(), sizeof h->name);
    else snprintf(h->name, sizeof h->name, "%06lX", (unsigned long)h->id);
}

/* ------------------------------------------------------------------ the task */

static int doom_check(doom_host_t *h, char *name, size_t namelen) { return doom_wad_check(h, h->out, 32768, name, namelen); }
static int doom_run(doom_host_t *h)
{
    if (!doom_window_open(&k_doom_window)) {
        h->no_memory = true;
        return DOOM_FAILED;
    }
    const int how = doom_port_run(h);
    doom_window_close();
    return how;
}

#if defined(RB_QUAKE) && RB_QUAKE
#define QUAKE_LEAST (2880 * 1024)    /* its arena: every level loads from 2850 KB on (2700 not); more is fewer reads off the card */
static int quake_run(doom_host_t *h)
{
    if (!doom_window_open(&k_quake_window)) {
        h->no_memory = true;
        return DOOM_FAILED;
    }
    Run *const r = (Run *)h->ctx;
    r->hands.sides = true;                                  /* a finger held at a side steps that way (doom_hands_t.sides) */
    const int how = quake_port_run(h);
    r->hands.sides = false;
    doom_window_close();
    return how;
}

/* The spare slot of the flash, where updates land (mesh_ota.cpp): Quake 2 lays there what it only reads. While the flash
 * is erased or written both cores stand still, so it is a piece at a time, and the rest of the Recon has its turn after
 * each. */
static bool h_slot_erase(void *c, uint32_t at, uint32_t n)
{
    Run *r = (Run *)c;
    const uint32_t *p = (const uint32_t *)(const void *)(r->h.slot + at);
    uint32_t i = 0;
    while (i < n / 4 && p[i] == 0xffffffffu) ++i;
    if (i == n / 4) return true;                     /* (empty as it is) */
    const bool ok = esp_partition_erase_range(r->slot, at, n) == ESP_OK;
    vTaskDelay(pdMS_TO_TICKS(n > 4096 ? 40 : 8));
    r->napMs = millis();
    return ok;
}

static bool h_slot_write(void *c, uint32_t at, const void *p, uint32_t n)
{
    Run *r = (Run *)c;
    const bool ok = esp_partition_write(r->slot, at, p, n) == ESP_OK;
    vTaskDelay(pdMS_TO_TICKS(2));
    r->napMs = millis();
    return ok;
}

static void *h_fast(void *c, size_t n)
{
    const uint32_t k = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    return heap_caps_get_free_size(k) >= KEEP_IN + n ? game_alloc((Run *)c, n, k) : nullptr;
}

static void slot_give(Run *r)
{
    if (!r->slot) return;
    if (r->h.slot) spi_flash_munmap(r->slotMap);
    r->h.slot = nullptr;
    r->slot = nullptr;
    otaSlotGive();
}

/* nullptr: it is this game's. Else why not. */
static const char *slot_take(Run *r)
{
    const void *at = nullptr;
    const char *const why = otaSlotTake();
    if (why) return why;
    r->slot = esp_ota_get_next_update_partition(nullptr);
    if (!r->slot || esp_partition_mmap(r->slot, 0, r->slot->size, SPI_FLASH_MMAP_DATA, &at, &r->slotMap) != ESP_OK) {
        r->slot = nullptr;
        otaSlotGive();
        return "NO ROOM IN THE FLASH";
    }
    doom_host_t *h = &r->h;
    h->slot = (const uint8_t *)at;
    h->slot_size = r->slot->size;
    h->slot_erase = h_slot_erase;
    h->slot_write = h_slot_write;
    h->fast = h_fast;
    h->fast_free = h_free;
    return nullptr;
}
#endif

static uint8_t play(Run *r)
{
    static const uint8_t k[] = { WHY_OK, WHY_NOT, WHY_SHORT, WHY_ADDON, WHY_READ };      /* DOOM_WAD_* */
    const int w = r->g->check(&r->h, r->name, sizeof r->name);
    if (w != DOOM_WAD_OK) return k[w];
    memset(r->h.out, 0, DOOM_W * DOOM_H * 2);
    r->how = r->g->run(&r->h);
    if (r->how != DOOM_FAILED) return WHY_OK;
    return r->h.no_memory ? WHY_MEMORY : r->h.card_failed ? WHY_READ : WHY_STOPPED;
}

#if defined(RB_QUAKE) && RB_QUAKE
/* The loop's core helps the game's with a picture, a millisecond or a few at a time: over the loop, under what makes the
 * sound and reads the glass. If one of those has the core just then, the game does the work alone (HELP_ASKED is taken
 * back), and only waits for what has been begun there. */
enum { HELP_NONE, HELP_ASKED, HELP_ON, HELP_OVER };

static void helper(void *arg)
{
    Run *r = (Run *)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        int is = HELP_ASKED;
        if (__atomic_compare_exchange_n(&r->helpIs, &is, HELP_ON, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            r->help(r->helpArg);
            __atomic_store_n(&r->helpIs, HELP_NONE, __ATOMIC_RELEASE);
        } else if (is == HELP_OVER) break;
    }
    __atomic_store_n(&r->helpIs, HELP_NONE, __ATOMIC_RELEASE);
    vTaskDelete(nullptr);
}

static bool h_help(void *c, void (*fn)(void *), void *arg)
{
    Run *r = (Run *)c;
    r->help = fn;
    r->helpArg = arg;
    ++r->helps;
    __atomic_store_n(&r->helpIs, HELP_ASKED, __ATOMIC_RELEASE);
    xTaskNotifyGive(r->helper);
    return true;
}

static bool h_helped(void *c)
{
    Run *r = (Run *)c;
    int is = HELP_ASKED;
    if (__atomic_compare_exchange_n(&r->helpIs, &is, HELP_NONE, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) { ++r->misses; return false; }
    const int64_t t0 = esp_timer_get_time();
    while (__atomic_load_n(&r->helpIs, __ATOMIC_ACQUIRE) != HELP_NONE)
        if (esp_timer_get_time() - t0 > 3000) vTaskDelay(1);
    return true;
}

/* The card in the background: beside the loop, as it is most of the time only the card that is waited for. */
static void carder(void *arg)
{
    Run *r = (Run *)arg;
    while (!r->cardOver) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        void (*const fn)(void *) = r->card;
        if (!fn) continue;
        r->card = nullptr;
        fn(nullptr);
    }
    r->cardOver = false;
    vTaskDelete(nullptr);
}

static bool h_later(void *c, void (*fn)(void *), void *)
{
    Run *r = (Run *)c;
    r->card = fn;
    xTaskNotifyGive(r->carder);
    return true;
}

static void helper_start(Run *r)
{
    if (xTaskCreatePinnedToCore(helper, "doomhelp", 3072, r, 2, &r->helper, 1) != pdPASS) { r->helper = nullptr; return; }
    r->h.help = h_help;
    r->h.helped = h_helped;
    if (!(r->cardLock = xSemaphoreCreateMutex())) return;
    if (xTaskCreatePinnedToCore(carder, "doomcard", 3584, r, 1, &r->carder, 1) != pdPASS) { r->carder = nullptr; return; }
    r->h.later = h_later;
}

static void helper_stop(Run *r)       /* (the game has seen to it that neither has anything to do) */
{
    if (r->carder) {
        r->cardOver = true;
        xTaskNotifyGive(r->carder);
        while (r->cardOver) vTaskDelay(1);
    }
    if (!r->helper) return;
    __atomic_store_n(&r->helpIs, HELP_OVER, __ATOMIC_RELEASE);
    xTaskNotifyGive(r->helper);
    while (__atomic_load_n(&r->helpIs, __ATOMIC_ACQUIRE) != HELP_NONE) vTaskDelay(1);
}
#endif

static void task(void *arg)
{
    Run *r = (Run *)arg;
    r->napMs = millis();
#if defined(RB_QUAKE) && RB_QUAKE
    if (r->g->big) helper_start(r);
#endif
    r->why = play(r);
#if defined(RB_QUAKE) && RB_QUAKE
    helper_stop(r);
#endif
    shell_spi_lock();
    if (r->wad >= 0 && r->gen == map_sd_gen()) close(r->wad);
    shell_spi_unlock();
    // Interrupted writes must not replace a good save.
    for (Sv &f : r->sv) if (f.on) { f.ok = false; h_close(r, &f); }
    if (r->sound) doom_sound_stop(r->sound);
    r->stackFree = uxTaskGetStackHighWaterMark(nullptr);
    __atomic_store_n(&r->done, true, __ATOMIC_RELEASE);
    vTaskDelete(nullptr);
}

/* ------------------------------------------------------------------ opening it (the loop) */

static bool is_done(const Run *r) { return __atomic_load_n(&r->done, __ATOMIC_ACQUIRE); }

static void run_free(Run *r)
{
    if (!r) return;
#if defined(RB_QUAKE) && RB_QUAKE
    slot_give(r);
#endif
    doom_sound_free(r->sound);
    doom_air_free(r->air);
    r->allocations.drain();
    if (r->allocLock) vSemaphoreDelete(r->allocLock);
    heap_caps_free(r->h.out);
    heap_caps_free(r->io);
    if (r->shown) vSemaphoreDelete(r->shown);
#if defined(RB_QUAKE) && RB_QUAKE
    if (r->cardLock) vSemaphoreDelete(r->cardLock);
#endif
    heap_caps_free(r);
}

/* Mounted again, as the card log's own `log mount`: not while a capture or a download has it. */
static bool card_again(void)
{
    if (!rb_cap_on() && !modectl_card_busy() && !map_dl_active()) map_sd_remount();
    return map_sd_ready();
}

/* The game file: in the folder named doom, or at the top of the card. */
static bool find_file(Run *r)
{
    struct stat st;
    for (const char *dir : { DOOM_DIR, DOOM_CARD })
        for (const char *f : k_files) {
            snprintf(r->path, sizeof r->path, "%s/%s", dir, f);
            shell_spi_lock();
            r->gen = map_sd_gen();
            r->wad = stat(r->path, &st) == 0 && S_ISREG(st.st_mode) ? open(r->path, O_RDONLY) : -1;
            shell_spi_unlock();
            if (r->wad < 0) continue;
            r->h.wad_size = (uint32_t)st.st_size;
            snprintf(r->dir, sizeof r->dir, DOOM_DIR "/%s", f);
            r->dir[strlen(r->dir) - 4] = 0;          /* its saved games: /sd/doom/doom1 */
            return true;
        }
    return false;
}

const game_t k_doom = { "DOOM", "DOOM1.WAD", "DOOM", DOOM_DIR, find_file, doom_check, doom_run, 0, nullptr, STACK };

#if defined(RB_WOLF) && RB_WOLF
/* Wolfenstein 3D's: a folder with its eight files. */
static bool find_wolf(Run *r)
{
    struct stat st;
    for (const char *dir : { DOOM_CARD "/wolf3d", DOOM_CARD "/wolf", DOOM_CARD "/wolf3dsw", DOOM_CARD }) {
        snprintf(r->path, sizeof r->path, "%s/%s", dir, "GAMEMAPS.WL1");
        shell_spi_lock();
        r->gen = map_sd_gen();
        const bool here = stat(r->path, &st) == 0 && S_ISREG(st.st_mode);
        shell_spi_unlock();
        if (!here) continue;
        strlcpy(r->dir, dir, sizeof r->dir);
        return true;
    }
    return false;
}
static const game_t k_wolf = { "WOLFENSTEIN 3D", "THE *.WL1 FILES", "WOLF3D", nullptr, find_wolf, wolf_files_check, wolf_port_run, 1700 * 1024, nullptr, STACK };
#endif

#if defined(RB_QUAKE) && RB_QUAKE
/* Quake 2's: the free demo's one big file, in a folder of its own. */
static bool find_quake(Run *r)
{
    struct stat st;
    for (const char *dir : { DOOM_CARD "/quake2", DOOM_CARD "/quake2/baseq2", DOOM_CARD "/baseq2", DOOM_CARD }) {
        snprintf(r->path, sizeof r->path, "%s/pak0.pak", dir);
        shell_spi_lock();
        r->gen = map_sd_gen();
        r->wad = stat(r->path, &st) == 0 && S_ISREG(st.st_mode) ? open(r->path, O_RDONLY) : -1;
        shell_spi_unlock();
        if (r->wad < 0) continue;
        r->h.wad_size = (uint32_t)st.st_size;
        strlcpy(r->dir, DOOM_CARD "/quake2", sizeof r->dir);          /* its saved games beside it */
        return true;
    }
    return false;
}
#define QUAKE_MOST  (4400 * 1024)
#define QUAKE_KEEP  (800 * 1024)     /* PSRAM left for everything else */
static const game_t k_quake = { "QUAKE 2", "PAK0.PAK", "QUAKE2", nullptr, find_quake, quake_file_check, quake_run, QUAKE_LEAST, &k_quake_window, 12 * 1024, 2850 };
#endif

/* No card to read from: what is wrong, by the word the Recon has for it. */
static uint8_t why_card(void)
{
    const char *s = map_sd_state();
    return strstr(s, "FAT32") ? WHY_FORMAT : strstr(s, "NOT READY") ? WHY_READ : WHY_NOCARD;
}

static uint8_t start(void)
{
    const uint32_t STACK_N = s_g->stack;
    const size_t in = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (in < KEEP_IN + STACK_N + IO_N + 1024 || heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < STACK_N + 2048)
        return WHY_MEMORY;
    Run *r = (Run *)heap_caps_calloc(1, sizeof *r, MALLOC_CAP_SPIRAM);
    if (!r) return WHY_MEMORY;
    r->wad = -1;
    r->g = s_g;
    bool found = map_sd_ready() && r->g->find(r);
    if (!found && !s_again) {                        /* the card put in, or the file put on it, since it was mounted? */
        s_again = true;
        found = card_again() && r->g->find(r);
    }
    if (!found) {
        run_free(r);
        return map_sd_ready() ? WHY_NOFILE : why_card();
    }

    const size_t ps = heap_caps_get_free_size(MALLOC_CAP_SPIRAM), need = doom_window_size(&k_doom_window) + REST_NEEDS;
    size_t zone = ps > need + KEEP_PS ? ps - need - KEEP_PS : 0;
    if (zone > ZONE_MAX) zone = ZONE_MAX;
    if (zone < ZONE_MIN && ps > need + ZONE_MIN + KEEP_PS / 4) zone = ZONE_MIN;
    if (r->g->zone) zone = ps > r->g->zone + DOOM_W * DOOM_H * 2 + KEEP_PS ? r->g->zone : 0;
    const size_t least = r->g->zone ? r->g->zone : ZONE_MIN;
#if defined(RB_QUAKE) && RB_QUAKE
    if (r->g->big) {
        const size_t own = doom_window_size(r->g->big) + 65536 + DOOM_W * DOOM_H * 2 + 64 * 1024;    /* ... its directory, files, the link */
        zone = ps > own + QUAKE_KEEP ? (ps - own - QUAKE_KEEP) & ~4095u : 0;
        if (zone > QUAKE_MOST) zone = QUAKE_MOST;
        if (zone < least && ps > own + least + QUAKE_KEEP / 2) zone = least;
        const char *const why = zone < least ? nullptr : slot_take(r);
        if (why) {
            strlcpy(s_words, why, sizeof s_words);
            shell_spi_lock();
            if (r->gen == map_sd_gen()) close(r->wad);
            shell_spi_unlock();
            run_free(r);
            return WHY_SLOT;
        }
    }
#endif
    const size_t rest = ps > need + zone + KEEP_PS ? ps - need - zone - KEEP_PS : 0;
    r->h.out = (uint16_t *)heap_caps_calloc(DOOM_W * DOOM_H, 2, MALLOC_CAP_SPIRAM);
    r->io = (uint8_t *)heap_caps_malloc(IO_N, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    r->allocLock = xSemaphoreCreateMutex();
    r->shown = xSemaphoreCreateBinary();
    if (zone >= least && r->h.out && r->io && r->shown && r->allocLock) {
        doom_host_t *h = &r->h;
        h->ctx = r;
        h->mem = h_mem;
        h->mem_free = h_free;
        h->zone = r->g->zone && !r->g->big ? 0 : zone;
        h->wad_read = h_wad_read;
        h->open = h_open;
        h->size = h_size;
        h->seek = h_seek;
        h->read = h_read;
        h->write = h_write;
        h->close = h_close;
        h->ms = h_ms;
        h->us = h_us;
        h->nap = h_nap;
        h->want = h_want;
        h->pad = h_pad;
        h->centre = h_centre;
        h->turn = h_turn;
        h->show = h_show;
        h->level_map = level_snapshot;
        h->news = h_news;
        h->fx = h_fx;
        h->glow = h_glow;
        h->gamma = s_gamma;
        h->light = s_light;
        h->low = s_low;
        h->sense = 5;
        r->lit = portMUX_INITIALIZER_UNLOCKED;
        r->in = shell_game_buttons(false);
        r->hold = true;                              /* it loads, and waits to be told how it is held */
        if (in >= KEEP_IN + STACK_N + IO_N + 1024 + SOUND_IN && (r->sound = doom_sound_start())) {
            h->snd = doom_sound_snd(r->sound);
            h->snd_hold = h_snd_hold;
            h->sounds = rest < SOUNDS_MAX ? rest : SOUNDS_MAX;
        }
        if ((r->air = doom_air_start())) {
            h->air = h_air;
            h->send = h_send;
            h->recv = h_recv;
            h->dice = h_dice;
            own_name(h);
        }
        memset(&s_perf, 0, sizeof s_perf);
        s_perf.since = millis();
        if (xTaskCreatePinnedToCore(task, "doom", STACK_N, r, 1, nullptr, 0) == pdPASS) {
            s_run = r;
            return WHY_OK;
        }
        if (r->sound) doom_sound_stop(r->sound);
    }
    shell_spi_lock();
    if (r->wad >= 0 && r->gen == map_sd_gen()) close(r->wad);
    shell_spi_unlock();
    run_free(r);
    return WHY_MEMORY;
}

/* ------------------------------------------------------------------ the screen that says why not */

#define BTN_W 204
#define BTN_H UI_TH
#define BTN_X ((LCD_W - BTN_W) / 2)
#define BTN_Y (UI_BAR_Y - BTN_H)

static void tell_draw(void)
{
    ui_canvas_t *c = ui_screen();
    char a[64] = "", b[64] = "";
    const char *t = "", *f = s_words[0] ? s_words : s_g->files;
    switch (s_why) {
    case WHY_NOCARD:
        t = "NO CARD IN THE RECON";
        snprintf(a, sizeof a, "PUT %s ON A MICROSD CARD,", s_g->files);
        snprintf(b, sizeof b, "IN A FOLDER NAMED %s", s_g->folder);
        break;
    case WHY_FORMAT:
        t = "CARD NOT FAT32";
        strcpy(a, "FORMAT IT AS FAT32, THEN PUT");
        snprintf(b, sizeof b, "%s IN A FOLDER NAMED %s", s_g->files, s_g->folder);
        break;
    case WHY_NOFILE:
        t = s_g == &k_doom || s_g->big ? "THE GAME FILE IS MISSING" : "THE GAME FILES ARE MISSING";
        snprintf(a, sizeof a, "COPY %s TO THE CARD,", s_g->files);
        snprintf(b, sizeof b, "INTO A FOLDER NAMED %s", s_g->folder);
        break;
    case WHY_NOT:
        t = s_g == &k_doom ? "NOT A DOOM GAME FILE" : s_g->big ? "NOT QUAKE 2'S GAME FILE" : "NOT THE FREE EPISODE'S FILE";
        snprintf(a, sizeof a, "%s IS SOMETHING ELSE.", f);
        strcpy(b, "COPY THE REAL ONE TO THE CARD");
        break;
    case WHY_SHORT:
        t = "THE GAME FILE IS CUT OFF";
        snprintf(a, sizeof a, "PART OF %s IS MISSING.", f);
        strcpy(b, "COPY IT TO THE CARD AGAIN");
        break;
    case WHY_ADDON:
        if (s_g->big) {
            t = "THIS IS THE FULL GAME";
            strcpy(a, "ONLY THE FREE DEMO'S PAK0.PAK");
            strcpy(b, "FITS IN THE RECON");
            break;
        }
        t = "ONLY AN ADD-ON";
        snprintf(a, sizeof a, "%s IS NOT THE GAME ITSELF.", f);
        strcpy(b, "COPY THE REAL ONE TO THE CARD");
        break;
    case WHY_READ:
        t = "THE CARD DOES NOT ANSWER";
        strcpy(a, "PUSH THE CARD IN AGAIN,");
        strcpy(b, "THEN CHECK AGAIN");
        break;
    case WHY_SLOT:                                   /* (mesh_ota.cpp's words) */
        t = s_words;
        strcpy(a, "THE GAME USES THE SAME ROOM.");
        strcpy(b, "TRY AGAIN IN A MINUTE");
        break;
    case WHY_MEMORY:
        t = "NOT ENOUGH FREE MEMORY";
        strcpy(a, "STOP WHAT ELSE RUNS, OR RESTART");
        strcpy(b, "THE RECON, THEN OPEN IT AGAIN");
        break;
    default:
        t = s_g == &k_doom ? "DOOM STOPPED" : "THE GAME STOPPED";
        break;
    }
    uc_fill(c, 0, 0, c->w, c->h, C_BLACK);
    ui_header(c, s_g->name, "", "", C_DIM);
    uc_text_c(c, 0, LCD_W, 27, t, ui_fit(t, LCD_W - 2 * UI_SAFE_X, 3), C_TITLE);
    if (s_why == WHY_STOPPED) ui_text_box(c, UI_SAFE_X, 48, LCD_W - 2 * UI_SAFE_X, 32, s_words, 2, C_WHITE);
    else {
        uc_text_c(c, 0, LCD_W, 51, a, 2, C_WHITE);
        uc_text_c(c, 0, LCD_W, 66, b, 2, C_WHITE);
    }
    ui_button(c, BTN_X, BTN_Y, BTN_W, BTN_H, UI_SEL, s_why == WHY_MEMORY || s_why == WHY_STOPPED || s_why == WHY_SLOT ? "TRY AGAIN" : "CHECK AGAIN",
              C_TITLE, nullptr, C_ACCENT);
    ui_push_all();
}

static void tell(uint8_t why, const char *words)
{
    s_view = V_TELL;
    s_why = why;
    if (words != s_words) strlcpy(s_words, words ? words : "", sizeof s_words);
    for (char *p = s_words; *p; ++p) *p = (char)toupper((unsigned char)*p);
    shell_game_buttons(false);
    tell_draw();
}

/* ------------------------------------------------------------------ how it will be held */

#define ASK_W  ((LCD_W - 2 * UI_SAFE_X - 8) / 2)
#define ASK_Y  20
#define ASK_H  77
#define ASK_X(i) (UI_SAFE_X + (i) * (ASK_W + 8))

/* The Recon, 60 x 34 from x, y: on its bottom edge with the screen to the player, or flat, the screen up. */
static void pose_draw(ui_canvas_t *c, int x, int y, int pos)
{
    uc_line(c, x, y + 33, x + 59, y + 33, 1, C_DIM);                           /* the table */
    if (pos == DOOM_ON_BOTTOM) {
        uc_line(c, x + 20, y, x + 20, y + 6, 2, C_ACCENT);                     /* its antennas */
        uc_line(c, x + 38, y, x + 38, y + 6, 2, C_ACCENT);
        uc_frame(c, x + 16, y + 7, 28, 25, 2, C_ACCENT);
        uc_fill(c, x + 20, y + 11, 20, 9, C_TITLE);                            /* its screen */
        return;
    }
    uc_line(c, x + 20, y + 6, x + 22, y + 11, 2, C_ACCENT);
    uc_line(c, x + 38, y + 6, x + 36, y + 11, 2, C_ACCENT);
    for (int i = 0; i < 9; ++i) {                                              /* the screen, its far half */
        const int in = 12 - i * 2 / 3;
        uc_fill(c, x + in + 5, y + 14 + i, 50 - 2 * in, 1, C_TITLE);
    }
    uc_line(c, x + 13, y + 12, x + 45, y + 12, 2, C_ACCENT);
    uc_line(c, x + 12, y + 12, x + 3, y + 27, 2, C_ACCENT);
    uc_line(c, x + 46, y + 12, x + 55, y + 27, 2, C_ACCENT);
    uc_fill(c, x + 3, y + 27, 54, 5, C_ACCENT);                                /* its near edge */
}

static const char *displayPicker;
static bool lcdPicker() { return displayPicker && !strcmp(displayPicker,"LCD"); }
static bool availableChoice(int choice) {
    return !lcdPicker() || choice == 1 || (choice == 0 && shell_glass_app());
}
static void ask_draw(void)
{
    static const char *const word[] = { "BOTTOM", "BACK" }, *const key[] = { "USR1", "USR2" };
    const char *const how[] = { s_g->big ? "USR1 JUMPS, USR2 SHOOTS" : "USR1 OPENS, USR2 SHOOTS", s_g == &k_doom ? "SWIPE: WEAPON, UP: MAP, DOWN: MENU" : "SWIPE: WEAPON, DOWN: MENU", "HOLD USR1 2 SEC: BACK, 4 SEC: EXIT" };
    ui_canvas_t *c = ui_screen();
    uc_fill(c, 0, 0, c->w, c->h, C_BLACK);
    ui_header(c, s_g->name, "HOW WILL YOU HOLD IT?", "", C_DIM);
    for (int i = 0; i < 2; ++i) {
        const int x = ASK_X(i);
        ui_button_block(c, x, ASK_Y, ASK_W, ASK_H, UI_SEL);
        uc_text(c, x + 10, ASK_Y + 16, key[i], 2, C_ACCENT);
        pose_draw(c, x + ASK_W - 72, ASK_Y + 7, i == 0 ? DOOM_ON_BOTTOM : DOOM_ON_BACK);
        uc_text_c(c, x, ASK_W, ASK_Y + ASK_H - 28, word[i], 3, C_TITLE);
    }
    if (displayPicker) {
        const char *labels[]={shell_glass_app() ? "PINNED" : "DEFAULT","MAP","MIRROR"};
        uc_text_c(c,0,LCD_W,100,how[0],2,C_WHITE);
        uc_text(c,4,125,displayPicker,2,C_DIM);
        for (int i=0;i<3;i++) {
            if (!availableChoice(i)) continue;
            int x=68+i*84;
            ui_block(c,x,116,82,29,i==displayChoice ? UI_LIVE : UI_NORMAL);
            uc_text_c(c,x,82,125,labels[i],2,i==displayChoice?C_ACCENT:C_WHITE);
        }
    } else for (int i = 0; i < 3; ++i) uc_text_c(c, 0, LCD_W, ASK_Y + ASK_H + 3 + i * 15, how[i], 2, C_WHITE);
    ui_push_all();
}

/* From the answer to the game's first picture: LOADING, and how far it is. The card it loads from is on the screen's
 * wires, so it is drawn again only where the bar has moved. The first time Quake 2 is opened its models, walls and
 * sounds are laid out first. r NULL: just begun. */
static void load_draw(const Run *r)
{
    static int was;                  /* what is on the glass: the bar's step, 1000 more while it is laid out */
    const uint16_t of = r ? r->h.lays : 0;
    int at = 0;
    char t[16];
    if (of) at = 100 * r->h.laid / of;
    else if (r && s_g->loads) at = (int)(r->h.read_bytes / 1024 * 100 / s_g->loads);
    at = (at > 99 ? 99 : at) / 3 * 3;
    const int now = at + (of ? 1000 : 0);
    if (r && (now == was || (!of && was < 1000 && now < was))) return;
    was = now;
    ui_canvas_t *c = ui_screen();
    const int x = UI_SAFE_X + 4, w = LCD_W - 2 * x;
    uc_fill(c, 0, 0, c->w, c->h, C_BLACK);
    ui_header(c, s_g->name, "", "", C_DIM);
    uc_text_c(c, 0, LCD_W, 34, of ? "GETTING IT READY" : "LOADING", 3, C_TITLE);
    if (of) uc_text_c(c, 0, LCD_W, 60, "ONLY THE FIRST TIME", 2, C_WHITE);
    if (of || s_g->loads) {
        uc_frame(c, x, 84, w, 18, 2, C_ACCENT);
        uc_fill(c, x + 4, 88, (w - 8) * at / 100, 10, C_TITLE);
        snprintf(t, sizeof t, "%d%%", at);
        uc_text_c(c, 0, LCD_W, 110, t, 3, C_TITLE);
    }
    ui_push_all();
}

// Draw the steel surround once. The SD card shares the panel bus.
static void quake_plate(ui_canvas_t *c)
{
    const auto ink = rgb565_swapped(9, 8, 8), edge = rgb565_swapped(124, 112, 90);
    uc_fill(c, 0, 0, LCD_W, UI_BAR_Y, ink);
    uint32_t grain = 73;
    for (int y = 5; y < 142; ++y) {
        const int inset = 6 + (y < 16 ? 16 - y : y > 130 ? y - 130 : 0);
        for (int x = inset; x < LCD_W - inset; ++x) {
            grain = grain * 1664525u + 1013904223u;
            int v = 56 - y / 6 + (grain >> 28) + (y % 3 == 0 ? 4 : 0);
            if (x <= inset + 1 || y <= 6) v += 58;
            else if (x >= LCD_W - inset - 2 || y >= 140) v = 21;
            c->px[y * LCD_W + x] = rgb565_swapped(v + 4, v, v - 6);
        }
    }
    for (int x : {22, 297}) for (int y : {20, 126}) {
        uc_ring(c, x, y + 1, 6, -1, edge);
        uc_ring(c, x, y, 6, -1, ink);
        uc_ring(c, x, y, 4, -1, edge);
        uc_line(c, x - 2, y + 2, x + 2, y - 2, 2, ink);
    }
    for (int x : {40, 218}) for (int i = 0; i < 3; ++i) {
        uc_fill(c, x, 18 + 5*i, 62, 3, edge);
        uc_fill(c, x, 17 + 5*i, 62, 3, ink);
    }
    uc_text_c(c, 0, LCD_W, 17, "QUAKE II", 3, ink);
    uc_text_c(c, 0, LCD_W, 15, "QUAKE II", 3, rgb565_swapped(242, 192, 129));
    uc_frame(c, 17, 37, 286, 74, 2, edge);
    uc_fill(c, 17, 36, 286, 73, ink);
    uc_frame(c, 20, 39, 280, 67, 1, rgb565_swapped(95, 54, 27));
    // A bevel on the lettering, with a burnt-orange lower edge.
    uc_text_c(c, 0, LCD_W, 49, "LOADING", 7, rgb565_swapped(119, 39, 9));
    uc_text_c(c, 0, LCD_W, 45, "LOADING", 7, rgb565_swapped(255, 225, 152));
    uc_text_c(c, 0, LCD_W, 47, "LOADING", 7, rgb565_swapped(245, 123, 29));
}

// A travelling light indicates activity. Maps vary too much for a percentage.
static void quake_scan(ui_canvas_t *c, uint32_t tick, uint32_t kb)
{
    const int phase = tick % 42;
    const int pos = phase < 22 ? phase : 42 - phase;
    for (int i = 0; i < 22; ++i) {
        const int d = abs(i - pos);
        const int a = d > 3 ? 0 : 4 - d;
        uc_fill(c, 29 + i*12, 93, 10, 6, rgb565_swapped(55 + 50*a, 28 + 36*a, 13 + 12*a));
    }
    char t[40];
    snprintf(t, sizeof t, "MAP   %lu KB    %lu SEC", (unsigned long)kb, (unsigned long)(tick / 8));
    uc_fill(c, 42, 115, 236, 18, rgb565_swapped(21, 19, 16));
    uc_text_c(c, 0, LCD_W, 118, t, 2, rgb565_swapped(233, 204, 157));
}

static void level_draw(Run *r)
{
    const uint32_t now = millis();
    if (!r->levelScreen) {
        r->levelScreen = true;
        r->levelStart = now;
        r->levelBytes = r->h.read_bytes;
        r->levelTick = ~0u;
    }
    const uint32_t tick = (now - r->levelStart) / 125;
    if (tick == r->levelTick) return;
    const bool first = r->levelTick == ~0u;
    r->levelTick = tick;
    ui_canvas_t *c = ui_screen();
    if (first) quake_plate(c);
    quake_scan(c, tick, (r->h.read_bytes - r->levelBytes) / 1024);
    if (first) ui_push_all();
    else ui_push(29, 93, 262, 40);
}

/* Both lights burn, as on the game's title. */
static void burn(void)
{
    const doom_vitals_t l = { true, false, 0, 0, { 0, 0, 0 } };
    doom_glow_t g[2];
    doom_vitals_glow(&l, g);
    feedback_game(g);
}

/* The game goes on from here: picked, and this opening's. */
static void go(void)
{
    float up[3];
    imu_up(up);
    s_run->tilt.pos = s_pos;                         /* (its task waits, and looks at none of this) */
    s_run->tilt.flipped = shell_flipped();
    doom_tilt_centre(&s_run->tilt, up);
    __atomic_store_n(&s_run->mapEnabled,app_game_display()==1,__ATOMIC_RELEASE);
    s_run->hold = false;
}

static void picked(uint8_t pos)
{
    s_pos = pos;
    s_view = V_GAME;
    s_up = false;
    shell_beep(1400, 30);
    load_draw(nullptr);
    if (s_mine) go();
}

/* ------------------------------------------------------------------ the module (the loop) */

/* Behind the question, a step a pass: the last game's end (it may still be saving), the map's tiles let go,
 * then the card and the game itself. */
static void opening(void)
{
    if (s_run) return;                               /* app_doom_pass clears it */
    if (!map_tiles_let_go()) return;
#if defined(RB_QUAKE) && RB_QUAKE
    if (s_g->big) wdLogLend(true), detlogLend(true); /* (start()'s run_free .. app_doom_pass: and back) */
#endif
    const uint8_t why = start();
    if (why != WHY_OK) {
        tell(why, why == WHY_SLOT ? s_words : nullptr);
        return;
    }
    s_mine = true;
    if (s_view == V_GAME) go();
}

static void ask(void)
{
    s_view = V_ASK;
    s_mine = s_up = false;
    ask_draw();
}

static void open_game(const game_t *g)
{
    if (!s_open || s_g != g) {
        displayPicker=shell_game_display_label();
        displayChoice=displayPicker && !shell_glass_app() && (lcdPicker() || shell_glass_mode()==0) ? 1 : 0;
        s_g = g;
        s_open = true;
        s_again = false;
        ask();
    } else if (s_view == V_TELL) tell_draw();
    else if (s_view == V_ASK) ask_draw();
    else if (!s_up) load_draw(nullptr);
    else if (s_run->levelScreen) { s_run->levelTick = ~0u; level_draw(s_run); }
    else shell_lcd_blit(0, 0, DOOM_W, DOOM_H, s_run->h.out, DOOM_W);         /* something was drawn over it (the PIN's box) */
}

static void enter(void) { open_game(&k_doom); }

static void leave(void)
{
    s_open = false;
    shell_game_buttons(false);
    haptic_game_stop();
    if (!s_mine || !s_run) return;
    if (s_run->sound) doom_sound_off(s_run->sound, true);
    s_run->leave = true;                             /* it saves now, on its own task; app_doom_pass sees the end */
    xSemaphoreGive(s_run->shown);
}

/* Rows of its picture to the glass. In a match a part at a time, 6 ms each, and after each what the radio has heard by
 * then: the others' moves do not wait for the rest of the picture. */
static void rows_out(const Run *r, int y, int n)
{
    const bool air = doom_air_has();
    for (int k; n > 0; y += k, n -= k) {
        k = air && n > ROWS_AIR ? ROWS_AIR : n;
        shell_lcd_blit(0, y, DOOM_W, k, r->h.out + y * DOOM_W, DOOM_W);
        if (air) shell_link_look();
    }
}

static void push(Run *r)
{
    const uint32_t t0 = micros();
    if (!s_up) {
        static bool told;
        s_up = true;
        shell_game_buttons(true);
        r->ours = true;
        rows_out(r, 0, DOOM_H);
        if (!imu_ok()) shell_toast("NO MOTION SENSOR: NO STEERING", C_RED, 5000);
        else if (!rbmesh_buzzer_on() && !told) told = true, shell_toast("NO SOUND: THE BUZZER IS OFF", C_YELLOW, 4000);
    } else {
        for (int y = 0; y < DOOM_H;) {
            if (!(r->rows[y >> 5] >> (y & 31) & 1)) { ++y; continue; }
            int last = y;
            for (int e = y + 1; e < DOOM_H && e - last <= 3; ++e)        /* a row or two between go along */
                if (r->rows[e >> 5] >> (e & 31) & 1) last = e;
            rows_out(r, y, last - y + 1);
            y = last + 1;
        }
    }
    const uint32_t us = micros() - t0;
    if (us > s_perf.push_us) s_perf.push_us = us;
    s_perf.pushed++;
}

/* The game's lights, as its task left them: what both show from now on, and an event's flash in front. The
 * room's own light there gives way to the flash, so that one is in its colour, and comes back as it goes. */
static void lights(Run *r)
{
    doom_glow_t g[2];
    doom_flash_t f;
    bool flash = false;
    const uint32_t now = millis();
    portENTER_CRITICAL(&r->lit);
    const bool begun = r->glows;
    g[0] = r->glow[0];
    g[1] = r->glow[1];
    if (r->flashGot != r->flashPut) f = r->flash[r->flashGot % 4], r->flashGot = (uint8_t)(r->flashGot + 1), flash = true;
    portEXIT_CRITICAL(&r->lit);
    if (!s_feel) return;
    if (!begun) {
        burn();
        return;
    }
    if (flash) r->flashAt = now, r->flashMs = f.ms;
    if (g[0].pat == DOOM_G_SOLID) g[0].a = doom_room_under(g[0].a, now - r->flashAt, r->flashMs);
    if (flash || !r->saidMs || now - r->saidMs >= GLOW_MS) memcpy(r->said, g, sizeof g), r->saidMs = now ? now : 1;
    feedback_game(r->said);
    if (flash) feedback_game_flash(&f);
}

static void tick(void)
{
    const char *unit = shell_game_display_label();
    if (s_view == V_ASK && (unit != displayPicker || !availableChoice(displayChoice))) {
        displayPicker = unit;
        if (!availableChoice(displayChoice)) displayChoice = 1;
        ask_draw();
    }
    if (s_view != V_TELL && !s_mine) opening();
    if (s_view == V_ASK) burn();
    if (s_view != V_GAME || !s_mine || !s_run) return;
    __atomic_store_n(&s_run->mapEnabled,app_game_display()==1,__ATOMIC_RELEASE);
    Run *r = s_run;
    const uint32_t us = micros();
    if (s_perf.last_us && us - s_perf.last_us > s_perf.pass_us) s_perf.pass_us = us - s_perf.last_us;
    s_perf.last_us = us;
    shell_hurry();                                   /* what can wait lets the pictures go first */
    const bool hold = !shell_screen_on() || ui_overlay_shown(UI_OV_PIN);
    if (r->hold && !hold) r->recentre = true;
    r->hold = hold;
    if (r->sound) doom_sound_off(r->sound, hold);
    news_look();
    lights(r);
    const bool loading = s_g->big && r->h.state == DOOM_ST_LOADING;
    if (!s_up) load_draw(r);
    else if (loading && !hold) level_draw(r);
    if (!__atomic_load_n(&r->fresh, __ATOMIC_ACQUIRE)) return;
    // Always acknowledge the frame, including the engine's blank loading plaque.
    if (!loading) {
        if (r->levelScreen) {
            // Dirty rows are relative to the previous game picture, not the loading screen.
            memset(r->rows, 0xff, sizeof r->rows);
            r->levelScreen = false;
        }
        push(r);
    }
    __atomic_store_n(&r->fresh, false, __ATOMIC_RELEASE);
    xSemaphoreGive(r->shown);
}

static void try_again(void)
{
    shell_beep(1400, 30);
    s_again = false;
    if (s_why != WHY_MEMORY && s_why != WHY_STOPPED && s_why != WHY_SLOT) {
        s_again = true;
        card_again();                                /* the card may have been out */
    }
    ask();
}

static bool touch(touch_event_t ev, int x, int y)
{
    const bool tap = ev == TOUCH_TAP || ev == TOUCH_HOLD;
    if (s_view == V_TELL && tap && y >= BTN_Y - 8) try_again();
    else if (s_view==V_ASK && displayPicker && tap && y>=114 && y<147 && x>=68 && x<320) {
        if (!availableChoice((x-68)/84)) return true;
        displayChoice=(x-68)/84;
        ask_draw();
    }
    else if (s_view == V_ASK && tap && y >= ASK_Y - 6 && y < ASK_Y + ASK_H + 6) picked(x < LCD_W / 2 ? DOOM_ON_BOTTOM : DOOM_ON_BACK);
    return true;
}

static bool s_out;                                   /* a message was held away: app_doom_pass says so */

static bool button(int btn, bool long_press)
{
    if (s_view == V_TELL && btn == 0 && long_press) s_out = true;   /* USR1 held leaves DOOM, with no game too */
    else if (s_view == V_TELL && btn == 0) try_again();
    else if (s_view == V_ASK && !long_press) picked(btn == 0 ? DOOM_ON_BOTTOM : DOOM_ON_BACK);
    return true;
}

/* A finger resting on the glass is nothing while DOOM is played (it goes back on every other screen). */
static bool holds_now(void) { return s_view != V_TELL; }

/* The bar was tapped, and yes: there. */
static bool go_there(uint8_t to)
{
    const int mode = to_mode(to);
    if (mode >= 0) blue_open(mode);
    else if (k_to[to].app >= 0) {
        shell_launch(k_to[to].app);
    }
    return mode >= 0 || k_to[to].app >= 0;
}

bool app_doom_pass(void)
{
    if (s_out) {
        s_out = false;
        return s_open && s_view == V_TELL;
    }
    Run *r = s_run;
#if defined(RB_QUAKE) && RB_QUAKE
    if (!r) wdLogLend(false), detlogLend(false);
#endif
    if (!r) return false;
    doom_air_tick(millis());
    if (!is_done(r)) return false;
    s_run = nullptr;
    const bool here = s_open && s_mine, quit = r->how == DOOM_QUIT && r->why == WHY_OK;
    s_stack = r->stackFree;
    if (here) s_mine = false;
    if (r->h.save_failed) shell_toast("THE GAME COULD NOT SAVE ON THE CARD", C_RED, 4000);
    char words[96];
    const char *said = strncmp(r->h.why, "Error: ", 7) ? r->h.why : r->h.why + 7;
    strlcpy(words, r->why == WHY_STOPPED ? said : r->g == &k_doom || r->why == WHY_OK ? strrchr(r->path, '/') + 1 : r->name, sizeof words);
    const uint8_t why = r->why, to = r->how == DOOM_THERE ? r->to : TO_NONE;
    run_free(r);
    if (!here) return false;
    if (why != WHY_OK) tell(why, words);
    else if (to) return !go_there(to);
    return quit;
}

const App k_app_doom = { "DOOM", enter, leave, tick, touch, button, false, true, holds_now, nullptr };
#if defined(RB_WOLF) && RB_WOLF
static void enter_wolf(void) { open_game(&k_wolf); }
const App k_app_wolf = { "WOLFENSTEIN 3D", enter_wolf, leave, tick, touch, button, false, true, holds_now, nullptr };
#endif

#if defined(RB_QUAKE) && RB_QUAKE
static void enter_quake(void) { open_game(&k_quake); }
const App k_app_quake = { "QUAKE 2", enter_quake, leave, tick, touch, button, false, true, holds_now, nullptr };
#endif

/* ------------------------------------------------------------------ the console */

static const struct { const char *name; float doom_nums_t::*at; float lo, hi; } k_nums[] = {
    { "dead", &doom_nums_t::dead, 0, 15 }, { "turn", &doom_nums_t::turn, 5, 80 }, { "walk", &doom_nums_t::walk, 5, 80 },
    { "turncurve", &doom_nums_t::turnCurve, 0.5f, 4 }, { "walkcurve", &doom_nums_t::walkCurve, 0.5f, 4 },
    { "turntop", &doom_nums_t::turnTop, 20, 250 }, { "walktop", &doom_nums_t::walkTop, 20, 250 },
};

static bool tilt_console(const char *t)
{
    char name[16] = "";
    float v = 0, up[3];
    const int n = sscanf(t, "%15s %f", name, &v);
    for (const auto &k : k_nums)
        if (n == 2 && !strcmp(name, k.name) && v >= k.lo && v <= k.hi) {
            s_nums.*k.at = v;
            name[0] = 0;
        }
    if (name[0]) {
        Serial.println("ERR usage: doom tilt [dead|turn|walk|turncurve|walkcurve|turntop|walktop VALUE]");
        return true;
    }
    Run *r = s_run;
    imu_up(up);
    Serial.printf("DOOM TILT {");
    for (const auto &k : k_nums) Serial.printf("\"%s\":%.1f,", k.name, s_nums.*k.at);
    Serial.printf("\"pos\":\"%s\",\"up\":[%.2f,%.2f,%.2f],\"flipped\":%d", s_pos == DOOM_ON_BACK ? "back" : "bottom", up[0], up[1], up[2],
                  shell_flipped() ? 1 : 0);
    if (r) Serial.printf(",\"sense\":%u,\"middle\":[%.1f,%.1f],\"off\":[%.1f,%.1f],\"turn\":%d,\"walk\":%d", r->h.sense, r->tilt.roll0,
                         r->tilt.pitch0, r->deg[0], r->deg[1], r->turn, r->walk);
    Serial.println("}");
    return true;
}

static bool fx_console(const char *t)
{
    char name[16] = "";
    int how = -1;
    sscanf(t, "%15s %d", name, &how);
    const int fx = doom_fx_find(name);
    if (!fx) {
        Serial.print("ERR usage: doom fx NAME [how far, how hard]:");
        for (int i = 1; doom_fx_name(i); ++i) Serial.printf(" %s", doom_fx_name(i));
        Serial.println();
        return true;
    }
    const int power = how < 0 ? 255 : doom_fx_power(fx, how);
    doom_buzz_t b = {};
    doom_flash_t f = {};
    const bool buzz = doom_fx_buzz(fx, power, &b), flash = doom_fx_flash(fx, power, doom_rgb_t{}, &f);
    if (buzz) haptic_game_buzz(&b);
    if (flash) feedback_game_flash(&f);
    Serial.printf("OK doom fx %s strength %d buzz %u for %u + %u ms, light %s %u,%u,%u %u ms\n", name, power, b.duty, b.hold, b.fade,
                  flash ? "on" : "none", f.a.r, f.a.g, f.a.b, f.ms);
    return true;
}

bool doom_console(const String &rest)
{
    unsigned v;
    const char *t = rest.c_str();
    if (!strncmp(t, "tilt", 4) && (!t[4] || t[4] == ' ')) return tilt_console(t + 4);
#if defined(RB_QUAKE) && RB_QUAKE
    if (!strncmp(t, "q ", 2)) {       /* a line for Quake 2's own console */
        if (!s_run || !s_run->helper || __atomic_load_n(&s_run->h.lined, __ATOMIC_ACQUIRE)) { Serial.println("DOOM not now"); return true; }
        strlcpy(s_run->h.line, t + 2, sizeof s_run->h.line);
        __atomic_store_n(&s_run->h.lined, true, __ATOMIC_RELEASE);
        return true;
    }
#endif
    if (!strncmp(t, "fx", 2) && (!t[2] || t[2] == ' ')) return fx_console(t + 2);
    if (!strncmp(t, "sound", 5) && (!t[5] || t[5] == ' ')) {
        if (!doom_sound_console(s_run ? s_run->sound : nullptr, t + 5))
            Serial.println("ERR usage: doom sound [0|1 | low HZ | note DB | gain DB | push DB | duck PERCENT]");
        return true;
    }
    if (!strncmp(t, "air", 3) && (!t[3] || t[3] == ' ')) {
        if (!doom_air_console(t + 3)) Serial.println("ERR usage: doom air [1-11]");
        return true;
    }
    if (!strncmp(t, "sfx ", 4)) {
        if (s_run && s_run->sound && !s_run->h.says) {
            strlcpy(s_run->h.say, t + 4, sizeof s_run->h.say);
            s_run->h.says = true;
            Serial.printf("OK doom sfx %s\n", s_run->h.say);
        } else Serial.println("ERR doom sfx: DOOM is not open, or has no sound");
        return true;
    }
    Run *r = s_run;
    doom_host_t *const on = r && !is_done(r) ? &r->h : nullptr;
    if (sscanf(t, "gamma %u", &v) == 1 && v <= 5) {
        s_gamma = (uint8_t)v;
        if (on) on->gamma = s_gamma;
    } else if (sscanf(t, "light %u", &v) == 1 && v <= 6) {
        s_light = (uint8_t)v;
        if (on) on->light = s_light;
    } else if (sscanf(t, "low %u", &v) == 1 && v <= 1) {
        s_low = (uint8_t)v;
        if (on) on->low = s_low;
    }
    else if (sscanf(t, "feel %u", &v) == 1 && v <= 1) s_feel = v;
    else if (rest.length()) {
        Serial.println("ERR usage: doom [tilt ... | fx ... | sound ... | air [1-11] | sfx NAME | gamma 0-5 | light 0-6 | low 0|1 | feel 0|1]");
        return true;
    }
    static const char *const k[] = { "loading", "title", "menu", "play", "between" };
    float up[3];
    char news[NEWS_LEN] = "";
    imu_up(up);
    const uint32_t now = millis();
    portENTER_CRITICAL(&s_news.mux);
    const bool said = r && news_on(now);
    const uint8_t to = said ? s_news.to : TO_NONE;
    if (said) strlcpy(news, s_news.text, sizeof news);
    portEXIT_CRITICAL(&s_news.mux);
    for (char *p = news; *p; ++p)
        if (*p == '"' || *p == '\\' || (uint8_t)*p < ' ') *p = '\'';
    const uint32_t ms = now - s_perf.since ? now - s_perf.since : 1;
    char g[480] = "", m[160] = "";
    if (on) {
        doom_host_t *h = on;
        const uint32_t f = h->frames, n = h->tics;
        float each[DOOM_TS];                  /* ms a picture */
        for (int i = 0; i < DOOM_TS; ++i) each[i] = h->spent[i] / 1000.0f / (f > s_perf.frames ? f - s_perf.frames : 1), h->spent[i] = 0;
        const int at = snprintf(g, sizeof g, "\"fps\":%.1f,\"tics\":%.1f,\"pushed\":%.1f,\"each_ms\":[%.1f,%.1f,%.1f,%.1f,%.1f],\"draw_ms\":%.1f,\"tic_ms\":%.1f,\"push_ms\":%.1f,"
                 "\"pass_ms\":%.1f,\"heap_kb\":%lu,\"heap_low_kb\":%lu,\"reads\":%lu,\"read_kb\":%lu,\"felt\":%u,\"last\":\"%s %u\",",
                 (f - s_perf.frames) * 1000.0f / ms, (n - s_perf.tics) * 1000.0f / ms, s_perf.pushed * 1000.0f / ms,
                 each[DOOM_T_TICS], each[DOOM_T_VIEW], each[DOOM_T_MENU], each[DOOM_T_WAIT], each[DOOM_T_ROWS],
                 h->draw_us / 1000.0f, h->tic_us / 1000.0f, s_perf.push_us / 1000.0f, s_perf.pass_us / 1000.0f,
                 (unsigned long)h->zone / 1024, (unsigned long)h->zone_low / 1024, (unsigned long)h->reads, (unsigned long)h->read_bytes / 1024,
                 r->felt, r->lastFx ? doom_fx_name(r->lastFx) : "", r->lastPower);
        if (r->sound && at > 0 && at < (int)sizeof g) doom_sound_line(r->sound, g + at, sizeof g - at);
        const auto &q = h->match;
        if (q.is) snprintf(m, sizeof m, "\"match\":{\"on\":%d,\"players\":%u,\"seat\":%u,\"delay\":%u,\"in\":%lu,\"out\":%lu,\"stands\":%lu,\"longest\":%lu,\"drifts\":%lu},",
                           q.is == 2, q.players, q.seat, q.delay, (unsigned long)q.in, (unsigned long)q.out, (unsigned long)q.stands,
                           (unsigned long)q.longest, (unsigned long)q.drifts);
        s_perf.frames = f;
        s_perf.tics = n;
        h->draw_us = h->tic_us = 0;
    }
    s_perf.since = now;
    s_perf.pushed = s_perf.push_us = s_perf.pass_us = s_perf.last_us = 0;
    if (r && r->stackFree) s_stack = r->stackFree;
    if (on && on->parts[0]) Serial.printf("DOOM PARTS %s\n", on->parts);
    if (on && on->why[0]) Serial.printf("DOOM SAID %s\n", on->why);
    if (on && on->worst[0]) Serial.printf("DOOM WORST %s\n", on->worst), r->h.worst[0] = 0;
#if defined(RB_QUAKE) && RB_QUAKE
    if (on && r->helper) {
        Serial.printf("DOOM HELP asked %lu, not there %lu, stack %u, card's %u, zone %u KB, track %u, dry %u\n", (unsigned long)r->helps, (unsigned long)r->misses,
                      (unsigned)uxTaskGetStackHighWaterMark(r->helper), r->carder ? (unsigned)uxTaskGetStackHighWaterMark(r->carder) : 0, (unsigned)(r->h.zone / 1024),
                      r->h.tune_track, r->h.tune_dry);
        r->helps = r->misses = 0;
    }
#endif
    Serial.printf("DOOM {\"game\":\"%s\",\"state\":\"%s\",%s%s\"gamma\":%u,\"light\":%u,\"low\":%u,\"feel\":%d,\"stack\":%lu,\"psram_kb\":%u,\"internal_kb\":%u,"
                  "\"internal_low_kb\":%u,\"internal_piece_kb\":%u,\"up\":[%.2f,%.2f,%.2f],\"flipped\":%d,\"pos\":\"%s\",\"tilt\":[%.0f,%.0f],"
                  "\"turn\":%d,\"walk\":%d,\"front\":\"#%02X%02X%02X\",\"back\":\"#%02X%02X%02X\",\"lit\":%d,\"news\":\"%s\",\"to\":\"%s\"}\n",
                  s_g->name, s_open && s_view == V_ASK ? "asking" : !r ? "closed" : !s_open || !s_mine ? "saving" : is_done(r) ? "ended" : k[r->h.state], g, m,
                  on ? on->gamma : s_gamma, on ? on->light : s_light, s_low, s_feel ? 1 : 0, (unsigned long)s_stack, (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024), (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
                  (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024), up[0], up[1], up[2], shell_flipped() ? 1 : 0,
                  s_pos == DOOM_ON_BACK ? "back" : "bottom", r ? r->deg[0] : 0.0f, r ? r->deg[1] : 0.0f, r ? r->turn : 0, r ? r->walk : 0,
                  r ? r->said[0].a.r : 0, r ? r->said[0].a.g : 0, r ? r->said[0].a.b : 0, r ? r->said[1].a.r : 0, r ? r->said[1].a.g : 0, r ? r->said[1].a.b : 0, feedback_game_shows() ? 1 : 0, news, k_to[to].name);
    return true;
}

#endif /* RB_DOOM */
