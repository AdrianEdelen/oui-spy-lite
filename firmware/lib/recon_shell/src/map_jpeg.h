#pragma once
/* map_jpeg.h - a map tile's JPEG into the panel's RGB565, through the ROM's TJpgDec
 * (map_tiles.cpp's decode task). Its own file: the ROM header's BYTE, WORD and DWORD are not
 * FatFs's, so the two never meet in one file. Nothing is shared between calls: the decoder's
 * state is in work, which the caller keeps (the decode task's stack), so two can run at once. */
#include <stddef.h>
#include <stdint.h>

#define MAP_JPEG_WORK 3100                /* the decoder's pool, as esp_jpg_decode gives it */

/* src, n: the JPEG; img: w x h pixels, big-endian RGB565 (the panel's order), what the JPEG covers
 * of it written, the rest left as it is; lut: each colour channel through it first (BRIGHT), or
 * null. work: MAP_JPEG_WORK bytes, 4-aligned. False: not a JPEG the decoder takes. */
bool map_jpeg_decode(const uint8_t *src, size_t n, uint16_t *img, int w, int h, const uint8_t *lut, void *work);
