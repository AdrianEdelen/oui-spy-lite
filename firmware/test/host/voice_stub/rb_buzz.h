// piezo_voice_test's gate: whether something of the Recon's own sounds is the test's to say (the real one,
// lib/oui_mesh/src/rb_buzz.cpp, has its own test: buzz_test).
#pragma once
#include <cstdint>
enum { RB_BUZZ_MUTED, RB_BUZZ_OWN, RB_BUZZ_FREE };
bool rb_buzz_on(void);
int rb_buzz_stream(uint32_t sig, bool take);
bool rb_buzz_streaming(uint32_t sig);
void rb_buzz_modes_hold(bool on);
void rb_buzz_note(uint16_t hz, uint16_t duty);
