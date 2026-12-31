#!/usr/bin/env -S uv run --script --quiet
# /// script
# requires-python = ">=3.11"
# dependencies = ["mcp>=2.3,<3", "pyserial>=3.5"]
# ///
"""The OUI SPY Recon (and the OUI SPY board) as an MCP server for desktop AI clients: Claude
Code, Claude Desktop, Codex, VS Code, Cursor and any other MCP client, over USB.

The Recon answers MCP itself (lib/recon_shell/src/rb_mcp.cpp): one JSON-RPC message per line on
its console, with the grants a person set (SETTINGS > MCP on the Recon, or the phone app). This
bridge is the stdio server a client launches. It is built on the official MCP Python SDK, so it
speaks every current MCP revision (2026-07-28 and the older handshake ones), and it is safe to
leave registered everywhere:

  - It opens no serial port until a tool is called, and closes it after the call: an idle client
    never holds the Recon's port, so flashing and other tools keep working. Calls queue, one at a
    time, and the port is opened exclusively, so two clients take turns instead of colliding.
  - While the OUI SPY desktop app holds the port (Board on USB), the app relays MCP for it on
    localhost (the app writes ~/.cache/ouispy/relay.json with its port and a token), so AI clients
    keep working with the app open.
  - It writes only to a port it knows is the Recon's display (S3): given by --serial or --port, or
    found by listening (never writing) for the Recon's telemetry. It never writes to the C5.
  - It answers the handshake and the tool list itself, so the tools show while the Recon is away;
    a call then says what to do.

Run it with uv (https://docs.astral.sh/uv/), which brings the right Python and the dependencies
declared above, so a Python upgrade on the computer cannot break it:

  uv run --script ouispy_mcp_bridge.py --doctor        (what it finds, and the setup lines)
  uv run --script ouispy_mcp_bridge.py --list          (Espressif USB ports and what they are)

Claude Code (every project):
  claude mcp add --scope user oui-spy-recon -- uv run --script /path/to/ouispy_mcp_bridge.py
The --doctor output has the lines for Claude Desktop, Codex and VS Code.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import socket
import sys
import threading
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:  # run without uv: say what is missing instead of a traceback
    serial = None
    list_ports = None

ESPRESSIF_VID = 0x303A
FIRMWARE_VERSION = "2025-06-18"        # the handshake the Recon's own MCP server answers
CACHE_DIR = os.path.join(os.path.expanduser("~"), ".cache", "ouispy")
TOOLS_CACHE = os.path.join(CACHE_DIR, "recon_mcp_tools.json")
BOARDS_CACHE = os.path.join(CACHE_DIR, "boards.json")
RELAY_FILE = os.path.join(CACHE_DIR, "relay.json")
HERE = os.path.dirname(os.path.abspath(__file__))

# The Recon's tools and instructions as rb_mcp.cpp has them (the Recon's own list replaces them
# on the first call, and the firmware source does when this file sits in the repo)
BUILTIN_TOOLS = json.loads(r"""[{"name":"recon_status","title":"Recon status","description":"Everything about the Recon now: node and uptime, the running mode, the mesh, the wardriver's counts and channels, GPS (the phone's or onboard; its position only while a person shares location), battery, the C5 co-processor, the phone's Bluetooth link and the screen theme. Start here.","inputSchema":{"type":"object","properties":{}}},{"name":"recon_command","title":"Run a console command","description":"Runs one console command on the Recon and returns what it printed: anything a person can do. Commands include: status, mode, wd (wardriver), gps, bat, c5, ble, theme, filters, rid (Remote ID drones), det (detector), sniff, fox (foxhunt), pcap, capfiles, capget, capstop, log (the card log: what it writes, on|off, a kind on|off, new, mount, eject, sync), logfiles, logget, sdfmt (the SD card in the slot: its size, what is on it; sdfmt yes formats it, only once a person allowed it), fpv (5.8 GHz video receiver), mic (the microphone: levels, on|off), siggen (the C5 as a test signal generator: settings, stop; start only once a person allowed it), net (FREEDRIVER: net list, the open networks and which reach the internet; net on, the check, and net one <bssid>, a check of that one, only once a person allowed them), c5boot, blue, uiopen, uitap, uiswipe, uihold, uipinch, uibtn, uiscreen (the 320x172 screen), map, mapopen, maplayer, mapopt, mapsd, maphome, mesh, rstatus, ralias, raudio, rident, rlocate, rpreset, rreboot, rwd, meshpush, mfadd, mfdel, alias (alias list: every name), nodealias, audio, ident, locate, preset, reboot, wifi, faa (faa list: every FAA record), faaput, dash list (the DASH screen's newest catches), det log (the catches kept for the phone app). A command with no or wrong arguments prints its usage. Irreversible ones (wipe, rwipe, capdel <name> and capdel * for every capture, logdel, sdfmt yes, fw*, meshkey, ble forget) are refused unless a person allowed them.","inputSchema":{"type":"object","properties":{"command":{"type":"string","description":"The command line, e.g. \"wd on\" or \"uiopen dash 5\""}},"required":["command"]}},{"name":"wardrive","title":"Wardriver","description":"Turns the wardriver on or off, sets its Wi-Fi channels, or reports it: how many Wi-Fi, BLE and 802.15.4 devices it has, its channels and GPS. Its sightings stream to the phone app, which catches up on any it missed.","inputSchema":{"type":"object","properties":{"action":{"type":"string","enum":["status","on","off"]},"channels":{"type":"string","description":"Wi-Fi channels: all, 6, 1-6 or 1,6,11"}}}},{"name":"open_app","title":"Open a screen","description":"Shows an app on the Recon's own screen. dash also takes a view.","inputSchema":{"type":"object","properties":{"app":{"type":"string","enum":["home","live","fpv","modes","pcap","dash","mesh","settings","about","wardrive","sensors","mcp","mic"]},"view":{"type":"string","enum":["overview","alerts","devices","fleet","drones","map"]}},"required":["app"]}},{"name":"grove_sensors","title":"Grove sensors","description":"What is plugged into the Recon's Grove port (M5Stack and Seeed I2C units, found by themselves) and its latest readings: temperature, humidity, pressure, CO2, TVOC, light, IR temperature, heading, acceleration, colour.","inputSchema":{"type":"object","properties":{}}},{"name":"set_theme","title":"Screen theme","description":"Sets the Recon's screen colours: 1 RECON, 2 NEON, 3 SYNTH, 4 GRID, 5 MIAMI, 6 ICE, 7 PLASMA, 8 ABYSS, 9 AURORA, 10 COBALT, 11 OUTRUN, 12 BLACKLIGHT (a number or a name).","inputSchema":{"type":"object","properties":{"theme":{"type":"string"}},"required":["theme"]}},{"name":"identify","title":"Identify","description":"Flashes the Recon's LEDs and sounds its buzzer so a person can find it.","inputSchema":{"type":"object","properties":{"seconds":{"type":"integer","minimum":1,"maximum":120}}}}]""")
INSTRUCTIONS = (
    "OUI SPY Recon: a handheld ESP32-S3 (screen, a long-range ESP-NOW mesh, the phone's Bluetooth link, GPS from "
    "the phone or onboard) with an ESP32-C5 co-processor that scans BLE, Wi-Fi 2.4 and 5 GHz and 802.15.4, receives "
    "5.8 GHz FPV video and reads Grove sensors; the bare OUI SPY board is the same without the screen and the C5. "
    "Start with recon_status. recon_read runs console commands that only read; recon_command runs any console "
    "command, so it can do anything a person can (a command run with no or wrong arguments prints its usage). "
    "Every call needs its grants, which a person sets on the Recon (SETTINGS > MCP) or in the phone app: DEVICES, "
    "DRONES, WARDRIVE, SENSORS, LOCATION, MESH, CAPTURES, CONTROL, IRREVERSIBLE. A refused call names the missing "
    "grant: tell the user which one, and do not retry it. Positions come through only while LOCATION is on; "
    "otherwise they read [location off]: say so, and do not guess where anything is. This bridge reaches the Recon "
    "over USB (or through the OUI SPY desktop app while it holds the port) only during a call; if a call says the "
    "Recon is not here or MCP is off, tell the user exactly what it says."
)

# What each tool is, for clients that auto-approve read-only tools and ask before destructive ones
ANNOTATIONS = {
    "recon_status": dict(read_only_hint=True, destructive_hint=False, idempotent_hint=True, open_world_hint=False),
    "grove_sensors": dict(read_only_hint=True, destructive_hint=False, idempotent_hint=True, open_world_hint=False),
    "recon_read": dict(read_only_hint=True, destructive_hint=False, idempotent_hint=True, open_world_hint=False),
    "list_boards": dict(read_only_hint=True, destructive_hint=False, idempotent_hint=True, open_world_hint=False),
    "wardrive": dict(read_only_hint=False, destructive_hint=False, idempotent_hint=True, open_world_hint=False),
    "open_app": dict(read_only_hint=False, destructive_hint=False, idempotent_hint=True, open_world_hint=False),
    "set_theme": dict(read_only_hint=False, destructive_hint=False, idempotent_hint=True, open_world_hint=False),
    "identify": dict(read_only_hint=False, destructive_hint=False, idempotent_hint=False, open_world_hint=False),
    "recon_command": dict(read_only_hint=False, destructive_hint=True, idempotent_hint=False, open_world_hint=True),
}

BRIDGE_TOOLS = [
    {"name": "recon_read", "title": "Read from the Recon",
     "description": "Runs one console command that only reads (status, wd, rid, det, filters, capfiles, logfiles, "
                    "mesh, gps, bat, c5, ble, theme ...) and returns what it printed. A command that would change "
                    "something is refused here: use recon_command for those. The grants still apply.",
     "inputSchema": {"type": "object", "properties": {"command": {"type": "string", "description": "e.g. \"wd\", \"rid\" or \"det devices\""}},
                     "required": ["command"]}},
    {"name": "list_boards", "title": "Recons on this computer",
     "description": "The OUI SPY boards this computer can reach now: their USB serial numbers, ports and what they "
                    "are (the Recon's display S3, its C5, a bare OUI SPY), and whether the OUI SPY desktop app is "
                    "relaying for them. Takes a few seconds the first time it meets a new port.",
     "inputSchema": {"type": "object", "properties": {}},
     "outputSchema": {"type": "object", "properties": {
         "boards": {"type": "array", "items": {"type": "object", "properties": {
             "serial": {"type": "string"}, "port": {"type": "string"}, "role": {"type": "string"},
             "kind": {"type": "string"}, "chosen": {"type": "boolean"}}}},
         "relay": {"type": ["object", "null"]}, "note": {"type": "string"}}}},
]


def log(verbose, *a):
    if verbose:
        print("ouispy_mcp_bridge:", *a, file=sys.stderr, flush=True)


def norm_serial(s):
    """A USB serial number compared without separators or case (Windows may drop the colons)."""
    return re.sub(r"[^0-9A-F]", "", (s or "").upper())


# ------------------------------------------------------------------ what a command needs granted
# The firmware's rules (lib/recon_shell/src/mcp_grants.c) and the phone app's (reconCommandNeeds),
# checked against the same fixture (test/host/fixtures/mcp_needs.tsv, tools/test_bridge.py). The
# bridge uses them only to keep recon_read to commands that read; the Recon enforces the grants.
_HEALTH = {"status", "mode", "bat", "c5", "version", "help", "mcp"}
_IRREVERSIBLE = {"wipe", "rwipe", "capdel", "logdel", "meshkey", "provisiondone", "blepin"}
_OTHER_NODES = {"rstatus", "ralias", "raudio", "rident", "rlocate", "rpreset", "rreboot", "rwd", "meshpush",
                "mfadd", "mfdel", "nodealias"}
_SCREENS = {"uiopen", "uitap", "uiswipe", "uihold", "uipinch", "map", "mapopen", "maplayer", "mapopt", "mapsd",
            "maphome"}
GRANT_ORDER = ["devices", "drones", "wardrive", "sensors", "loc", "mesh", "files", "control", "danger"]


def command_needs(line):
    w = (line or "").strip().lower().split()
    v = w[0] if w else ""
    bare = len(w) <= 1
    rest = " ".join(w[1:])
    if v in _IRREVERSIBLE or v.startswith("fw") or (v == "ble" and (rest.startswith("forget") or rest == "0")):
        return {"danger"}
    if v == "siggen":
        return set() if bare else ({"control", "danger"} if rest.startswith("start") else {"control"})
    if v == "net":  # FREEDRIVER: its networks and checks read; net on (net one: one of them) joins open networks: a person's to press
        if bare or rest in ("list", "log"):
            return {"wardrive"}
        return {"wardrive", "control", "danger"} if rest.startswith("on") else {"wardrive", "control"}
    if v == "skey":  # the sound key: its state read; stopping it; giving, taking, sending or accepting one hands the fleet key on, as meshkey does
        return {"mesh"} if bare or rest == "stats" else ({"mesh", "control"} if rest in ("stop", "decline") else {"danger"})
    if v == "sdfmt":  # the card in the slot, its size and what kind it is; sdfmt yes formats it
        return set() if bare else {"danger"}
    if v in _HEALTH or (v in ("ble", "theme", "tempunit", "carmode", "gps", "log") and bare):
        return set()
    if v in _OTHER_NODES:
        return {"mesh"}
    if v in ("mesh", "meshcount"):   # meshcount: the link counters read; meshcount clear zeroes them
        return {"mesh"} if bare else {"mesh", "control"}
    if v == "wd":
        return {"wardrive"} if bare or rest == "status" else {"wardrive", "control"}
    if v == "rid":
        return {"drones"} if bare else {"drones", "control"}
    # grove: the Grove port read; grove cam alone lists the UnitV2's functions; grove thermal counts a
    # thermal camera's frames; grove send puts a message on the serial unit's mesh; grove cam <function>
    # and grove tare change the unit; grove mode alone reads the port's mode, grove mode <mode> sets it
    if v == "grove":
        if bare or rest in ("cam", "thermal", "mode"):
            return {"sensors"}
        return {"sensors", "mesh", "control"} if rest.startswith("send") else {"sensors", "control"}
    if v == "tracker":   # how fast the radars' people come and the motion tracker draws them
        return {"sensors"} if bare else {"sensors", "control"}
    if v == "rarray":    # the radar arrays PRESENCE draws: listed; set, deleted or cleared
        return {"sensors"} if bare or rest == "list" else {"sensors", "control"}
    if v == "faaput":
        return {"drones", "control"}
    if v in ("det", "fox"):
        return {"devices"} if bare or rest in ("devices", "filters", "near") else {"devices", "control"}
    if v in ("filters", "flock"):
        return {"devices"} if bare or rest == "ouis" else {"devices", "control"}
    if v == "alias":
        return {"devices", "control"}
    if v in ("capfiles", "logfiles", "capget", "logget"):
        return {"files"}
    if v in ("pcap", "sniff"):
        return {"files"} if bare else {"files", "control"}
    if v == "capstop":
        return {"files", "control"}
    return {"control"}  # the screens and everything else change something


# ------------------------------------------------------------------ the tool list
def firmware_tools():
    """The Recon's tool list from rb_mcp.cpp, when this file sits in the repo (tools/ beside lib/).
    The file holds the bare OUI SPY's list first and the Recon's second: take the Recon's."""
    p = os.path.join(HERE, "..", "lib", "recon_shell", "src", "rb_mcp.cpp")
    try:
        s = open(p, encoding="utf-8").read()
    except OSError:
        return None
    best = None
    for m in re.finditer(r'static const char k_tools\[\] = R"JSON\((.*?)\)JSON";', s, re.S):
        try:
            t = json.loads(m.group(1).replace("\n", ""))
        except ValueError:
            continue
        if best is None or len(t) > len(best):
            best = t
    return best


