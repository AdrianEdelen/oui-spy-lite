/**
 * chat.h - CHAT, encrypted text over the mesh (chat.cpp, chat_core.h): to everyone in the fleet,
 * or to one node. Sealed as every mesh frame is (AES-256-GCM under the fleet key), relayed across
 * the fleet, each message sent CHAT_COPIES times and kept once.
 *
 * The apps (Talk > Chat) send with `chat <all|NODEID> <base64 of the UTF-8 text>` (OK chat <mid>)
 * and read every message this board sends or hears as a CHAT line; `chat list` gives the last few
 * again (to an app that just connected):
 *   CHAT {"from":"49709C","to":"*","mid":1234,"text":"...","mine":0,"old":0,"rssi":-60}
 * "to" is the node's id for a message to one node, "*" for everyone; "mine" sent from here; "old"
 * one `chat list` gave again. A message for another node is carried on, never shown here.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

void chat_service(void);              /* every loop pass (talk_service): the copies still to send */
bool chat_wants_air(void);            /* a picture going out or coming in, a key being made: no BLE scan on this radio (talk_wants_air) */
bool chat_rcpt_wait(void);            /* a text of this board's waiting for its receipts: a scan on this radio looks only now and then (rb_scan.cpp) */

/* TALK's voice in a direct message or a group (talk.cpp; talk_core.h version 2, chat_core.h's
 * voice seal): ck TALK_CK_DM (to the node) or TALK_CK_GRP (to the group's id).
 * An over this board talks in it: 1 its voice key here (vk, and a group's key epoch), 0 not yet (a
 * node's key asked for, a DM's post-quantum key being made, a group's new key on its way: talk
 * again in a moment), -1 not one this board can talk in (no key of its own: a group it is not in,
 * one with no key yet), -2 a DM whose board did not answer for a post-quantum key (out of range,
 * or firmware from before: nothing ever goes to it under X25519 alone). */
int chat_voice_tx(uint8_t ck, const uint8_t to[3], uint8_t vk[32], uint16_t *epoch);
/* A voice frame from `from` sealed for a conversation, opened into plain (its plain body, cap
 * bytes): its length; 0 when it is not for this board (another node's direct message, a group it
 * is not in, a voice not a member's) or does not open. */
int chat_voice_rx(const uint8_t from[3], const uint8_t *body, int len, uint8_t *plain, int cap);

#ifdef __cplusplus
#include <Arduino.h>
bool chat_console(const String &verb, const String &rest);
#endif
