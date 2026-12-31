/**
 * boot_chime_core.h - the Recon's power-up sound and buzz (shell.cpp, haptic.cpp): plain C, no
 * hardware, tested on the host (test/host/boot_chime_test.cpp).
 *
 * While the boot clip plays (boot_art.cpp), nothing from the motor or the piezo. The user, 2026-12-09:
 * "on boot, it shouldn't vibrate during our boot animation, then it should play startup as soon as the
 * menu shows". The shell drives the motor's pin low first thing (haptic_init, the start of shell_init).
 * Before that, from reset, the S3 leaves GPIO41 floating with no pull (its datasheet, Table 2-1: MTDI,
 * input only after reset, and no power-up glitch on it, Table 2-2), so R6 holds Q1's gate low. After a
 * power-up, the IMU's INT1 also holds it low until imu_init lets it go.
 *
 * Behind the clip the rest of the start runs (since 2026-12-12: "while the thing does its booting screen,
 * it should be doing its setup"): Bluetooth and the phone, the mode, the mesh, the C5, the card. Silent
 * all of it: the mode's own start-up beeps are dropped (rb_buzz_modes_hold), the motor still (haptic_quiet).
 *
 * The chime starts once the first screen is drawn (boot_show: the main menu, all of it on the panel), at
 * once. Three notes rise, and the motor is on with each note and off between (boot_chime_ms). The mode
 * running by then stays silent until it is over, so nothing cuts into it. The user, 2026-12-09: "a 3 tone
 * ascending ... once the menu is up, and the vibration should match the note pulses". The notes are a major arpeggio up to the piezo's resonance (boot_chime_notes), so the last,
 * held, is the loudest. The motor runs at a notice's strength (feedback_core.h FB_ALERT_DUTY). BUZZER
 * muted silences the notes and VIBRATE OFF the motor, each on its own. It never plays on a return to
 * the menu.
 *
 * The boot's timeline (boot_times_t, said by boot_report): when the clip played, when the start's work
 * behind it was done and the phone was in, when the menu was drawn, the chime's first note and pulse, whether anything sounded or buzzed before them, and GPIO41
 * as the shell first found it. It goes in the [BOOT] line and the `boot` command's answer.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The chime: on (a note, the motor), off, on, off, on (ms), about half a second, the last note held. */
#define BOOT_CHIME_STEPS 5
#define BOOT_CHIME_NOTES 3
extern const uint16_t boot_chime_ms[BOOT_CHIME_STEPS];
/* Its notes for a piezo loudest at piezo_hz: a major triad, 4:5:6, the last on piezo_hz (2667, 3333 and
 * 4000 Hz for the Recon's 4 kHz). */
void boot_chime_notes(uint16_t piezo_hz, uint16_t hz[BOOT_CHIME_NOTES]);
/* How long it lasts, ms: its steps added up. */
uint32_t boot_chime_total_ms(void);

/* The boot's timeline: esp_timer microseconds since power-up, 0 for what did not happen (or not yet). */
typedef struct {
    int64_t clip0, clip1;   /* the clip: its first frame on the panel, and its end (over, skipped, broken) */
    int64_t ready;          /* the start's work behind the clip done: the loop's passes quick */
    int64_t phone;          /* a paired phone was in, before the first screen (0: none came by then) */
    int64_t menu0, menu1;   /* the first screen's draw: its start, and all of it on the panel */
    int64_t pulse;          /* the chime's first pulse (0: none, VIBRATE OFF) */
    int64_t note;           /* the chime's first note, as the buzzer's timer wrote it */
    uint8_t note_on;        /* ... sounding (0: the BUZZER switch muted it) */
    int64_t first_note;     /* the first note that sounded since power-up (rb_buzz.h) */
    int64_t first_motor;    /* the motor's first turn since power-up (haptic.h) */
    int8_t pin;             /* GPIO41 as the shell first found it: 0 low, 1 high, -1 not read */
    uint8_t pin_pull;       /* ... its pulls then: 1 up, 2 down (both 3), 0 none */
} boot_times_t;

/* The timeline in one line, no newline: at most n bytes with the NUL; returns what snprintf would. */
int boot_report(char *out, size_t n, const boot_times_t *t);

#ifdef __cplusplus
}
#endif
