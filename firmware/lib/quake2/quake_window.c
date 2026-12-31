/* quake_window.c - Quake 2's own variables have a window of addresses too (lib/doom/doom_window.h). The board's only. */
#if defined(RB_QUAKE) && RB_QUAKE && defined(ESP_PLATFORM)

#include "quake_window.h"

extern uint8_t _quake_data_start[], _quake_data_end[], _quake_bss_start[], _quake_bss_end[];

DOOM_WINDOW_IMAGE(quake_data_image, 28 * 1024);
const doom_window_t k_quake_window = { _quake_data_start, _quake_data_end, _quake_bss_start, _quake_bss_end, &quake_data_image.filled };

#endif