def load_tools():
    try:
        with open(TOOLS_CACHE, encoding="utf-8") as f:
            t = json.load(f)
        if isinstance(t, dict):
            t = t.get("tools")
        if isinstance(t, list) and t:
            return t
    except (OSError, ValueError):
        pass
    return firmware_tools() or BUILTIN_TOOLS


def save_json(path, obj):
    try:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        tmp = path + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(obj, f)
        os.replace(tmp, path)
    except OSError:
        pass


def load_json(path, default):
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


# ------------------------------------------------------------------ finding the Recon
def espressif_ports():
    if not list_ports:
        return []
    return [p for p in list_ports.comports() if p.vid == ESPRESSIF_VID]


def listen_role(device, secs, verbose):
    """What a port is, from what it prints by itself (nothing is written): the Recon's display S3
    sends TLM lines every 5 s with its firmware kind; anything else is left alone."""
    try:
        s = serial.Serial(device, 115200, timeout=0.2, exclusive=True)
    except (serial.SerialException, OSError, ValueError) as e:
        log(verbose, "listen", device, e)
        return None, None
    buf, end = b"", time.time() + secs
    try:
        while time.time() < end:
            buf += s.read(4096)
            for line in buf.split(b"\n")[:-1]:
                t = line.decode("utf-8", "replace").strip()
                if t.startswith("TLM {"):
                    try:
                        kind = json.loads(t[4:]).get("kind", "")
                    except ValueError:
                        continue
                    return ("s3" if kind else "other"), kind
                if t.startswith("C5SCAN {") or t.startswith("C5DEV {"):
                    return "s3", "reconblue"          # the S3 relays its C5's lines
            buf = buf.split(b"\n")[-1]
    finally:
        s.close()
    return None, None


