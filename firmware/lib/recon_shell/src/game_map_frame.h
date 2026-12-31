#pragma once
#include <stdint.h>
#include <string.h>

// Zero-initialized per game run. The engine owns drawing and timing, and
// the display task alone owns the last complete copy. Neither waits.
struct GameMapFrame {
    uint8_t pixels[1024], last[1024];
    bool busy, ready, haveLast;
    uint32_t drawnAt;
    unsigned turns;

    void update(uint32_t now, void (*draw)(uint8_t *)) {
        turns = 0;  // A level is present even when drawing is throttled.
        if (ready && now - drawnAt < 100) return;
        if (__atomic_test_and_set(&busy, __ATOMIC_ACQUIRE)) return;
        memset(pixels, 0, sizeof pixels);
        draw(pixels);
        ready = true;
        drawnAt = now;
        __atomic_clear(&busy, __ATOMIC_RELEASE);
    }

    // Some engines announce the map before turn(), others just after.
    // Several turns without a level mean a menu. A slow frame alone does not.
    void turn(uint32_t now) {
        if (!ready || ++turns < 3 || now - drawnAt < 600) return;
        if (__atomic_test_and_set(&busy, __ATOMIC_ACQUIRE)) return;
        ready = false;
        __atomic_clear(&busy, __ATOMIC_RELEASE);
    }

    bool copy(uint8_t *out) {
        if (!__atomic_test_and_set(&busy, __ATOMIC_ACQUIRE)) {
            haveLast = ready;
            if (ready) memcpy(last, pixels, sizeof last);
            __atomic_clear(&busy, __ATOMIC_RELEASE);
        }
        if (haveLast) memcpy(out, last, sizeof last);
        return haveLast;
    }
};
