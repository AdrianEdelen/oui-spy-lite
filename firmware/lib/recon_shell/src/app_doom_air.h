/**
 * app_doom_air.h - the air between Recons that play DOOM with each other (app_doom.cpp): the C5's radio.
 *
 * It goes by the pipe TALK has to the C5 (link_proto.h LINK_T_TALK): asked for it every second, the C5 stays on one
 * channel, sends at once what it is given and hands back all it hears there. The display chip's own radio shares its
 * time with the phone's Bluetooth link and hears a third of such a stream; it goes on with the phone and the mesh as
 * always. As long as a match, or the page where one is made, has the C5, it does not scan, and TALK does with the
 * display chip's radio. Let go, it scans again by itself.
 *
 * A packet is sealed before it leaves this chip, under a key made from the fleet's (mesh.h meshDoomKey): Recons of
 * another fleet see nothing of a match and cannot join one. With no fleet key there are none.
 *
 * Two sides. The game's task (doom_port.h air, send, recv) seals and sends, and opens what came; the shell's loop reads
 * the link, asks for the C5 and says how it stands.
 */
#pragma once
#if defined(RB_DOOM) && RB_DOOM
#include <stddef.h>
#include <stdint.h>

#define DOOM_AIR_CH 11                           /* 2.4 GHz's, the same on every Recon; the fleet's mesh has another */

typedef struct doom_air doom_air_t;

/* The loop: for one opening of DOOM, 9 KB of PSRAM; NULL: no memory, and no matches. Free: after the game's task. */
doom_air_t *doom_air_start(void);
void doom_air_free(doom_air_t *a);

/* The game's task. want: said over and over as long as the radio is wanted, and once when it no longer is; how it
 * stands (DOOM_AIR_*). recv: a packet's length, 0 none, -1 one that does not open: another fleet's. */
int doom_air_want(doom_air_t *a, bool on);
void doom_air_send(doom_air_t *a, const void *p, int n);
int doom_air_recv(doom_air_t *a, void *p, int cap);

/* The loop. tick: every pass. has: the C5 is a match's. link: what the C5 says by LINK_T_TALK; true: it was a match's
 * packet, nobody else's. */
void doom_air_tick(uint32_t now);
bool doom_air_has(void);
bool doom_air_link(uint8_t what, uint8_t ch, const uint8_t *p, int len);

/* `doom air [1-11]`: how it goes since the last time, and the channel, until DOOM is closed. False: no such one. */
bool doom_air_console(const char *t);
#endif
