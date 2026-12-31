#pragma once
/**
 * freedriver_map.h - FREEDRIVER's MAP view (freedriver_map.cpp), the other way to see what its LIST has
 * (app_freedriver.cpp): the Recon's own map (DASH's, launcher.h dash_embed_map_layer) with every network
 * that has a place on it, where it was checked, else where it was heard loudest. Told apart by what was
 * found, in the list's colours and by shape too:
 *
 *   INTERNET WORKS                 a lit pin with a tick, its name beside it (MAP OPTIONS > LABELS)
 *   SIGN-IN PAGE (its beacon's     a pin with a !
 *     word too)
 *   NO INTERNET, NO ADDRESS GIVEN, a dim pin with a cross
 *     DID NOT CONNECT
 *   not checked yet                a dot (lit while the C5 is checking it)
 *
 * The pins of networks checked at one place stand round it side by side (fd_pins_core.h), clear of this
 * Recon's own mark there. The map follows this Recon as it opens, when there is a fix (the main MAP's own
 * FOLLOW is put back as it was when it closes); opened on one network, from its page, it frames that one and
 * this Recon instead. NO GPS FIX stands in the corner while there is none: what is heard then gets no place,
 * and its page says so.
 *
 * +, -, FIT, ME, a drag and a pinch are the map's own. A tap on a network opens its page. The hardware
 * buttons: USR2 picks the next network on the map (the best first), named in a band over the map's top (at
 * its foot when the network is up there) with what was found and its signal or how far off it is, for 10 s;
 * USR1 opens the one picked, or with none goes back to the list. LIST (the strip's last block), a swipe
 * left or a tap on the header go to the list; a swipe right, a pull down or back (the bottom button twice)
 * go back to where the map was opened from.
 */
#include <stdint.h>

#include "shell.h"

/* What a pass, a touch or a button on the map asks of the screen it belongs to. */
enum { FDM_NONE, FDM_LIST, FDM_BACK, FDM_NET };

void freedriver_map_open(const uint8_t *on);      /* on this network (its BSSID), NULL: on all of them */
void freedriver_map_close(void);                  /* (nothing when it is not open) */
int freedriver_map_tick(void);
int freedriver_map_touch(touch_event_t ev, int x, int y);
int freedriver_map_button(int btn);
bool freedriver_map_back(void);                   /* a card over the map (a node's, a drone's) to the map; false: none was */
const uint8_t *freedriver_map_net(void);          /* FDM_NET: which */
/* A network's page is over the map: no tiles come and no finger moves it; then the map again as it was. */
void freedriver_map_under(void);
void freedriver_map_show(void);
