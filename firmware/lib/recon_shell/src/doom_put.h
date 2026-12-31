/**
 * doom_put.h - DOOM's game file onto the card over USB (doom_put.cpp), for the console.
 */
#pragma once

#if defined(RB_DOOM) && RB_DOOM
#include <Arduino.h>

bool doom_put_console(const String &rest);      /* `doomput <file> <bytes> <crc32 hex>` */
#endif
