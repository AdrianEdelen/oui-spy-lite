#pragma once

/*
 * Compile-time experimental feature flags for single-branch trunk development.
 *
 * Stable firmware ([env:ouispy]) leaves OUISPY_EXPERIMENTAL undefined so it
 * defaults to 0 and the preprocessor strips guarded code before compilation
 * (zero flash, RAM, or radio-timing impact).
 *
 * Experimental firmware ([env:ouispy_experimental]) passes -DOUISPY_EXPERIMENTAL=1.
 *
 * Register per-feature flags here as:
 *   #ifndef OUISPY_EXP_MY_FEATURE
 *   #define OUISPY_EXP_MY_FEATURE OUISPY_EXPERIMENTAL
 *   #endif
 *
 * Graduate a proven feature to Stable by removing its #if guard in a small PR.
 * Discard a failed experiment by deleting the flag and guarded code (or reverting the PR).
 */
#ifndef OUISPY_EXPERIMENTAL
#define OUISPY_EXPERIMENTAL 0
#endif

/* Faster USB/BLE firmware staging: fwdata64 (4 KB Base64 chunks), non-blocking XIAO mode
 * loops, mode-tick pause during active OTA upload, and 8 KB USB RX buffer. */
#ifndef OUISPY_EXP_FAST_USB_FLASH
#define OUISPY_EXP_FAST_USB_FLASH OUISPY_EXPERIMENTAL
#endif

/* Wave 1: strip unused Recon services (chat/mlkem, talk, skey, mcp, capture, fox_*, rid_faa). */
#ifndef OUISPY_EXP_PRUNE_SERVICES
#define OUISPY_EXP_PRUNE_SERVICES OUISPY_EXPERIMENTAL
#endif

/* Wave 2: build Detector mode only (drop foxhunter, flock-wifi, pcap, skyspy, blesniff, axeoff, meshnode). */
#ifndef OUISPY_EXP_DETECTOR_ONLY
#define OUISPY_EXP_DETECTOR_ONLY OUISPY_EXPERIMENTAL
#endif

/* Catalog-driven alert categories & per-category customizable board piezo tones
 * (buzzcfg, buzztone, buzzplay, 32-bit cmask32, and dynamic category metadata). */
#ifndef OUISPY_EXP_CUSTOM_ALERT_TONES
#define OUISPY_EXP_CUSTOM_ALERT_TONES OUISPY_EXPERIMENTAL
#endif
