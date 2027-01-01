/*
 * rb_config.h - which Unified Blue modes this image carries.
 *
 * The unified image (RB_ALL_MODES) carries all of them; each single-firmware
 * folder builds with exactly one RB_MODE_<NAME>=1, so its image holds only
 * that mode's code.
 */
#pragma once
#include "ouispy_exp.h"

#ifdef RB_ALL_MODES
#define RB_MODE_DETECTOR  1
#if !OUISPY_EXP_DETECTOR_ONLY
#define RB_MODE_FOXHUNTER 1
#define RB_MODE_FLOCKYOU  1
#define RB_MODE_PCAP      1
#define RB_MODE_SKYSPY    1
#define RB_MODE_BLESNIFF  1
#define RB_MODE_AXEOFF    1
#define RB_MODE_MESHNODE  1
#endif
#endif

#ifndef RB_MODE_DETECTOR
#define RB_MODE_DETECTOR  0
#endif
#ifndef RB_MODE_FOXHUNTER
#define RB_MODE_FOXHUNTER 0
#endif
#ifndef RB_MODE_FLOCKYOU
#define RB_MODE_FLOCKYOU  0
#endif
#ifndef RB_MODE_PCAP
#define RB_MODE_PCAP      0
#endif
#ifndef RB_MODE_SKYSPY
#define RB_MODE_SKYSPY    0
#endif
#ifndef RB_MODE_BLESNIFF
#define RB_MODE_BLESNIFF  0
#endif
#ifndef RB_MODE_AXEOFF
#define RB_MODE_AXEOFF    0
#endif
#ifndef RB_MODE_MESHNODE
#define RB_MODE_MESHNODE  0
#endif

#define RB_MODE_TOTAL (RB_MODE_DETECTOR + RB_MODE_FOXHUNTER + RB_MODE_FLOCKYOU + RB_MODE_PCAP + \
                       RB_MODE_SKYSPY + RB_MODE_BLESNIFF + RB_MODE_AXEOFF + RB_MODE_MESHNODE)
#if RB_MODE_TOTAL == 0
#error "no Unified Blue mode selected: build with -DRB_ALL_MODES or one -DRB_MODE_<NAME>=1"
#endif