QUIET_S = 600     # a port that said nothing is listened to again only after this long


def find_boards(args, probe=True, full=False):
    """[{serial, port, role, kind}] for every Espressif port. Roles come from --serial, the cache,
    or listening (never writing) to a port not met before; a port that stays quiet (the C5, another
    board) is remembered as such for a while. Unless full, nothing is listened to while a known
    display (S3) is plugged in."""
    known = load_json(BOARDS_CACHE, {})
    ports = espressif_ports()
    now = time.time()
    have_s3 = any((known.get(norm_serial(p.serial_number)) or {}).get("role") == "s3" for p in ports)
    out, changed = [], False
    for p in ports:
        sn = norm_serial(p.serial_number)
        rec = dict(known.get(sn) or {})
        if args.serial and sn == norm_serial(args.serial):
            rec["role"] = "s3"
        role = rec.get("role")
        stale_quiet = role == "quiet" and now - rec.get("at", 0) > QUIET_S
        if probe and (not role or stale_quiet) and (full or not have_s3):
            role, kind = listen_role(p.device, args.listen, args.verbose)
            rec.update(role=role or "quiet", kind=kind or "", at=int(now))
            known[sn] = rec
            changed = True
            have_s3 = have_s3 or role == "s3"
        out.append({"serial": p.serial_number or "", "port": p.device, "role": rec.get("role", "unknown"),
                    "kind": rec.get("kind", "")})
    if changed:
        save_json(BOARDS_CACHE, known)
    return out


