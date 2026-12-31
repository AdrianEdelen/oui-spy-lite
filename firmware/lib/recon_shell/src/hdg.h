#pragma once
/**
 * hdg.h - which way the Recon points, told to the phone app so its map always shows it, whatever
 * mode runs (hdg.cpp; the line itself is hdg_core.h's).
 *
 * The IMU's heading (imu.h: the gyro's yaw, relative, no compass) and true north as the fox sweep
 * keeps it (fox_sweep.h fsw_north): learnt by itself while walking with the Recon pointing ahead,
 * in any mode (fsw_tick runs fsw_north_tick every loop pass): after a few steady steps by the
 * course of the GPS in use, onboard or the phone's (north_core.h), or, from a GPS that gives no
 * course, a straight walk of 20 m or more by its track; or set by hand with `fox sweep north <deg>`.
 * The Recon only: the OUI SPY has no IMU, and hl_shell.cpp stands in for this file there.
 *
 * Console (mode_ctl.cpp; MESH.md):
 *   hdg    HDG {...} at once; ERR hdg: no IMU on this board without one
 * and the same line by itself about once a second while a console listens (USB open, or a paired
 * phone on the Bluetooth console).
 */

void hdg_print(void);   /* the HDG line now (nothing without an IMU) */
void hdg_tick(void);    /* the shell's service tick, every pass: HDG once a second while a console listens */
