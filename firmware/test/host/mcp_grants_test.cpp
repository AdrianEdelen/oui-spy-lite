// mcp_grants_test: the MCP grants' rules (lib/recon_shell/src/mcp_grants.c) against the shared
// fixture test/host/fixtures/mcp_needs.tsv, which the phone app's reconCommandNeeds is checked
// against too (app/test/mcp_needs_test.dart), so the Recon refuses exactly what the app refuses.
// Then the tools' needs, the missing-grant labels, the keys and the `MCP {...}` line's JSON.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "mcp_grants.h"

static int fails, checks;

static void check(bool ok, const std::string &what)
{
    checks++;
    if (!ok) {
        fails++;
        printf("FAIL %s\n", what.c_str());
    }
}

static std::string keys(uint16_t bits)
{
    std::string s;
    for (int g = 0; g < MCPG_N; g++)
        if (bits & MCPG_BIT(g)) s += (s.empty() ? "" : ",") + std::string(mcp_grant_key(g));
    return s.empty() ? "-" : s;
}

int main(int argc, char **argv)
{
    const char *fx = argc > 1 ? argv[1] : "test/host/fixtures/mcp_needs.tsv";
    std::ifstream f(fx);
    check(f.good(), std::string("the fixture opens: ") + fx);
    std::string line;
    int rows = 0;
    while (std::getline(f, line)) {
        if (!line.empty() && line[0] == '#') continue;
        size_t tab = line.rfind('\t');
        if (tab == std::string::npos) continue;
        std::string cmd = line.substr(0, tab), want = line.substr(tab + 1);
        std::string got = keys(mcp_command_needs(cmd.c_str()));
        check(got == want, "'" + cmd + "' needs " + want + ", got " + got);
        rows++;
    }
    check(rows >= 70, "the fixture has its rows (" + std::to_string(rows) + ")");

    // the tools, as the app's reconRefusal has them
    check(mcp_tool_needs("recon_status", nullptr, nullptr, nullptr) == 0, "recon_status: device health");
    check(mcp_tool_needs("grove_sensors", nullptr, nullptr, nullptr) == MCPG_BIT(MCPG_SENSORS), "grove_sensors: SENSORS");
    check(mcp_tool_needs("wardrive", nullptr, "status", "") == MCPG_BIT(MCPG_WARDRIVE), "wardrive status: WARDRIVE");
    check(mcp_tool_needs("wardrive", nullptr, nullptr, nullptr) == MCPG_BIT(MCPG_WARDRIVE), "wardrive, no args: WARDRIVE");
    check(mcp_tool_needs("wardrive", nullptr, "on", "") == (MCPG_BIT(MCPG_WARDRIVE) | MCPG_BIT(MCPG_CONTROL)), "wardrive on: + CONTROL");
    check(mcp_tool_needs("wardrive", nullptr, "status", "6") == (MCPG_BIT(MCPG_WARDRIVE) | MCPG_BIT(MCPG_CONTROL)), "wardrive channels: + CONTROL");
    for (const char *t : {"open_app", "set_theme", "identify"})
        check(mcp_tool_needs(t, nullptr, nullptr, nullptr) == MCPG_BIT(MCPG_CONTROL), std::string(t) + ": CONTROL");
    check(mcp_tool_needs("recon_command", "wd on", nullptr, nullptr) == (MCPG_BIT(MCPG_WARDRIVE) | MCPG_BIT(MCPG_CONTROL)), "recon_command follows its command");
    check(mcp_tool_needs("recon_command", nullptr, nullptr, nullptr) == MCPG_BIT(MCPG_CONTROL), "recon_command with no command: CONTROL");
    check(mcp_tool_needs("a_new_tool", nullptr, nullptr, nullptr) == MCPG_BIT(MCPG_CONTROL), "an unknown tool: CONTROL");
    check(mcp_tool_needs(nullptr, nullptr, nullptr, nullptr) == MCPG_BIT(MCPG_CONTROL), "no tool name: CONTROL");

    // what is missing, in the grants' order, with the app's labels
    char b[128];
    int n = mcp_missing(MCPG_BIT(MCPG_CONTROL) | MCPG_BIT(MCPG_DEVICES), 0, b, sizeof b);
    check(n == 2 && !strcmp(b, "DEVICES, CONTROL"), std::string("missing two: ") + b);
    n = mcp_missing(MCPG_BIT(MCPG_CONTROL) | MCPG_BIT(MCPG_DEVICES), MCPG_BIT(MCPG_DEVICES), b, sizeof b);
    check(n == 1 && !strcmp(b, "CONTROL"), std::string("missing one: ") + b);
    n = mcp_missing(MCPG_BIT(MCPG_LOC) | MCPG_BIT(MCPG_FILES) | MCPG_BIT(MCPG_DANGER), MCPG_ALL, b, sizeof b);
    check(n == 0 && !b[0], "everything granted: nothing missing");
    n = mcp_missing(MCPG_ALL, 0, b, 12);
    check(n == MCPG_N && strlen(b) < 12, "a short buffer is cut, never overrun");
    n = mcp_missing(0, 0, b, sizeof b);
    check(n == 0, "nothing needed: nothing missing");

    // the keys: the app's, and the console's other names for them
    const char *const k[] = {"devices", "drones", "wardrive", "sensors", "loc", "mesh", "files", "control", "danger"};
    const char *const l[] = {"DEVICES", "DRONES", "WARDRIVE", "SENSORS", "LOCATION", "MESH", "CAPTURES", "CONTROL", "IRREVERSIBLE"};
    for (int g = 0; g < MCPG_N; g++) {
        check(!strcmp(mcp_grant_key(g), k[g]) && !strcmp(mcp_grant_label(g), l[g]), std::string("grant ") + k[g]);
        check(mcp_grant_find(k[g]) == g && mcp_grant_find(l[g]) == g, std::string("found by key and label: ") + k[g]);
    }
    check(mcp_grant_find("Location") == MCPG_LOC && mcp_grant_find("irreversible") == MCPG_DANGER &&
              mcp_grant_find("captures") == MCPG_FILES, "the other names");
    check(mcp_grant_find("everything") == -1 && mcp_grant_find("") == -1 && mcp_grant_find(nullptr) == -1, "no such grant");
    check(!strcmp(mcp_grant_key(MCPG_N), "") && !strcmp(mcp_grant_label(-1), ""), "out of range: empty");

    // the `MCP {...}` line the app reads (recon_ctl.dart, case 'MCP')
    char j[256];
    size_t jn = mcp_grants_json(true, false, MCPG_BIT(MCPG_LOC) | MCPG_BIT(MCPG_CONTROL), j, sizeof j);
    check(jn == strlen(j) && !strcmp(j, "{\"on\":true,\"grants\":{\"devices\":false,\"drones\":false,\"wardrive\":false,"
                                        "\"sensors\":false,\"loc\":true,\"mesh\":false,\"files\":false,\"control\":true,\"danger\":false}}"),
          std::string("the JSON: ") + j);
    jn = mcp_grants_json(false, true, 0, j, sizeof j);
    static const char k_fresh[] = "{\"on\":false,\"fresh\":true,\"grants\":{\"devices\":false";
    check(!strncmp(j, k_fresh, sizeof k_fresh - 1) && jn == strlen(j), std::string("fresh: ") + j);
    jn = mcp_grants_json(false, false, 0, j, 20);
    check(jn < 20 && strlen(j) == jn, "a short JSON buffer is cut, never overrun");

    printf("%d/%d checks passed (%d fixture rows)\n", checks - fails, checks, rows);
    return fails ? 1 : 0;
}