def relay_info(verbose=False):
    """The desktop app's relay, if it is running: {port, token, serial, pid}."""
    r = load_json(RELAY_FILE, None)
    if not isinstance(r, dict) or not r.get("port") or not r.get("token"):
        return None
    pid = r.get("pid")
    if isinstance(pid, int) and pid > 0 and os.name != "nt":
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            log(verbose, "relay file left by a stopped app")
            return None
        except PermissionError:
            pass
    return r


# ------------------------------------------------------------------ the links
class Link:
    """One call's connection to the Recon's console (opened for the call, closed after)."""

    def send(self, msg):
        self._write((json.dumps(msg, separators=(",", ":")) + "\n").encode("utf-8"))

    def wait(self, rid, timeout):
        """The JSON-RPC reply with this id; the console's other lines are passed over."""
        end = time.time() + timeout
        while time.time() < end:
            chunk = self._read()
            if chunk:
                self.buf += chunk
            while b"\n" in self.buf:
                line, self.buf = self.buf.split(b"\n", 1)
                text = line.decode("utf-8", "replace").strip()
                if not (text.startswith("{") and '"jsonrpc"' in text):
                    continue
                try:
                    msg = json.loads(text)
                except ValueError:
                    continue
                if msg.get("id") == rid:
                    return msg
        return None


