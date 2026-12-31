/**
 * car_mode.cpp - CAR MODE (car_mode.h): the switch, its word to the app, and the Recon plugged in again until a car's
 * radio has the app open.
 */
#include "car_mode.h"

#include <Preferences.h>
#include <time.h>

#include "esp_timer.h"
#include "hal/usb_serial_jtag_ll.h"
#include "soc/usb_serial_jtag_reg.h"
#include "soc/usb_serial_jtag_struct.h"

#include "car_mode_core.h"
#include "ms_time.h"
#include "rb_out_redirect.h"   /* last: the console, USB and the phone's link */

static int8_t s_on = -1;       /* -1: not read from NVS yet */

bool car_mode(void)
{
    if (s_on < 0) {
        s_on = 0;
        Preferences p;
        if (p.begin("recon-ui", true)) {
            s_on = p.getBool("carmode", false) ? 1 : 0;
            p.end();
        }
    }
    return s_on == 1;
}

/* With the time, once the Recon has one (rb_gps.cpp setClock): its battery keeps it, and a car's radio may have lost its
 * own with the ignition. */
static void say(void)
{
    char at[16] = "";
    const time_t t = time(nullptr);
    if (t > 1600000000) snprintf(at, sizeof at, " at %ld", (long)t);
    Serial.printf("OK carmode %s%s\n", car_mode() ? "on" : "off", at);
}

void car_mode_set(bool on)
{
    if (car_mode() != on) {
        s_on = on ? 1 : 0;
        Preferences p;
        if (p.begin("recon-ui", false)) {
            p.putBool("carmode", on);
            p.end();
        }
    }
    say();
}

bool car_mode_console(const String &verb, const String &rest)
{
    if (verb != "carmode") return false;
    if (!rest.length()) say();
    else if (rest == "on" || rest == "off") car_mode_set(rest == "on");
    else Serial.println("ERR usage: carmode [on|off] (on a car's radio: the app's car screen, and the app opened by itself)");
    return true;
}

/* --------------------------------------------------------------- the port */
void car_usb_line(bool on)
{
    USB_SERIAL_JTAG.conf0.dp_pullup = on;
    USB_SERIAL_JTAG.conf0.pad_pull_override = !on;
}

/* A restart in the moment the pull-up was off leaves it off: USB Serial/JTAG is not reset with the chip. */
void car_mode_boot(void)
{
    if (USB_SERIAL_JTAG.conf0.pad_pull_override) car_usb_line(true);
}

/* Somebody on the host has the port open. (HWCDC's isConnected says so of a host that only came, once the port was read
 * before: the interrupt that tells it stays raised from the last time.) */
static bool is_open(bool host, uint32_t now)
{
    static reads_t s_rd;
    static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
    /* the host asked the serial port for data; a debugger on the same cable (OpenOCD) asked the JTAG's end of it */
    const uint32_t k_asks = USB_SERIAL_JTAG_IN_TOKEN_REC_IN_EP1_INT_RAW | USB_SERIAL_JTAG_JTAG_IN_FLUSH_INT_RAW;
    const bool asks = USB_SERIAL_JTAG.int_raw.val & k_asks;
    if (asks) usb_serial_jtag_ll_clr_intsts_mask(k_asks);
    bool send, open;
    portENTER_CRITICAL(&s_mux);            /* (the port's interrupt fills the packet, on this core) */
    open = rd_tick(&s_rd, host, usb_serial_jtag_ll_txfifo_writable() == 1, asks, now, &send);
    if (send) usb_serial_jtag_ll_txfifo_flush();
    portEXIT_CRITICAL(&s_mux);
    return open;
}

void car_mode_tick(void)
{
    static replug_t s_rp;
    static esp_timer_handle_t s_back;      /* puts the pull-up back whatever the loop is at */
    static uint32_t s_off;
    const uint32_t now = millis();
    if (s_off && now - s_off > 2000) {     /* (and once more: without it there is no port at all) */
        s_off = 0;
        if (USB_SERIAL_JTAG.conf0.pad_pull_override) car_usb_line(true);
    }
    const bool on = car_mode(), host = on && HWCDC::isPlugged();
    if (!rp_tick(&s_rp, on, host, on && is_open(host, now), now)) return;
    if (!s_back) {
        esp_timer_create_args_t a = {};
        a.callback = [](void *) { car_usb_line(true); };
        a.name = "replug";
        if (esp_timer_create(&a, &s_back) != ESP_OK) {
            s_back = nullptr;
            return;
        }
    }
    s_off = ms_stamp(now);
    car_usb_line(false);                   /* (first: a loop held up between the two would drop it after its time) */
    if (esp_timer_start_once(s_back, RP_GONE_MS * 1000ull) != ESP_OK) car_usb_line(true);
    Serial.println("[CAR] a USB host is there and nobody reads the port: plugged in again");
}
