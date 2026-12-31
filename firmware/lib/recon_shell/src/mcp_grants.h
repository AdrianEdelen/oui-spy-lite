#pragma once
/**
 * mcp_grants.h - what MCP may read and do on the Recon, permissions style: MCP itself is a
 * switch, and under it each grant is off until a person switches it on (SETTINGS > MCP on the
 * Recon, Settings > MCP in the phone app, or `mcp grant <key> on` typed on the console).
 *
 * The same nine grants, keys, labels and rules as the phone app (app/lib/data/mcp_grants.dart,
 * reconRefusal and reconCommandNeeds in app/lib/data/mcp_app_tools.dart): the Recon enforces
 * them for every MCP call, over USB and over the phone's Bluetooth console alike, so a desktop
 * AI gets no more than the app would give it. Plain C, host-tested (test/host/mcp_grants_test.cpp).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MCPG_DEVICES,   /* detections: devices seen, alerts, probes, filters, aliases */
    MCPG_DRONES,    /* Remote ID drones and pilots */
    MCPG_WARDRIVE,  /* wardrive counts and sightings, FREEDRIVER's networks */
    MCPG_SENSORS,   /* Grove / M5Stack sensor readings */
    MCPG_LOC,       /* positions; off: every position is taken out of a reply */
    MCPG_MESH,      /* other mesh nodes: their status and actions on them */
    MCPG_FILES,     /* pcap captures and card logs: list and pull */
    MCPG_CONTROL,   /* change things: modes, wardrive on/off, screens, theme, identify */
    MCPG_DANGER,    /* irreversible: wipe, firmware, the mesh key, forgetting phones; a person's to start: SIGGEN's
                     * START, FREEDRIVER's CHECK */
    MCPG_N
} mcp_grant_t;

#define MCPG_BIT(g) ((uint16_t)(1u << (g)))
#define MCPG_ALL    ((uint16_t)((1u << MCPG_N) - 1u))

/* The key the app and the console use ("devices" ... "danger"), and the label both show. */
const char *mcp_grant_key(int g);
const char *mcp_grant_label(int g);
/* The grant named key (case-insensitive; "location" and "irreversible" too), or -1. */
int mcp_grant_find(const char *key);

/* The grants a console command line needs (a bit set; 0: device health, always readable). */
uint16_t mcp_command_needs(const char *line);

/* The grants a tool call needs. arg_command is recon_command's command, arg_action and
 * arg_channels wardrive's (NULL or "" when absent). A tool the Recon does not know: CONTROL. */
uint16_t mcp_tool_needs(const char *tool, const char *arg_command, const char *arg_action, const char *arg_channels);

/* The labels of the grants in needs that granted lacks, joined with ", " ("DEVICES, CONTROL"),
 * into out; returns how many were missing (0: the call may run). */
int mcp_missing(uint16_t needs, uint16_t granted, char *out, size_t cap);

/* `MCP {"on":...,"grants":{...}}`'s JSON body for on and granted, into out; returns its length.
 * fresh adds "fresh":true: the grants were never set on this Recon (firmware from before them
 * kept only IRREVERSIBLE and LOCATION), so the app may send the ones it kept itself. */
size_t mcp_grants_json(bool on, bool fresh, uint16_t granted, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
