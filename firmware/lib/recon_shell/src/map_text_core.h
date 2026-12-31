#pragma once
/* map_text_core.h - text on the map, outlined a pixel all round so it reads over any tile. The picture is
 * the one nine plain draws make (shell_text_to eight times in the outline's colour, each a pixel off, then
 * once in its own), each pixel worked out once: the nine cost about 0.2 ms a letter on the S3, so a
 * few named places took longer to name than the whole map under them to draw. Pure C; test/host/
 * map_text_test.cpp holds it to the nine, pixel for pixel. */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* t with its first cell at x0, y0 on a w x h part of a canvas stride pixels wide, clipped to that part.
 * glyphs: the smooth font's at size s (shell_font_aa: its pixels from that size's offset on). fg the text's
 * colour, edge the outline's, RGB565 with the bytes swapped, the panel's order. */
void map_text(uint16_t *buf, int stride, int w, int h, int x0, int y0, const char *t, const uint8_t *glyphs, int s,
              uint16_t fg, uint16_t edge);

#ifdef __cplusplus
}
#endif
