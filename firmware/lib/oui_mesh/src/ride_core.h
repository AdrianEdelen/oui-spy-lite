/*
 * ride_core.h - the nodes riding with a board (rb_gps.cpp `ride`), as plain C for the host tests.
 *
 * A board with a position (a Recon, or an OUI SPY on the Blue firmware with a phone's GPS) can
 * carry other nodes that have none: they ride with it. Its MESH_T_POS frame then names them
 * after its own position, and every board that reads it places them where it is:
 *
 *   id(3) lat,lon i32 x1e7, acc dm u16, sats u8, spd dm/s u16, crs cdeg u16   (18, as before)
 *   n u8, then n node ids of 3 bytes                                           (the riders)
 *
 * A board on older firmware reads the first 18 bytes and nothing after: the carrier's own
 * position, as it always did. The frame stays the carrier's (its id first), so a rider that is
 * switched off is never taken for alive.
 */
#ifndef RIDE_CORE_H
#define RIDE_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RIDE_MAX      8    /* riders one board carries */
#define RIDE_POS_BODY 18   /* a POS body before its riders */

/* The riders a POS body names: their count, with *ids at the first; 0 for an older board's body,
 * one cut short, padding (a 0 count), or a count over RIDE_MAX. */
uint8_t ride_riders(const uint8_t *body, size_t len, const uint8_t **ids);

/* The riders put after a POS body of RIDE_POS_BODY bytes at b, within cap: its new length, or
 * RIDE_POS_BODY with none or no room for all of them. */
size_t ride_pack(uint8_t *b, size_t cap, const uint8_t (*ids)[3], uint8_t n);

/* A node id as the fleet writes it ("AD5484", 6 hex digits, either case) into 3 bytes. */
int ride_id(const char *s, uint8_t out[3]);

/* Adds id to the list: 1 added, 0 there already, -1 the list is full, -2 the board itself. */
int ride_add(uint8_t (*ids)[3], uint8_t *n, const uint8_t id[3], const uint8_t self[3]);

/* Takes id off the list: 1 when it was on it. */
int ride_del(uint8_t (*ids)[3], uint8_t *n, const uint8_t id[3]);

/* The list as kept (n, then n ids) read back: its count, 0 for one that does not read whole. */
uint8_t ride_load(uint8_t (*ids)[3], const uint8_t *b, size_t len);

#ifdef __cplusplus
}
#endif

#endif
