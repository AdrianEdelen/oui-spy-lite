/* The mushroom skull, a map marker: mesh nodes (art/mushskull-noant.png), 11x13, 4-bit alpha (0-15). Made by art/make_icons.py. */
#pragma once
#include <stdint.h>
#define ICON_M_SKULL_W 11
#define ICON_M_SKULL_H 13
static const uint8_t k_icon_m_skull[ICON_M_SKULL_W * ICON_M_SKULL_H] = {
    0, 2, 9, 2, 4, 13, 11, 2, 12, 8, 0,
    2, 8, 15, 13, 15, 15, 15, 14, 15, 14, 3,
    13, 15, 15, 15, 15, 15, 15, 15, 15, 15, 5,
    11, 15, 15, 15, 15, 15, 15, 15, 15, 15, 5,
    4, 15, 15, 15, 15, 15, 15, 15, 15, 15, 12,
    7, 15, 15, 10, 12, 15, 15, 14, 15, 15, 10,
    4, 15, 7, 0, 1, 13, 9, 0, 5, 15, 9,
    4, 13, 13, 9, 4, 15, 9, 3, 12, 15, 8,
    8, 14, 12, 12, 13, 5, 12, 14, 15, 15, 11,
    0, 9, 4, 0, 7, 0, 9, 8, 12, 15, 5,
    0, 4, 8, 12, 14, 13, 14, 14, 14, 8, 2,
    0, 0, 4, 12, 15, 15, 15, 13, 2, 0, 0,
    0, 0, 0, 1, 7, 5, 7, 8, 0, 0, 0,
};
