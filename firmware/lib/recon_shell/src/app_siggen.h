#pragma once
/**
 * app_siggen.h - SIGGEN, the module (app_siggen.cpp), as the C5 co-scan sees it (c5_coscan.cpp):
 * the C5's scanner is the signal generator while the module wants it (link_proto.h
 * LINK_SCAN_SIGGEN, siggen_core.h).
 */
#include <stddef.h>
#include <stdint.h>
#include <WString.h>

/* The module wants the C5 sending: the co-scan asks for no role meanwhile. */
bool siggen_c5_wanted(void);

/* From the co-scan's role keeping, every pass while the scanner runs (st_role: the role its STAT
 * reports): while wanted, the wish goes to the C5 at once when it changes and again every second
 * (the C5 stops 3 s after the last); once not, a stop goes every half second for as long as the
 * C5 still says it is the signal generator. True while wanted (the co-scan sends no ROLE then). */
bool siggen_c5_sync(int st_role, uint32_t now);

/* The C5's lines: STAT ("sg" says the scanner has SIGGEN) and SIGGEN (what it sends). */
void siggen_c5_line(uint8_t kind, const char *text, int len);

/* The module is on the screen (its START is a tap away: MCP's screen taps are held back meanwhile). */
bool siggen_open(void);

/* Console: siggen [open|start|stop|kind|mhz|ch|preset|power|rate|gap|wave|span|step|time|pattern ...].
 * True when the line was ours. */
bool siggen_console(const String &verb, const String &rest);