class SerialLink(Link):
    def __init__(self, port):
        self.buf = b""
        self.s = serial.serial_for_url(port, baudrate=115200, timeout=0.1, do_not_open=True)
        if not port.startswith(("socket://", "loop://", "rfc2217://")):
            self.s.exclusive = True               # a second client waits its turn instead of colliding
        self.s.open()
        self.via = "usb " + port

    def _write(self, b):
        self.s.write(b)
        self.s.flush()

    def _read(self):
        return self.s.read(4096)

    def close(self):
        try:
            self.s.close()
        except Exception:
            pass


class RelayLink(Link):
    """Through the OUI SPY desktop app, which holds the port (its relay, on localhost)."""

    def __init__(self, info):
        self.buf = b""
        self.sock = socket.create_connection(("127.0.0.1", int(info["port"])), timeout=3)
        self.sock.settimeout(0.1)
        self._write((json.dumps({"relay": 1, "token": info["token"]}) + "\n").encode())
        hello, end = b"", time.time() + 3
        while b"\n" not in hello and time.time() < end:
            hello += self._read()
        line, _, self.buf = hello.partition(b"\n")
        try:
            ok = json.loads(line.decode()).get("ok")
        except ValueError:
            ok = False
        if not ok:
            self.close()
            raise ConnectionError("the OUI SPY app refused the relay (an old token?)")
        self.via = "the OUI SPY app"

    def _write(self, b):
        self.sock.sendall(b)

    def _read(self):
        try:
            return self.sock.recv(4096)
        except socket.timeout:
            return b""

    def close(self):
        try:
            self.sock.close()
        except Exception:
            pass


class Refusal(Exception):
    """A call that cannot reach the Recon: the text says what to do."""


NOT_HERE = ("The Recon isn't on this computer's USB right now. Plug its display's USB-C (the S3) into this "
            "computer, or open the OUI SPY desktop app with Board on USB on (the app then relays MCP), and try again.")


def busy_text(port, e):
    s = str(e)
    if "ermission" in s or "EACCES" in s:
        if sys.platform.startswith("linux"):
            return ("This computer won't let the bridge open %s (%s). On Linux: add yourself to the dialout group "
                    "(sudo usermod -aG dialout $USER), log out and back in, and try again." % (port, s))
        return "This computer won't let the bridge open %s (%s)." % (port, s)
    return ("The Recon's port %s is in use (%s): the OUI SPY desktop app (Board on USB: keep the app open, it "
            "relays MCP), a flash, a serial monitor or another AI client. Try again when it is free." % (port, s))


