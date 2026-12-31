/*
 * rb_piezo.h - where the board's piezo is loudest, for the pitches of its notices (plain macros, no
 * driver: the shells, the mesh and the host tests include it). rb_buzz.h is the gate the sounds go
 * through.
 */
#pragma once

/* A piezo is loudest at its resonance, driven half on. The Recon's BZ1 is a Murata PKLCS1212E4001:
 * 4.0 kHz, 84 dB typical at 10 cm from a 3 V peak-to-peak square wave (its datasheet). The user,
 * 2026-12-09: "notifications have to be louder". The notices sat at 0.5 to 2.6 kHz, and the modes'
 * tunes, written for the OUI SPY's buzzer, at 0.26 to 2.8 kHz, an octave or two under it. So the
 * notices now sit near it (RB_NOTICE), and each mode's tunes go up whole octaves toward it
 * (rb_buzz_mode_octaves), every tune keeping its notes. 0: a buzzer not known here (the OUI SPY
 * board's, another part): nothing moves, every sound as it was. */
#ifdef BOARD_OUISPY_XIAO
#define RB_PIEZO_HZ 0
#else
#define RB_PIEZO_HZ 4000
#endif
/* A notice's pitch: `loud` where the piezo's resonance is known, `as_was` where it is not. */
#define RB_NOTICE(loud, as_was) (RB_PIEZO_HZ ? (loud) : (as_was))
/* The highest a mode's note is moved to: a fifth over the resonance. */
#define RB_PIEZO_TOP (RB_PIEZO_HZ * 3 / 2)
