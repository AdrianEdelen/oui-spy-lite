#pragma once
/*
 * rb_pace.h - console answers too big for one burst, sent to the link that asked as that link
 * has room, the way the wardrive's catch-up goes (rb_wardrive.cpp): a line goes only while
 * less than 8 KB wait for the phone (16 KB free on USB), at most 4 KB a pass, so live lines,
 * FPV frames and everything else the phone gets always go first. Every line goes whole.
 *
 * A list verb builds its answer with rb_list_begin, one rb_list_printf a line (each ending in
 * '\n') and rb_list_end, which adds "OK <verb> <n>" (n: the lines before it). The lines are
 * kept (PSRAM) and sent from rb_list_tick to the link the verb came on, and no other: a
 * dashboard reading USB never asked for them. Asked by the Recon itself (rbmesh_console_line
 * from its screen) or over MCP (rb_out capturing what a verb prints), the list is printed at
 * once instead, so the caller has it when the verb returns.
 *
 *   alias list   ALIASL {"mac","name"} ...      OK alias list <n>   (rb_dash.cpp)
 *   faa list     FAA {"serial","state",...} ... OK faa list <n>     (rid_faa.cpp)
 *   dash list    DASHDET {...} ...              OK dash list <n>    (rb_dash.cpp)
 *   fox track    FOXPT {...} ...                OK fox track <h> <n> <last> <more> <nofix>
 *                (fox_track.cpp: a closing line of its own, rb_list_end_line)
 *
 * A link that goes drops what it was still owed; the same list asked again on the same link
 * replaces the one still going (its lines would only come twice). Shell loop only.
 */
#include <Arduino.h>

#define RB_PACE_BLE_QUEUED (8 * 1024)    /* bulk goes while less than this waits for the phone */
#define RB_PACE_USB_FREE   (16 * 1024)   /* ... and while USB has this much room besides */
#define RB_PACE_PASS       4096          /* bytes one link gets per pass, at most */
#define RB_LIST_MAX        (128 * 1024)  /* one list's lines; past it the rest is left out */

/* A link (RBM_SRC_USB or RBM_SRC_BLE, rb_mesh.h): still there; room for a line of n bytes now
 * (whole: the Bluetooth queue drops a line's tail when it is full); send it. */
bool rb_pace_up(uint8_t to);
bool rb_pace_room(uint8_t to, size_t n);
void rb_pace_send(uint8_t to, const char *s, size_t n);

void rb_list_begin(const char *verb);
void rb_list_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void rb_list_end(void);
/* The same, the list closed by line (its newline added) in place of "OK <verb> <n>": a verb whose
 * closing line says more than its count (fox track). */
void rb_list_end_line(const char *line);
void rb_list_tick(void);                 /* rbmesh_tick */
int rb_list_pending(void);               /* lists still being sent (DETST, tests) */

/* s as the inside of a JSON string ('"' and '\' escaped, control bytes as \u00XX), cut to fit
 * cap with its NUL; the length written. */
size_t rb_json_esc(char *out, size_t cap, const char *s);
