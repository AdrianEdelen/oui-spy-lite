# The Recon as an MCP server

The Recon speaks MCP (Model Context Protocol) itself, so an AI can read it and drive it: the
same commands a person has, through one standard every MCP client speaks. The code is
`lib/recon_shell/src/rb_mcp.cpp`; what each call may do is `lib/recon_shell/src/mcp_grants.c`.

MCP's stdio transport is one JSON-RPC message per line, which is what the Recon's console
already is. A console line that starts with `{` and carries `"jsonrpc"` is MCP; the reply goes
back as one line on the link it came in on: USB, or the phone's Bluetooth console. The Recon
itself answers the 2025-06-18 handshake; the bridge below speaks every current revision (the
2026-07-28 one too) to desktop clients.

## Switching it on, and the grants

MCP is off until a person switches it on: SETTINGS > MCP on the Recon, the phone app's
Settings > MCP, or `mcp on` on the console. Under it, nine grants, each off until a person
switches it on, the same keys and labels in the Recon and the app:

| Grant | Key | What it covers |
|---|---|---|
| DEVICES | `devices` | Detections: devices seen, alerts, probes, filters, aliases |
| DRONES | `drones` | Remote ID drones and pilots |
| WARDRIVE | `wardrive` | Wardrive counts and sightings, FREEDRIVER's networks |
| SENSORS | `sensors` | Grove / M5Stack sensor readings |
| LOCATION | `loc` | Positions; off, every position in a reply reads `[location off]` |
| MESH | `mesh` | Other mesh nodes: their status and actions on them |
| CAPTURES | `files` | Pcap captures and card logs: list and pull |
| CONTROL | `control` | Changing anything: modes, the wardriver, screens, theme, the temperature unit, identify |
| IRREVERSIBLE | `danger` | Wipe, firmware, formatting the SD card, the mesh key (typed, or given or taken by sound), forgetting phones, SIGGEN START, FREEDRIVER's CHECK and CHECK NOW |

Device health (`recon_status`: battery, modes, links, uptime) is always readable while MCP is on.
The Recon checks every call against the grants, over USB and Bluetooth alike, with the phone
app's own rules (`reconCommandNeeds`); both are tested against one fixture,
`test/host/fixtures/mcp_needs.tsv`. A refused call names what is missing: `refused: CONTROL not
granted (SETTINGS > MCP on the Recon, or Settings > MCP in the phone app)`.

