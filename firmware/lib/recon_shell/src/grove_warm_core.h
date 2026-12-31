#pragma once
/**
 * grove_warm_core.h - a Grove chip warming up, as the S3 keeps it from the C5's lines (sensors.cpp):
 * the TVOC unit's SGP30 says 400 / 0, whatever the air, for 15 s after the C5 sets it up (at its
 * start, and again when the C5 sets it up again), so meanwhile the C5 sends no reading but the
 * seconds until one, {"s":"sgp30","a":88,"warmup":12} (sky-spy-c5/src/grove.cpp). One of these a
 * place on the port: the port's own unit, and each PaHub channel's. In plain C so the host tests
 * drive it with the C5's own lines (test/host/grove_bus_test.cpp).
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define GW_GRACE_MS 3000u   /* its lines stopped: warming up no longer said this long after it would have ended */

typedef struct {
    uint32_t at;        /* millis() of its newest line that said so; 0: not warming up */
    uint8_t left;       /* that line's seconds until a reading */
    char chip[12];      /* the chip it came from ("sgp30") */
} gw_warm_t;

/* A reading line from chip in: warmup its "warmup" (seconds), -1 when it has none (a reading). Only
 * the chip that said it is warming up says it is done. True when what is shown changes. */
static inline bool gw_take(gw_warm_t *w, const char *chip, int warmup, uint32_t now)
{
    if (warmup >= 0) {
        uint8_t l = (uint8_t)(warmup < 1 ? 1 : warmup > 255 ? 255 : warmup);
        bool changed = !w->at || w->left != l || strcmp(w->chip, chip) != 0;
        w->at = now ? now : 1;
        w->left = l;
        strncpy(w->chip, chip, sizeof w->chip - 1);
        w->chip[sizeof w->chip - 1] = 0;
        return changed;
    }
    if (!w->at || strcmp(w->chip, chip) != 0) return false;
    w->at = 0;
    return true;
}

/* The seconds until a reading, counted down since its line (1 at least), while it is warming up;
 * 0 when it is not. */
static inline int gw_left(const gw_warm_t *w, uint32_t now)
{
    if (!w->at) return 0;
    uint32_t age = now - w->at;
    if (age >= (uint32_t)w->left * 1000u + GW_GRACE_MS) return 0;
    int l = (int)w->left - (int)(age / 1000u);
    return l < 1 ? 1 : l;
}
