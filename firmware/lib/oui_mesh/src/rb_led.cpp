/*
 * rb_led.cpp - the board's LED switch and its gate (rb_led.h).
 */
#include "rb_led.h"

#include <Arduino.h>
#include <Preferences.h>

#if __has_include(<soc/gpio_reg.h>)
#include <soc/gpio_reg.h>
#endif
#if defined(GPIO_ENABLE_REG) && defined(REG_READ) && defined(BIT)
/* The pin an output now (a mode made it one): GPIO0-31's output enable */
static bool pin_driven(void) { return (REG_READ(GPIO_ENABLE_REG) & BIT(RB_LED_PIN)) != 0; }
#else
static bool pin_driven(void) { return true; }   /* (a host build without the register: let go every time) */
#endif

#define LED_NS  "ouispy-mesh"   /* rb_mesh.cpp's RB_NVS: the mesh's LED switch, as it always was */
#define LED_KEY "led"

static bool s_ledOn = true;
static bool s_ledLoaded;
static uint32_t s_ledEpoch;

bool rb_led_on(void) { return __atomic_load_n(&s_ledOn, __ATOMIC_SEQ_CST); }
uint32_t rb_led_epoch(void) { return __atomic_load_n(&s_ledEpoch, __ATOMIC_SEQ_CST); }

/* The board's LED dark, and let go: high first, so an output made of it again drives it dark. */
static void dark(void)
{
    digitalWrite(RB_LED_PIN, HIGH);
    pinMode(RB_LED_PIN, INPUT_PULLUP);
}

/* Back to its blinks: an output, dark until one. */
static void given_back(void)
{
    digitalWrite(RB_LED_PIN, HIGH);
    pinMode(RB_LED_PIN, OUTPUT);
}

void rb_led_load(void)
{
    if (__atomic_exchange_n(&s_ledLoaded, true, __ATOMIC_SEQ_CST)) return;
    Preferences p;
    bool on = true;
    if (p.begin(LED_NS, true)) {   /* (no namespace yet: never set, so on) */
        on = p.getBool(LED_KEY, true);
        p.end();
    }
    __atomic_store_n(&s_ledOn, on, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&s_ledEpoch, 1, __ATOMIC_SEQ_CST);
    if (!on) dark();
}

bool rb_led_set(bool on)
{
    __atomic_store_n(&s_ledLoaded, true, __ATOMIC_SEQ_CST);            /* a load after this keeps what was set */
    bool was = __atomic_exchange_n(&s_ledOn, on, __ATOMIC_SEQ_CST);    /* first: every write from here is checked */
    __atomic_add_fetch(&s_ledEpoch, 1, __ATOMIC_SEQ_CST);
    if (!on) {
        dark();                                                      /* then what is lit now */
    } else if (!was) {
        given_back();
        if (!rb_led_on()) dark();                                    /* off again meanwhile: as that left it */
    }
    Preferences p;
    if (!p.begin(LED_NS, false)) return false;
    bool saved = p.putBool(LED_KEY, on) == 1;
    p.end();
    return saved;
}

void rb_led_pin_write(uint8_t val)
{
    if (val == LOW && !rb_led_on()) val = HIGH;
    digitalWrite(RB_LED_PIN, val);
    if (val == LOW && !rb_led_on()) digitalWrite(RB_LED_PIN, HIGH);   /* off between the check and the write */
}

void rb_led_hold(void)
{
    if (rb_led_on() || !pin_driven()) return;
    dark();
    if (rb_led_on()) given_back();   /* on again meanwhile (another task): as that left it */
}
