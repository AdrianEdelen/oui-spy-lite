/**
 * netcheck.h - FREEDRIVER on the C5 scanner: the open networks it hears, and (only while the display
 * asks) whether each really reaches the internet. link_proto.h LINK_SCAN_NET says what goes over the
 * link; netcheck_core.h holds the parts the host tests run; netcheck.cpp the rest.
 */
#pragma once
#include <stdint.h>

void net_begin(void);                                               /* setup(), once Wi-Fi is up */
bool net_listening(void);                                           /* rx_cb: asked lately */
void net_beacon(const uint8_t *p, int len, int8_t rssi, uint8_t ch);   /* rx_cb: a beacon or probe response */
void net_ask(const uint8_t *p, int len);                            /* on_scan: LINK_SCAN_NET */
void net_loop(void);                                                /* loop(): the radio handed over, the lines out */
bool net_radio_held(void);                                          /* a check wants or has the radio: hop_task stands still */
void net_yield(void);                                               /* TALK, an update: give it back at once */

/* main.cpp's side (its statics), for the check */
enum { NET_BLE_ALL, NET_BLE_SMALL, NET_BLE_NONE };   /* the BLE scan: its whole window, a smaller one, none */
bool net_host_may_check(void);   /* the role and the radio allow a join: not TALK, an update, SIGGEN, PCAP, IDLE, nor
                                  * Sky Spy's while it follows a drone */
bool net_host_hop_parked(void);  /* the hop task stands still */
void net_host_take(void);        /* loop(): 802.15.4 asleep, the sniffer on for management frames alone */
void net_host_give(void);        /* loop(): the scan back, its hop where it was */
void net_host_listen(void);      /* the sniffer as in net_host_take, again: the station was started anew */
bool net_host_tune(uint8_t ch);  /* to ch, the hop standing still; false: the driver refuses it */
void net_host_ble(uint8_t how);  /* loop(): NET_BLE_* */
uint32_t net_host_frames(void);  /* Wi-Fi frames heard so far (NET_BENCH) */
void net_host_line(uint8_t kind, const char *text, int len);   /* loop(): a LINE to the display */
