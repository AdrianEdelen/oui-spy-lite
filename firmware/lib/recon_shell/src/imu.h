#pragma once
/**
 * imu.h - the Recon display board's IMU (LSM6DS3 / LSM6DS3TR-C, gyro and
 * accelerometer, no magnetometer) on the touch controller's I2C bus. imu.cpp.
 *
 * Heading is relative: the gyro's rate about the gravity vector, integrated.
 * Projecting onto gravity makes it the turn about the vertical however the
 * board is held (flat, upright, on its side behind a yagi). There is no
 * compass on the board, so 0 is wherever the count started, not north.
 *
 * imu_poll() runs on the shell's touch task (every 10 ms), so the I2C bus
 * has one user at a time; the rest read the result from any task.
 */
#include <stdbool.h>
#include <stdint.h>

bool imu_init(void);          /* after Wire.begin(); false = no IMU answered */
bool imu_ok(void);
void imu_poll(void);          /* touch task only */

/* Cumulative heading in degrees, clockwise seen from above, not wrapped
 * (two turns right = 720). */
float imu_heading(void);
float imu_rate(void);         /* deg/s about the vertical, clockwise + */
/* Where the Recon's back points, above (+) or below (-) the horizon, in degrees: held upright
 * with the screen towards you, its back (and a yagi behind it) points ahead, and tilting it up to
 * face something in the air raises this. From gravity (the accelerometer, low-passed), so a turn
 * leaves it be. 0 without an IMU. */
float imu_pitch(void);
void imu_gravity(float g[3]);  /* the low-passed accelerometer, g (the `imu` line) */
#if defined(RB_DOOM) && RB_DOOM
/* Which way is up, seen from the Recon, the sensor's own three axes: at once as it turns, true as it rests
 * (doom_ctl.h doom_up_step). 0, 0, 0 without an IMU. DOOM steers by it. */
void imu_up(float u[3]);
#endif
bool imu_still(void);         /* resting: the gyro bias is being learned */
uint8_t imu_addr(void);
uint8_t imu_who(void);
/* INT1 let go (open drain, active low; set at boot, read back every few seconds): Seeed's board
 * wires it to GPIO41, the vibration motor's pin (imu.cpp). False: no IMU, or it held the pin. */
bool imu_int_free(void);
