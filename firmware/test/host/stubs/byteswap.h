// Host stand-in (test/host only): the byte swaps lib/blue_modes/src/wifi.c takes from glibc's
// <byteswap.h>, which macOS does not have.
#pragma once
#define bswap_16(x) __builtin_bswap16(x)
#define bswap_32(x) __builtin_bswap32(x)
#define bswap_64(x) __builtin_bswap64(x)
