/**
 * imu.cpp - see imu.h.
 *
 * LSM6DS3 (WHO_AM_I 0x69) and LSM6DS3TR-C (0x6A) share these registers, and so do the family's
 * later parts (0x6B, 0x6C), should a board carry one:
 *   INT1_CTRL 0x0D, MD1_CFG 0x5E (INT2 0x0E, 0x5F)  what drives the INT pins: nothing      0x00
 *   CTRL1_XL 0x10  accel ODR / full scale    0x50 = 208 Hz, +-2 g (0.061 mg/LSB)
 *   CTRL2_G  0x11  gyro ODR / full scale     0x54 = 208 Hz, 500 dps (17.5 mdps/LSB)
 *   CTRL3_C  0x12  BDU | H_LACTIVE | PP_OD | IF_INC   0x74
 *   OUTX_L_G 0x22  gyro X, Y, Z then accel X, Y, Z (0x28), 16-bit little endian
 * The factory test found it at 0x6A or 0x6B (SA0) on the touch bus.
 *
 * INT1 and the vibration motor: Seeed's display board wires the IMU's INT1 to GPIO41 (their D14,
 * IMU_INT; its pull-up R12 not fitted), and GPIO41 (MTDI, TP3) is the pin the carrier drives the
 * motor from (haptic.cpp). From power-on the IMU drives INT1 push-pull, active high: with no
 * interrupt it holds GPIO41 low, stronger than the S3 drives it high, and the motor never starts.
 * Open drain and active low, nothing routed to it, INT1 lets go of the pin for good. The IMU keeps
 * that through an S3 reset but not through a power cut or a brown-out of its own, so the touch task
 * reads CTRL3_C back every few seconds and sets it all again if it changed.
 */
#include "imu.h"

#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#if defined(RB_DOOM) && RB_DOOM
#include "doom_ctl.h"
#endif
/* Last: Serial is the console. imu_poll() runs in the touch task, and a raw USB write
 * there could stop touch for good once a host stopped reading. */
#include "rb_out_redirect.h"

#define REG_INT1  0x0d
#define REG_INT2  0x0e
#define REG_WHO   0x0f
#define REG_CTRL1 0x10
#define REG_CTRL2 0x11
#define REG_CTRL3 0x12
#define REG_OUTG  0x22
#define REG_MD1   0x5e
#define REG_MD2   0x5f

#define CTRL3_VAL  0x74          /* BDU | H_LACTIVE | PP_OD | IF_INC */
#define CTRL3_PINS 0x30          /* H_LACTIVE | PP_OD: the INT pins open drain, active low */
#define CHECK_MS   5000          /* CTRL3_C read back (or a missing IMU looked for) this often */

#define G_DPS_LSB  0.0175f       /* 500 dps */
#define A_G_LSB    0.000061f     /* +-2 g */

static uint8_t s_addr, s_who;
static bool s_ok;
static volatile float s_heading, s_rate;
static volatile bool s_still;

static float s_bias[3];          /* gyro bias, dps */
static float s_grav[3];          /* low-passed accel, g */
/* The axis out of the Recon's back, in the IMU's frame: +Z (the IMU sits on the display board's
 * back, its top away from the screen). Checked with the `imu` line: lying on its back on a table,
 * screen up, pitch reads -90. */
#define IMU_BACK_AXIS 2
#define IMU_BACK_SIGN 1.0f
static uint32_t s_last_us, s_still_ms, s_n;
static uint8_t s_fail;
static volatile uint8_t s_ctrl3;     /* CTRL3_C as last written or read back (imu_int_free) */
static uint32_t s_check_ms;          /* the last read-back, or the last look for a missing IMU */
#if defined(RB_DOOM) && RB_DOOM
static float s_up[3];                /* imu_up */
void imu_up(float u[3]) { for (int i = 0; i < 3; ++i) u[i] = s_up[i]; }
#endif

static bool wr(uint8_t reg, uint8_t v)
{
    Wire.beginTransmission(s_addr);
    Wire.write(reg);
    Wire.write(v);
    return Wire.endTransmission() == 0;
}

static bool rd(uint8_t addr, uint8_t reg, uint8_t *buf, uint8_t n)
{
    Wire.beginTransmission(addr);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(addr, n) != n) return false;
    for (uint8_t i = 0; i < n; ++i) buf[i] = (uint8_t)Wire.read();
    return true;
}

/* The INT pins first, so the motor's line is free even if a later write fails. */
static bool set_regs(void)
{
    if (!wr(REG_CTRL3, CTRL3_VAL)) return false;
    s_ctrl3 = CTRL3_VAL;
    return wr(REG_INT1, 0) && wr(REG_MD1, 0) && wr(REG_INT2, 0) && wr(REG_MD2, 0)
        && wr(REG_CTRL1, 0x50) && wr(REG_CTRL2, 0x54);
}

static bool find_imu(void)
{
    for (uint8_t a = 0x6a; a <= 0x6b; ++a) {
        uint8_t who = 0;
        if (!rd(a, REG_WHO, &who, 1)) continue;
        if (who < 0x69 || who > 0x6c) continue;
        s_addr = a;
        s_who = who;
        if (set_regs()) return true;
    }
    return false;
}

bool imu_init(void)
{
    s_ok = find_imu();
    s_check_ms = millis();
    Serial.printf("[IMU] %s", s_ok ? "LSM6DS3" : "not found");
    if (s_ok) Serial.printf(" at 0x%02X (WHO_AM_I 0x%02X), gyro 500 dps, accel 2 g, 208 Hz, INT1 open drain (GPIO41 free for the motor)", s_addr, s_who);
    Serial.println();
    return s_ok;
}