# ------------------------------------------------------------------ the bridge
class Bridge:
    def __init__(self, args):
        self.args = args
        self.tools = load_tools()
        self.lock = threading.Lock()              # the Recon answers one call at a time
        self.fresh_list = False
        self.seq = 0
        self.client_name = "ouispy_mcp_bridge"
        self.list_changed = False

    def next_id(self, what):
        self.seq += 1
        return "bridge-%s-%d" % (what, self.seq)

    # which link: the app's relay, the given port, or the Recon found among the ports
    def open_link(self):
        r = relay_info(self.args.verbose)
        if r and (not self.args.serial or norm_serial(r.get("serial")) in ("", norm_serial(self.args.serial))):
            try:
                return RelayLink(r)
            except (OSError, ConnectionError) as e:
                log(self.args.verbose, "relay:", e)
        if serial is None:
            raise Refusal("The bridge runs without pyserial. Start it with uv (uv run --script %s), which brings "
                          "it, or pip install pyserial." % os.path.basename(__file__))
        port = self.args.port
        if not port:
            boards = find_boards(self.args)
            s3 = [b for b in boards if b["role"] == "s3"]
            if self.args.serial:
                s3 = [b for b in boards if norm_serial(b["serial"]) == norm_serial(self.args.serial)]
            if not s3:
                if boards:
                    raise Refusal(NOT_HERE + " (Espressif ports here: %s; none answered as the Recon's display. If "
                                  "its USB switch is on the C5, move it to the S3.)" %
                                  ", ".join("%s %s" % (b["port"], b["role"]) for b in boards))
                raise Refusal(NOT_HERE)
            port = s3[0]["port"]
        try:
            return SerialLink(port)
        except (serial.SerialException, OSError) as e:
            raise Refusal(busy_text(port, e))

    def call_firmware(self, name, arguments):
        """tools/call on the Recon: (result dict) or raises Refusal."""
        with self.lock:
            link = self.open_link()
            try:
                iid = self.next_id("init")                # the Recon logs who connected (its MCP screen)
                link.send({"jsonrpc": "2.0", "id": iid, "method": "initialize",
                           "params": {"protocolVersion": FIRMWARE_VERSION, "capabilities": {},
                                      "clientInfo": {"name": self.client_name, "version": "bridge-2"}}})
                init = link.wait(iid, 6)
                if init is None:
                    raise Refusal("No MCP answer over %s. It may be the C5 (put the USB switch on the S3), or "
                                  "firmware from before MCP: update the Recon from the phone app." % link.via)
                if "error" in init:
                    m = init["error"].get("message", "MCP refused")
                    if init["error"].get("code") == -32001 and "SETTINGS > MCP" not in m:
                        m += " (switch MCP on: SETTINGS > MCP on the Recon, or Settings > MCP in the phone app)"
                    raise Refusal(m)
                link.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
                if not self.fresh_list:
                    lid = self.next_id("list")
                    link.send({"jsonrpc": "2.0", "id": lid, "method": "tools/list"})
                    lst = link.wait(lid, 6)
                    tools = ((lst or {}).get("result") or {}).get("tools")
                    if isinstance(tools, list) and tools:
                        self.fresh_list = True
                        save_json(TOOLS_CACHE, {"tools": tools, "at": int(time.time())})
                        if tools != self.tools:
                            self.tools = tools
                            self.list_changed = True
                cid = self.next_id("call")
                link.send({"jsonrpc": "2.0", "id": cid, "method": "tools/call",
                           "params": {"name": name, "arguments": arguments or {}}})
                rep = link.wait(cid, self.args.timeout)
                if rep is None:
                    raise Refusal("The Recon did not answer within %d s." % self.args.timeout)
                if "error" in rep:
                    raise Refusal(rep["error"].get("message", "the Recon refused the call"))
                return rep.get("result", {})
            except (OSError, serial.SerialException if serial else OSError) as e:
                raise Refusal("The link to the Recon went away during the call (%s)." % e)
            finally:
                link.close()

    def boards(self):
        r = relay_info(self.args.verbose)
        boards = find_boards(self.args, full=True) if serial else []
        chosen = None
        for b in boards:
            if b["role"] == "s3" and (not self.args.serial or norm_serial(b["serial"]) == norm_serial(self.args.serial)):
                chosen = chosen or b
        for b in boards:
            b["chosen"] = b is chosen
        note = ("the OUI SPY app is relaying (its Board on USB holds the port)" if r else
                "calls go straight to %s" % chosen["port"] if chosen else NOT_HERE)
        return {"boards": boards, "relay": {"serial": r.get("serial", ""), "port": r.get("port")} if r else None,
                "note": note}


