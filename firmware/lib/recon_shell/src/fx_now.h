#pragma once
/**
 * fx_now.h - a scene from the display shown at once on the C5's NeoPixels, without fx_core.h's fade.
 *
 * A scene (LINK_T_FX SCENE) may carry one byte more than fx_core.h reads (its FX_SCENE_LEN + 1st):
 * FX_SCENE_NOW, shown at once (fx_show_scene). SENSORS' crosshair colour goes with every thermal
 * picture drawn, 30 a second: faded into over FX_XFADE_MS, the lights would show the picture before
 * last, a jump and a fade behind each new one; at once, they change with the screen. An image without
 * this header reads the scene as ever (a longer payload is read as far as it knows) and fades.
 *
 * Apart from fx_core.h, whose bytes C5VRX's copy and the Recon's ESP-SDR patch share (fx_same,
 * espsdr_recon_test): only the scanner image (sky-spy-c5, which reads the Grove port) and the S3 use it.
 * Host-tested (test/host/fx_test.cpp).
 */
#include "fx_core.h"

#define FX_SCENE_NOW 0x01u

#ifdef __cplusplus
extern "C" {
#endif

/* The scene in p (len bytes) is to show at once. */
static inline bool fx_scene_now(const uint8_t *p, int len)
{
    return p && len > FX_SCENE_LEN && (p[FX_SCENE_LEN] & FX_SCENE_NOW);
}

/* A scene from the display shown at once: no fade from what showed, any fade under way over. */
static inline void fx_show_scene(fx_t *e, const fx_scene_t *s, uint32_t now)
{
    e->prev = e->cur = *s;
    e->cur_ms = now;
    e->have = true;
}

#ifdef __cplusplus
}
#endif