On the console (a person's; MCP itself can never run `mcp`, so an AI cannot allow itself):

    mcp                       OK mcp on|off, irreversible ..., location ...   and the MCP line
    mcp on | off
    mcp grant <key> on|off    one grant (the keys above), answered with the MCP line
    mcp danger on|off         IRREVERSIBLE (as before)
    mcp loc on|off            LOCATION (as before)
    mcp json                  MCP {"on":true,"grants":{"devices":false,...}}

The grants live in NVS `recon-mcp` as one bitmask (`grants`), with IRREVERSIBLE and LOCATION
also under their old keys. A Recon that has never had them set says `"fresh":true` in its MCP
line, and the phone app then sends it the grants it kept for it under older firmware.

While MCP is on, MODULES has an MCP tile: whether MCP is on, whether irreversible commands are
allowed, how many calls there were and over which link, and the latest calls.

## Connecting a desktop AI (Claude Code, Claude Desktop, Codex, VS Code, any MCP client)

A desktop client launches `tools/ouispy_mcp_bridge.py`. It is built on the official MCP Python
SDK and declares its dependencies inside itself, so [uv](https://docs.astral.sh/uv/) runs it
with the right Python and libraries (`brew install uv` on a Mac); nothing else to install, and
a Python upgrade on the computer cannot break it.

Install it once (copy the file somewhere stable, e.g. `~/.local/share/ouispy/`), then:

    uv run --script ~/.local/share/ouispy/ouispy_mcp_bridge.py --doctor

prints what it finds (uv, the boards on USB, the app's relay) and the setup line for each client:

- Claude Code (every project): `claude mcp add --scope user oui-spy-recon -- uv run --script ~/.local/share/ouispy/ouispy_mcp_bridge.py`
- Claude Desktop (`claude_desktop_config.json`): `"mcpServers": {"oui-spy-recon": {"command": "uv", "args": ["run", "--script", "/full/path/ouispy_mcp_bridge.py"]}}`
- Codex: `codex mcp add oui-spy-recon -- uv run --script ~/.local/share/ouispy/ouispy_mcp_bridge.py`
- VS Code: `code --add-mcp '{"name":"oui-spy-recon","command":"uv","args":["run","--script","/full/path/ouispy_mcp_bridge.py"]}'`
- Ollama: through an MCP host that runs Ollama models (the OUI SPY apps, Open WebUI with mcpo,
  ollmcp and the like), given the same command.

The desktop app's Settings > MCP has the same lines with copy buttons (AI on this computer).

The bridge is safe to leave registered in every session:

- It opens no serial port until a tool is called, and closes it after: an idle client never
  holds the Recon's port, so flashing and other tools keep working. Calls queue one at a time,
  and the port is opened exclusively, so two clients take turns instead of colliding.
- It writes only to the Recon's display (S3): `--serial`/`--port` if given, else the port it
  learned by listening (never writing) for the Recon's TLM line. It never writes to the C5.
- While the OUI SPY desktop app holds the port (Board on USB) and MCP is on, the app relays
  for it: it listens on 127.0.0.1 only and writes `~/.cache/ouispy/relay.json` (its port and a
  random token, readable by this user alone); the bridge connects with the token, and only
  JSON-RPC lines pass, so a client can never type a console command through it
  (`lib/data/mcp_relay.dart`). To give the bridge the port itself, let go of it in the app
  (Settings > Connections > Boards on USB: Let go); Take back links it to the app again.
- It answers the handshake and the tool list itself, so the tools show while the Recon is away;
  a call then says what to do (plug in the display's USB-C, Board on USB, the dialout group on
  Linux, MCP or a grant switched off).

Tests, no hardware: `uv run --script tools/test_bridge.py` (both protocol eras through the
SDK's own client against a fake Recon, the relay and its token, the shared grants fixture).

Whatever MCP reads goes to the AI you connect. A cloud or enterprise AI service sends it to the
provider's servers, where it may be logged, kept or reviewed under their terms and your
organisation's policies; a local model (Ollama) keeps it on your own hardware.

## Tools

| Tool | What it does | Needs | Hint |
|---|---|---|---|
| `recon_status` | Everything now: node, mode, mesh, wardriver, GPS, battery, the C5, the phone link, theme, MCP settings | nothing | read-only |
| `recon_read` (bridge) | A console command that only reads; one that would change something is refused | the command's grants | read-only |
| `recon_command` | Any console command, and what it printed: anything a person can do | the command's grants | destructive |
| `wardrive` | On, off, Wi-Fi channels, or its counts | WARDRIVE (+ CONTROL to change it) | |
| `open_app` | Shows an app (or a DASH view, or the MCP screen) on the Recon's screen | CONTROL | |
| `grove_sensors` | The M5Stack / Seeed unit on the Grove port and its readings | SENSORS | read-only |
| `set_theme` | Screen colours: RECON, NEON, SYNTH, GRID, MIAMI, ICE, PLASMA, ABYSS, AURORA, COBALT, OUTRUN, BLACKLIGHT | CONTROL | |
| `identify` | Flashes the LEDs and sounds the buzzer | CONTROL | |
| `list_boards` (bridge) | The boards this computer reaches, and the app's relay | nothing | read-only |

The bridge also offers resources (`recon://status`, `recon://boards`, `recon://guide`) and
prompts (`health_check`, `drone_watch`, `wardrive_session`).

## Safety

Irreversible commands (`wipe`, `rwipe`, `capdel <name>` and `capdel *` (every capture),
`logdel`, `sdfmt yes` (the SD card formatted: everything on it goes), the `fw*` firmware commands,
`meshkey`, `provisiondone`, `ble forget`, `ble 0`, `blepin`
(the pairing PIN, read or set: whoever has it can pair a phone), and the
sound key's `skey give|take|go|accept`, which hand a fleet key over) need
IRREVERSIBLE: SETTINGS > MCP > WIPE +
FLASH on the Recon, the phone app, or `mcp danger on` typed on the console. So does SIGGEN's
START, which puts the C5 on the air, and FREEDRIVER's CHECK (`net on`) and CHECK NOW (`net one <bssid>`),
which join open networks around to see whether they reach the internet. Those two screens and FORMAT CARD's
page have buttons that do the same, so while one is open taps and presses need it as well. MCP itself can
never run `mcp`, so an
AI cannot allow itself anything. MCP can be switched off entirely the same way (`mcp off`). Every setting is
kept across restarts.