# ------------------------------------------------------------------ the MCP server (official SDK)
def make_server(b):
    import mcp_types as types
    from mcp.server import Server

    def tool_list():
        out = []
        for t in list(b.tools) + BRIDGE_TOOLS:
            ann = ANNOTATIONS.get(t["name"])
            out.append(types.Tool(
                name=t["name"], title=t.get("title"), description=t.get("description", ""),
                input_schema=t.get("inputSchema") or {"type": "object", "properties": {}},
                output_schema=t.get("outputSchema"),
                annotations=types.ToolAnnotations(title=t.get("title"), **ann) if ann else None))
        return out

    def text_result(text, error=False, structured=None):
        return types.CallToolResult(content=[types.TextContent(type="text", text=text)], is_error=error,
                                    structured_content=structured)

    def run_tool(name, args):
        """(text, is_error, structured) for a call, run in a worker thread."""
        if name == "list_boards":
            s = b.boards()
            return json.dumps(s, indent=1), False, s
        if name == "recon_read":
            cmd = str(args.get("command", "")).strip()
            needs = command_needs(cmd)
            if not cmd:
                return "command is empty", True, None
            if needs & {"control", "danger"}:
                return ("refused: '%s' would change something; recon_read only runs commands that read (use "
                        "recon_command, which needs the CONTROL grant)" % cmd), True, None
            name, args = "recon_command", {"command": cmd}
        try:
            res = b.call_firmware(name, args)
        except Refusal as e:
            return str(e), True, None
        text = "\n".join(c.get("text", "") for c in res.get("content", []) if isinstance(c, dict))
        return text, bool(res.get("isError")), res.get("structuredContent")

    async def on_list_tools(ctx, params):
        return types.ListToolsResult(tools=tool_list())

    async def on_call_tool(ctx, params):
        import anyio
        known = {t["name"] for t in b.tools} | {t["name"] for t in BRIDGE_TOOLS}
        if params.name not in known:
            return text_result("unknown tool: %s" % params.name, True)
        text, err, structured = await anyio.to_thread.run_sync(run_tool, params.name, dict(params.arguments or {}))
        if b.list_changed:
            b.list_changed = False
            try:
                await ctx.session.send_tool_list_changed()
            except Exception:
                pass                              # the stateless revision has no session to tell
        return text_result(text, err, structured)

    resources = [
        ("recon://status", "Recon status", "The Recon now (recon_status): mode, mesh, wardriver, GPS, battery, C5, "
                                           "the phone's link, theme, MCP grants", "text/plain"),
        ("recon://boards", "Boards on this computer", "The OUI SPY boards this computer reaches (list_boards)",
         "application/json"),
        ("recon://guide", "How to use the Recon over MCP", "The tools, the grants and what a refusal means",
         "text/markdown"),
    ]

    async def on_list_resources(ctx, params):
        return types.ListResourcesResult(resources=[
            types.Resource(uri=u, name=u.split("//")[1], title=t, description=d, mime_type=m) for u, t, d, m in resources])

    async def on_read_resource(ctx, params):
        import anyio
        uri = str(params.uri)
        if uri == "recon://status":
            text, _, _ = await anyio.to_thread.run_sync(run_tool, "recon_status", {})
            mime = "text/plain"
        elif uri == "recon://boards":
            text = json.dumps(await anyio.to_thread.run_sync(b.boards), indent=1)
            mime = "application/json"
        elif uri == "recon://guide":
            text = GUIDE
            mime = "text/markdown"
        else:
            raise ValueError("no such resource: %s" % uri)
        return types.ReadResourceResult(contents=[types.TextResourceContents(uri=uri, mime_type=mime, text=text)])

    prompts = {
        "health_check": ("Recon health check", "Check the Recon end to end and say what needs attention.",
                         "Check my OUI SPY Recon: call recon_status, then tell me in a few lines its mode, battery, "
                         "the C5 co-processor, the phone's Bluetooth link, the mesh, the wardriver and which MCP "
                         "grants are on. Flag anything that looks wrong and say how to fix it. Change nothing."),
        "drone_watch": ("Drone watch", "Remote ID drones and pilots the Recon hears now.",
                        "Use recon_read with the command rid to list the Remote ID drones the Recon hears now: each "
                        "drone's ID, how long ago it was heard and its height and speed. Positions only if they come "
                        "through (LOCATION granted). Change nothing."),
        "wardrive_session": ("Wardrive session", "Report the wardriver, and switch it on if I ask.",
                             "Report my Recon's wardriver with the wardrive tool (action status): its counts of "
                             "Wi-Fi, BLE and 802.15.4 devices and its channels. If I asked to start or stop it, do "
                             "that with the wardrive tool and report again."),
    }

    async def on_list_prompts(ctx, params):
        return types.ListPromptsResult(prompts=[
            types.Prompt(name=k, title=v[0], description=v[1], arguments=[]) for k, v in prompts.items()])

    async def on_get_prompt(ctx, params):
        p = prompts.get(params.name)
        if p is None:
            raise ValueError("no such prompt: %s" % params.name)
        return types.GetPromptResult(description=p[1], messages=[
            types.PromptMessage(role="user", content=types.TextContent(type="text", text=p[2]))])

    return Server("oui-spy-recon", version="bridge-2", instructions=INSTRUCTIONS,
                  on_list_tools=on_list_tools, on_call_tool=on_call_tool,
                  on_list_resources=on_list_resources, on_read_resource=on_read_resource,
                  on_list_prompts=on_list_prompts, on_get_prompt=on_get_prompt)


