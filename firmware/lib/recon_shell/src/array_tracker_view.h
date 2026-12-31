#pragma once
/**
 * array_tracker_view.h - a radar array as the motion tracker, round, on the Recon's screen (PRESENCE, an
 * array's ALIEN look): array_tracker_core.h drawn thirty frames a second, only what changes sent; its people
 * followed between readings (tracker_core.h tracker_follow) and lit as the wave reaches them; the tracker's
 * own beat on the buzzer, its own sound switch (tracker_view.h). The metres to the nearest in coral on the
 * left, the array's name, who is there and its radars heard on the right.
 */
#include <stdbool.h>
#include <stdint.h>

#include "radar_array_core.h"

typedef struct {
    const char *name;                  /* capitals */
    int nface;
    int16_t face[RA_RADARS];           /* each radar's facing */
    float reach;                       /* metres to the far ring */
    int heard, nradars;
    int ndot;                          /* its people now (merged), metres in its frame */
    float dot[RA_PTS][2];
    uint32_t at;                       /* millis() of the newest placing among them: a new reading when it changes */
} array_tracker_in_t;

bool array_tracker_open(void);         /* its buffers made (PSRAM); false: no memory */
void array_tracker_close(void);
bool array_tracker_is_open(void);
bool array_tracker_due(uint32_t now);
void array_tracker_frame(const array_tracker_in_t *in, uint32_t now);
