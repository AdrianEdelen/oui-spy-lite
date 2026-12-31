/**
 * doom_window.h - the memory behind DOOM's own variables (doom_window.ld): PSRAM, mapped in for one game
 * and given back after it, so a closed DOOM takes nothing. Each open starts the variables afresh, as a
 * power-on would: the engine was never made to start twice.
 *
 * Call both from a task whose stack is in the internal RAM (they stop the caches for a moment), and
 * touch nothing of doom_port.c's outside the two. Quake 2 (lib/quake2) has a window of its own, next to this one.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {                    /* a game's: where they are (its .ld), and their starting values in the flash */
    uint8_t *data, *data_end, *bss, *bss_end;
    const uint32_t *image;          /* FILLED, how long, 0, 0, then the values: tools/doom_build.py */
} doom_window_t;
extern const doom_window_t k_doom_window;
#define DOOM_WINDOW_IMAGE(name, most) \
    __attribute__((used, aligned(16))) const struct { uint32_t filled, len, pad[2]; uint8_t b[most]; } name = { 0x21212121u, 0, { 0, 0 }, { 1 } }

size_t doom_window_size(const doom_window_t *w);     /* bytes of PSRAM it takes */
bool doom_window_open(const doom_window_t *w);       /* one at a time. false: not enough memory in one piece */
void doom_window_close(void);
#ifdef __cplusplus
}
#endif