GUIDE = """# The OUI SPY Recon over MCP

- Start with `recon_status`: everything about the Recon now. It needs no grant.
- `recon_read` runs console commands that only read; `recon_command` runs any command.
- Every call needs its grants, set by a person on the Recon (SETTINGS > MCP) or in the phone app:
  DEVICES (detections), DRONES (Remote ID), WARDRIVE, SENSORS, LOCATION (positions), MESH (other
  nodes), CAPTURES (pcap files and card logs), CONTROL (changing anything), IRREVERSIBLE (wipe,
  firmware, the mesh key, forgetting phones, transmitting).
- A refused call names the missing grant. Tell the person which one; do not retry it.
- Without LOCATION every position reads [location off]: never guess one.
"""


# ------------------------------------------------------------------ the command line
def doctor(args):
    me = os.path.abspath(__file__)
    uv = shutil.which("uv")
    print("OUI SPY Recon MCP bridge (bridge-2)")
    print("  python   %s %s" % (sys.version.split()[0], sys.executable))
    print("  uv       %s" % (uv or "not found: install it from https://docs.astral.sh/uv/ (brew install uv on a Mac)"))
    print("  pyserial %s" % (getattr(serial, "__version__", "missing") if serial else "missing"))
    try:
        import importlib.metadata as md
        print("  mcp      %s" % md.version("mcp"))
    except Exception:
        print("  mcp      missing (run with uv: it brings it)")
    r = relay_info()
    print("  relay    %s" % ("the OUI SPY app, port %s, for %s" % (r["port"], r.get("serial", "?")) if r else "none (the app is not holding the port)"))
    boards = find_boards(args, full=True) if serial else []
    for bd in boards:
        print("  board    %-28s %-20s %s %s" % (bd["port"], bd["serial"], bd["role"], bd["kind"]))
    if not boards:
        print("  board    none on USB")
    cmd = 'uv run --script "%s"' % me
    print()
    print("Claude Code (every project):")
    print("  claude mcp add --scope user oui-spy-recon -- uv run --script %s" % me)
    print("Claude Desktop (Settings > Developer > Edit Config, claude_desktop_config.json):")
    print('  "mcpServers": {"oui-spy-recon": {"command": "%s", "args": ["run", "--script", "%s"]}}' % (uv or "uv", me))
    print("Codex:")
    print("  codex mcp add oui-spy-recon -- uv run --script %s" % me)
    print("VS Code:")
    print("  code --add-mcp '%s'" % json.dumps({"name": "oui-spy-recon", "command": uv or "uv",
                                                 "args": ["run", "--script", me]}))
    print("Any other client: the command  %s" % cmd)
    return 0


def main():
    ap = argparse.ArgumentParser(description="The OUI SPY Recon as an MCP server over USB (stdio)")
    ap.add_argument("--serial", help="the Recon S3's USB serial number (optional: found by itself; see --list)")
    ap.add_argument("--port", help="the Recon's serial port by name, or a pyserial URL (tests)")
    ap.add_argument("--timeout", type=int, default=20, help="seconds a call may take (default 20)")
    ap.add_argument("--listen", type=float, default=6.0, help="seconds to listen to a new port to learn what it is")
    ap.add_argument("--list", action="store_true", help="list Espressif USB ports and what they are")
    ap.add_argument("--doctor", action="store_true", help="what the bridge finds, and the setup line for each client")
    ap.add_argument("--verbose", action="store_true", help="what the bridge does, on stderr")
    args = ap.parse_args()
    if args.doctor:
        return doctor(args)
    if args.list:
        boards = find_boards(args, full=True) if serial else []
        for bd in boards:
            print("%s  serial %s  %s %s" % (bd["port"], bd["serial"], bd["role"], bd["kind"]))
        if not boards:
            print("no Espressif USB ports (is the Recon plugged in?)")
        return 0
    try:
        import anyio
        from mcp.server.stdio import stdio_server
    except ImportError:
        print("ouispy_mcp_bridge: the MCP SDK is missing. Run it with uv: uv run --script %s" % __file__, file=sys.stderr)
        return 2
    b = Bridge(args)
    server = make_server(b)

    async def run():
        async with stdio_server() as (rd, wr):
            await server.run(rd, wr, server.create_initialization_options())

    anyio.run(run)
    return 0


if __name__ == "__main__":
    sys.exit(main())
