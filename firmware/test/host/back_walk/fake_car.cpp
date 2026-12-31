// test/host/back_walk: CAR MODE and the app file on the card as SETTINGS asks for them (car_mode.cpp drives USB and NVS,
// app_stick.cpp USB and the card, and restarts the Recon: neither is built here). g_app is what the page is told,
// g_app_wait what START has to wait for, g_app_go how often it was pressed, g_slot_asked how often the page asked for the
// slot to be looked at; the switch is a console line's (fake_led.cpp).
#include "app_stick.h"
#include "app_stick_core.h"
#include "car_mode.h"
#include <cstring>

app_stick_card_t g_app = { AS_PLUG, "oui-spy-recon-0.2.335.apk", 39415385u };
const char *g_app_wait = "";
int g_app_go, g_slot_asked;

static bool s_on;
void app_stick_card(app_stick_card_t *o, bool) { *o = g_app; }
const char *app_stick_not_now(bool) { return g_app_wait; }
void app_stick_go(void) { g_app_go++; }
void sdfmt_slot(void) { g_slot_asked++; }
bool car_mode(void) { return s_on; }
void car_mode_set(bool on) { s_on = on; }
bool car_line(const char *line)
{
    if (strcmp(line, "carmode on") && strcmp(line, "carmode off")) return false;
    car_mode_set(!strcmp(line + 8, "on"));
    return true;
}
