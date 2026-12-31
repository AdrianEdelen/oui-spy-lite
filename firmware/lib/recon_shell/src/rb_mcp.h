#pragma once
/**
 * rb_mcp.h - the Recon as an MCP server (Model Context Protocol), so an AI can read it and
 * drive it. See rb_mcp.cpp.
 *
 * Settings, kept in NVS (recon-mcp), set by a person on the Recon (SETTINGS > MCP), from
 * the phone app, or on the console; never through MCP itself:
 *   mcp                  OK mcp on|off, irreversible blocked|allowed
 *   mcp on|off           answer MCP at all
 *   mcp danger on|off    let MCP run irreversible commands (wipe, firmware, the mesh key, ...)
 *   mcp loc on|off       let positions through (GPS, sightings, drones, mesh nodes, home);
 *                        off by default: every position in a reply reads "[location off]"
 *   mcp grant <g> on|off one grant (mcp_grants.h: devices drones wardrive sensors loc mesh
 *                        files control danger), as the phone app has them; prints the MCP line
 *   mcp json             MCP {"on":...,"grants":{...}} (and "fresh":true while none was ever set)
 * Every MCP call needs its grants (the phone app's rules, mcp_grants.c); all off by default.
 */
#include <stdint.h>

bool rb_mcp_on(void);
bool rb_mcp_danger(void);
bool rb_mcp_loc(void);     /* positions in MCP replies; off (the default): "[location off]" */
uint16_t rb_mcp_grants(void);   /* every grant, one bit each (MCPG_BIT, mcp_grants.h) */

/* What the AI did, for the MCP screen (app_ai.cpp): the latest calls, newest first. */
typedef struct {
    uint32_t ms;                          /* when (millis) */
    uint8_t src;                          /* RBM_SRC_USB or RBM_SRC_BLE */
    bool ok;                              /* answered, or refused / failed */
    char what[44];                        /* the tool and its gist: "recon_command wd on" */
} rb_mcp_call_t;
int rb_mcp_calls(const rb_mcp_call_t **out);   /* how many are kept (up to 8) */
uint32_t rb_mcp_total(void);                   /* calls since boot */
uint32_t rb_mcp_gen(void);                     /* changes with every call and setting */
