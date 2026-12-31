/**
 * doom_put.cpp - DOOM's game file onto the card over USB, so that the card need not come out:
 * tools/doom_put.py sends it.
 *
 *     doomput <doom1.wad | doom.wad | doom2.wad> <bytes> <crc32, hex>
 *     DOOMPUT go                      now the file itself, as it is, no more than AHEAD bytes past the last DOOMPUT
 *     DOOMPUT <bytes>                 so many are taken in
 *     OK doomput doom1.wad 4196020    it is on the card whole: read back, its CRC right
 *
 * USB only (Bluetooth would take a quarter of an hour). The loop does nothing else meanwhile, so the screen
 * stands still for the ten to twenty seconds it takes: a tool for the bench, and for an owner's first time.
 * With Wolfenstein 3D in the build (RB_WOLF) its eight files the same way, one at a time, into /wolf3d; with Quake 2
 * (RB_QUAKE) its pak0.pak, 48 MB: some minutes; and its owner's own music, track02.q2m .. (tools/quake_music.py).
 * It lands beside the old one and takes its place only once it is right.
 */
#if defined(RB_DOOM) && RB_DOOM

#include "doom_put.h"

#include <ctype.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "map_tiles.h"
#include "rb_mesh.h"
#include "shell.h"

#define BLOCK   4096             /* internal: one write, the bus held for no longer */
#define SAY     1024             /* a DOOMPUT line this often: the sender may be AHEAD of the last one */
#define AHEAD   4000             /* (the USB receive buffer is 4096: src/main.cpp) */
#define WAIT_MS 5000

static bool bad(const char *why)
{
    ::Serial.printf("ERR doomput: %s\n", why);
    return true;
}

/* the folder a file goes to; nullptr: not one of the games' */
static const char *folder(const char *name)
{
    for (const char *f : { "doom1.wad", "doom.wad", "doom2.wad" }) if (!strcmp(name, f)) return "/sd/doom";
#if defined(RB_WOLF) && RB_WOLF
    for (const char *f : { "VSWAP.WL1", "VGAGRAPH.WL1", "GAMEMAPS.WL1", "AUDIOT.WL1", "VGAHEAD.WL1", "VGADICT.WL1", "MAPHEAD.WL1", "AUDIOHED.WL1" })
        if (!strcmp(name, f)) return "/sd/wolf3d";
#endif
#if defined(RB_QUAKE) && RB_QUAKE
    if (!strcmp(name, "pak0.pak")) return "/sd/quake2";
    if (strlen(name) == 11 && !strncmp(name, "track", 5) && isdigit(name[5]) && isdigit(name[6]) && !strcmp(name + 7, ".q2m")) return "/sd/quake2";
#endif
    return nullptr;
}

bool doom_put_console(const String &rest)
{
    char name[16];
    unsigned long size = 0, want = 0;
    if (sscanf(rest.c_str(), "%15s %lu %lx", name, &size, &want) != 3 ||
        !folder(name) || size < 256 || size > 64ul << 20) return bad("usage: doomput <doom1.wad|doom.wad|doom2.wad> <bytes> <crc32 hex>");
    if (rbmesh_console_src() != RBM_SRC_USB) return bad("over USB only");
    if (!map_sd_ready()) return bad("no card");
    uint8_t *b = (uint8_t *)heap_caps_malloc(BLOCK, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!b) return bad("no memory");

    char path[40], TMP[40];
    snprintf(path, sizeof path, "%s/%s", folder(name), name);
    snprintf(TMP, sizeof TMP, "%s/put.tmp", folder(name));
    shell_spi_lock();
    mkdir(folder(name), 0775);
    int fd = open(TMP, O_RDWR | O_CREAT | O_TRUNC, 0666);
    shell_spi_unlock();
    const char *why = fd < 0 ? "the card would not take it" : nullptr;

    const uint32_t t0 = millis();
    uint32_t got = 0, crc = 0, said = 0, n = 0;
    if (!why) ::Serial.printf("DOOMPUT go\n");
    for (uint32_t last = millis(), spoke = last; !why && got < size;) {
        size_t room = BLOCK - n, left = size - got;
        size_t r = ::Serial.read(b + n, room < left ? room : left);
        if (!r) {
            if (millis() - last > WAIT_MS) why = "nothing more came";
            else if (millis() - spoke > 10) {     /* a line can stay in the USB buffer until the next one is written */
                if (got) ::Serial.printf("DOOMPUT %lu\n", (unsigned long)(said = got));
                else ::Serial.printf("DOOMPUT go\n");
                spoke = millis();
            }
            delay(1);
            continue;
        }
        last = millis();
        n += r;
        got += r;
        if (got - said >= SAY || got == size) {
            ::Serial.printf("DOOMPUT %lu\n", (unsigned long)(said = got));
            spoke = last;
        }
        if (n == BLOCK || got == size) {
            crc = esp_rom_crc32_le(crc, b, n);
            shell_spi_lock();
            if (write(fd, b, n) != (ssize_t)n) why = "the card is full, or stopped taking it";
            shell_spi_unlock();
            n = 0;
        }
    }
    if (!why && crc != want) why = "it came across damaged: send it again";

    /* as the card has it */
    if (!why) {
        uint32_t back = 0, at = 0;
        shell_spi_lock();
        if (fsync(fd) || lseek(fd, 0, SEEK_SET)) why = "the card would not keep it";
        shell_spi_unlock();
        while (!why && at < size) {
            shell_spi_lock();
            ssize_t r = read(fd, b, BLOCK);
            shell_spi_unlock();
            if (r <= 0) break;
            back = esp_rom_crc32_le(back, b, r);
            at += r;
            if (!(at % (64 * BLOCK))) {
                ::Serial.printf("DOOMPUT back\n");
                delay(1);
            }
        }
        if (!why && (at != size || back != want)) why = "the card gives it back damaged";
    }
    shell_spi_lock();
    if (fd >= 0) close(fd);
    if (why) unlink(TMP);
    else {
        unlink(path);
        if (rename(TMP, path)) why = "the card would not name it";
    }
    shell_spi_unlock();
    free(b);
    if (why) return bad(why);
    ::Serial.printf("OK doomput %s %lu bytes in %.1f s\n", name, size, (millis() - t0) / 1000.0f);
    return true;
}

#endif /* RB_DOOM */