bool imu_int_free(void) { return s_ok && (s_ctrl3 & CTRL3_PINS) == CTRL3_PINS; }

/* Touch task. Not there at boot: look again now and then, as the motor needs INT1 let go. There:
 * read CTRL3_C back, since a power dip resets the IMU to push-pull (holding GPIO41 low) and to
 * power-down (the heading stops). */
static void check_regs(uint32_t ms)
{
    if (ms - s_check_ms < CHECK_MS) return;
    s_check_ms = ms;
    if (!s_ok) {
        if ((s_ok = find_imu())) Serial.printf("[IMU] found late at 0x%02X (WHO_AM_I 0x%02X), INT1 open drain\n", s_addr, s_who);
        return;
    }
    uint8_t c3 = 0;
    if (!rd(s_addr, REG_CTRL3, &c3, 1)) return;      /* a failed read: imu_poll counts those */
    s_ctrl3 = c3;
    if (c3 == CTRL3_VAL) return;
    bool ok = set_regs();
    Serial.printf("[IMU] CTRL3_C read 0x%02X (a reset?), set again: %s\n", c3, ok ? "ok" : "failed");
}

bool imu_ok(void) { return s_ok; }
float imu_heading(void) { return s_heading; }
float imu_rate(void) { return s_rate; }
bool imu_still(void) { return s_still; }
uint8_t imu_addr(void) { return s_addr; }
uint8_t imu_who(void) { return s_who; }

void imu_poll(void)
{
    check_regs(millis());
    if (!s_ok) return;
    uint8_t b[12];
    if (!rd(s_addr, REG_OUTG, b, sizeof(b))) {
        /* once per run of failures: s_fail is 8-bit, and counting past 255 wrapped
         * and printed again every 256 failed reads */
        if (s_fail < 50 && ++s_fail == 50) Serial.println("[IMU] reads failing");
        return;
    }
    s_fail = 0;
    float w[3], a[3];
    for (int i = 0; i < 3; ++i) {
        w[i] = (int16_t)(b[2 * i] | b[2 * i + 1] << 8) * G_DPS_LSB;
        a[i] = (int16_t)(b[6 + 2 * i] | b[7 + 2 * i] << 8) * A_G_LSB;
    }
    uint32_t now = micros();
    float dt = s_last_us ? (now - s_last_us) * 1e-6f : 0;
    s_last_us = now;
    if (dt > 0.1f) dt = 0.1f;                 /* the task was held up: do not jump */

    /* gravity: slow, so turning (centripetal) and hand shake barely move it */
    if (s_n == 0) for (int i = 0; i < 3; ++i) s_grav[i] = a[i];
    else for (int i = 0; i < 3; ++i) s_grav[i] += 0.05f * (a[i] - s_grav[i]);

    /* gyro bias, learned while the board rests (quiet gyro, 1 g): quickly
     * for the first second after power-up, slowly after */
    float an = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    float dw = 0;
    for (int i = 0; i < 3; ++i) dw += (w[i] - s_bias[i]) * (w[i] - s_bias[i]);
    bool quiet = (s_n < 200 ? dw < 100.0f : dw < 9.0f) && fabsf(an - 1.0f) < 0.06f;   /* 10 / 3 dps */
    uint32_t ms = millis();
    if (!quiet) s_still_ms = ms;
    bool still = quiet && ms - s_still_ms > 400;
    if (s_n < 200 && quiet) {
        float k = s_n < 20 ? 0.3f : 0.05f;
        for (int i = 0; i < 3; ++i) s_bias[i] += k * (w[i] - s_bias[i]);
    } else if (still) {
        for (int i = 0; i < 3; ++i) s_bias[i] += 0.01f * (w[i] - s_bias[i]);
    }
    s_still = still;
    s_n++;
#if defined(RB_DOOM) && RB_DOOM
    {
        const float r3[3] = { w[0] - s_bias[0], w[1] - s_bias[1], w[2] - s_bias[2] };
        doom_up_step(s_up, a, r3, dt);
    }
#endif

    /* The turn about the vertical: the rate along gravity. At rest the
     * accelerometer reads +1 g pointing up, so w . up is the turn to the
     * left (right hand rule); clockwise is its negative. */
    float gn = sqrtf(s_grav[0] * s_grav[0] + s_grav[1] * s_grav[1] + s_grav[2] * s_grav[2]);
    if (gn < 0.3f) return;                    /* falling or a bad read */
    float r = 0;
    for (int i = 0; i < 3; ++i) r += (w[i] - s_bias[i]) * s_grav[i];
    r = -r / gn;
    if (still) r = 0;                         /* resting: no creep */
    s_rate = r;
    s_heading = s_heading + r * dt;
}

float imu_pitch(void)
{
    if (!s_ok) return 0;
    float gn = sqrtf(s_grav[0] * s_grav[0] + s_grav[1] * s_grav[1] + s_grav[2] * s_grav[2]);
    if (gn < 0.3f) return 0;
    float u = IMU_BACK_SIGN * s_grav[IMU_BACK_AXIS] / gn;   /* at rest the accelerometer reads +1 g up */
    u = u > 1 ? 1 : u < -1 ? -1 : u;
    return asinf(u) * 57.29578f;
}

void imu_gravity(float g[3])
{
    for (int i = 0; i < 3; ++i) g[i] = s_grav[i];
}
