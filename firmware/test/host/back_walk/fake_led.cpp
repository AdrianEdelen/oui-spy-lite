// The board's LED switch as the mesh holds it (rb_mesh.cpp is not built here): the shell's and the phone's
// way to it (rbmesh_set_led), and SETTINGS > LED's console line (`led <n>`), with the real switch
// (lib/oui_mesh/src/rb_led.cpp) and the lights' brightness (neo_led.cpp) under them. FORMAT CARD's line goes
// to fake_card.cpp, CAR MODE's to fake_car.cpp; any other console line does nothing. g_led_by_hand: SETTINGS > LED was tapped on the way
// to the screen (walk.cpp: nothing else may turn the lights on).
#include <Arduino.h>
#include <string.h>

#include "neo_led.h"
#include "rb_led.h"
#include "rb_mesh.h"

bool g_led_by_hand;

bool rbmesh_set_led(bool on) { return rb_led_set(on); }
bool rbmesh_led_on(void) { return rb_led_on(); }

bool card_line(const char *line);      /* fake_card.cpp */
bool car_line(const char *line);       /* fake_car.cpp */
bool rbmesh_console_line(const char *line)
{
    if (line && (card_line(line) || car_line(line))) return true;
    if (!line || strncmp(line, "led", 3) != 0 || (line[3] && line[3] != ' ')) return false;
    g_led_by_hand = true;
    return neo_led_console(String("led"), String(line[3] ? line + 4 : ""));
}
