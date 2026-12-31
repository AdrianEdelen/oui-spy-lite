#!/usr/bin/env -S uv run --script --quiet
# /// script
# requires-python = ">=3.11"
# dependencies = ["mcp>=2.3,<3", "pyserial>=3.5"]
# ///
"""Tests of tools/ouispy_mcp_bridge.py, no hardware needed:

  uv run --script tools/test_bridge.py

- What a console command needs granted, against test/host/fixtures/mcp_needs.tsv (the same file the
  firmware's mcp_grants.c and the phone app's reconCommandNeeds are checked against).
- The firmware tool list read from rb_mcp.cpp is the Recon's (not the bare OUI SPY's).
- End to end through the official MCP SDK's client, in both protocol eras (the initialize handshake
  and 2026-07-28): the bridge spawned over stdio, talking to a fake Recon on a socket that speaks the
  firmware's MCP lines between console noise: tools and their annotations, a call, recon_read
  refusing a change, resources, prompts.
- The OUI SPY desktop app's relay: the bridge finds ~/.cache/ouispy/relay.json and goes through it,
  token first; a wrong token is refused.
- MCP switched off on the Recon: the call says how to switch it on.
"""
import json
import os
import socket
import sys
import tempfile
import threading

import anyio

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ouispy_mcp_bridge as B  # noqa: E402

FIXTURE = os.path.join(HERE, "..", "test", "host", "fixtures", "mcp_needs.tsv")
fails = checks = 0


def check(ok, what):
    global fails, checks
    checks += 1
    if not ok:
        fails += 1
        print("FAIL", what)


# ------------------------------------------------------------------ a fake Recon
class FakeRecon:
    """Speaks the firmware's MCP (one JSON-RPC line each way) with console noise between, on a
    TCP socket the bridge opens as socket://; or, as a relay, wants the app's hello first."""

    def __init__(self, on=True, relay_token=None):
        self.on, self.relay_token = on, relay_token
        self.calls = []
        self.srv = socket.socket()
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(4)
        self.port = self.srv.getsockname()[1]
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        while True:
            try:
                c, _ = self.srv.accept()
            except OSError:
                return
            threading.Thread(target=self.conn, args=(c,), daemon=True).start()

    def conn(self, c):
        f = c.makefile("rwb", buffering=0)
        hello_needed = self.relay_token is not None
        for raw in f:
            line = raw.decode().strip()
            if not line:
                continue
            msg = json.loads(line) if line.startswith("{") else {}
            if hello_needed:
                ok = msg.get("relay") == 1 and msg.get("token") == self.relay_token
                f.write((json.dumps({"relay": 1, "ok": ok}) + "\n").encode())
                if not ok:
                    c.close()
                    return
                hello_needed = False
                continue
            f.write(b'TLM {"v":1,"id":"FAKE01","kind":"reconblue","up":12}\nGPS {"fix":0}\n')
            rid, method = msg.get("id"), msg.get("method")
            if rid is None:
                continue
            if not self.on:
                rep = {"jsonrpc": "2.0", "id": rid, "error": {"code": -32001, "message": "MCP is switched off on this Recon"}}
            elif method == "initialize":
                rep = {"jsonrpc": "2.0", "id": rid, "result": {"protocolVersion": "2025-06-18", "capabilities": {"tools": {}},
                                                              "serverInfo": {"name": "oui-spy-recon", "version": "fake"}}}
            elif method == "tools/list":
                rep = {"jsonrpc": "2.0", "id": rid, "result": {"tools": B.firmware_tools() or B.BUILTIN_TOOLS}}
            elif method == "tools/call":
                p = msg.get("params") or {}
                self.calls.append((p.get("name"), p.get("arguments")))
                text = "## status\nOK fake %s %s" % (p.get("name"), json.dumps(p.get("arguments") or {}))
                rep = {"jsonrpc": "2.0", "id": rid, "result": {"content": [{"type": "text", "text": text}], "isError": False}}
            else:
                rep = {"jsonrpc": "2.0", "id": rid, "error": {"code": -32601, "message": "Method not found"}}
            f.write((json.dumps(rep) + "\n").encode())


def bridge_params(home, *args):
    from mcp.client.stdio import StdioServerParameters
    env = dict(os.environ, HOME=home, USERPROFILE=home)
    return StdioServerParameters(command=sys.executable, args=[os.path.join(HERE, "ouispy_mcp_bridge.py"), *args], env=env)


def text_of(res):
    return "\n".join(getattr(c, "text", "") for c in res.content)


async def end_to_end(mode, home, recon):
    from mcp.client import Client
    async with Client(bridge_params(home, "--port", "socket://127.0.0.1:%d" % recon.port), mode=mode) as cl:
        tools = (await cl.list_tools()).tools
        names = {t.name for t in tools}
        check({"recon_status", "recon_command", "wardrive", "open_app", "grove_sensors", "set_theme", "identify",
               "recon_read", "list_boards"} <= names, "%s: every tool listed (%s)" % (mode, sorted(names)))
        by = {t.name: t for t in tools}
        check(by["recon_status"].annotations and by["recon_status"].annotations.read_only_hint is True,
              "%s: recon_status is read-only" % mode)
        check(by["recon_command"].annotations and by["recon_command"].annotations.destructive_hint is True,
              "%s: recon_command is destructive" % mode)
        check(by["list_boards"].output_schema is not None, "%s: list_boards has an output schema" % mode)
        r = await cl.call_tool("recon_status", {})
        check(not r.is_error and "OK fake recon_status" in text_of(r), "%s: recon_status through the bridge: %s" % (mode, text_of(r)[:80]))
        r = await cl.call_tool("recon_read", {"command": "wd on"})
        check(r.is_error and "would change" in text_of(r), "%s: recon_read refuses a change" % mode)
        n = len(recon.calls)
        r = await cl.call_tool("recon_read", {"command": "rid"})
        check(not r.is_error and recon.calls[n:] == [("recon_command", {"command": "rid"})],
              "%s: recon_read runs a read as recon_command (%s)" % (mode, recon.calls[n:]))
        r = await cl.call_tool("recon_command", {"command": "wd on"})
        check(not r.is_error and "wd on" in text_of(r), "%s: recon_command passes through" % mode)
        res = await cl.list_resources()
        check({str(x.uri) for x in res.resources} >= {"recon://status", "recon://boards", "recon://guide"}, "%s: resources" % mode)
        g = await cl.read_resource("recon://guide")
        check("IRREVERSIBLE" in g.contents[0].text, "%s: the guide names the grants" % mode)
        pr = await cl.list_prompts()
        check({p.name for p in pr.prompts} == {"health_check", "drone_watch", "wardrive_session"}, "%s: prompts" % mode)
        gp = await cl.get_prompt("health_check", {})
        check("recon_status" in gp.messages[0].content.text, "%s: a prompt's text" % mode)


async def relay(home):
    from mcp.client import Client
    token = "a" * 32
    app = FakeRecon(relay_token=token)
    os.makedirs(os.path.join(home, ".cache", "ouispy"), exist_ok=True)
    with open(os.path.join(home, ".cache", "ouispy", "relay.json"), "w") as f:
        json.dump({"v": 1, "port": app.port, "token": token, "serial": "7C:0C:5F:00:00:01", "pid": os.getpid()}, f)
    async with Client(bridge_params(home), mode="legacy") as cl:
        r = await cl.call_tool("recon_status", {})
        check(not r.is_error and app.calls == [("recon_status", {})], "relay: the call went through the app: %s" % text_of(r)[:80])
        b = await cl.call_tool("list_boards", {})
        check(b.structured_content and b.structured_content.get("relay") is not None, "relay: list_boards reports it")
    with open(os.path.join(home, ".cache", "ouispy", "relay.json"), "w") as f:
        json.dump({"v": 1, "port": app.port, "token": "wrong", "serial": "", "pid": os.getpid()}, f)
    async with Client(bridge_params(home), mode="legacy") as cl:
        r = await cl.call_tool("recon_status", {})
        check(r.is_error and len(app.calls) == 1, "relay: a wrong token gets nothing through (%s)" % text_of(r)[:100])


async def mcp_off(home):
    from mcp.client import Client
    recon = FakeRecon(on=False)
    async with Client(bridge_params(home, "--port", "socket://127.0.0.1:%d" % recon.port), mode="legacy") as cl:
        r = await cl.call_tool("recon_status", {})
        check(r.is_error and "SETTINGS > MCP" in text_of(r), "MCP off: says how to switch it on (%s)" % text_of(r)[:100])


def main():
    rows = 0
    for line in open(FIXTURE, encoding="utf-8"):
        line = line.rstrip("\n")
        if line.startswith("#") or "\t" not in line:
            continue
        cmd, want = line.rsplit("\t", 1)
        got = [g for g in B.GRANT_ORDER if g in B.command_needs(cmd)]
        check((",".join(got) or "-") == want, "'%s' needs %s, got %s" % (cmd, want, ",".join(got) or "-"))
        rows += 1
    check(rows >= 70, "fixture rows: %d" % rows)
    ft = B.firmware_tools()
    check(ft and {"open_app", "grove_sensors"} <= {t["name"] for t in ft}, "the firmware list read is the Recon's")
    check(B.norm_serial("aa:bb:cc:01:02:03") == B.norm_serial("AABBCC010203"), "serials compare without colons")
    with tempfile.TemporaryDirectory() as home:
        recon = FakeRecon()
        for mode in ("legacy", "2026-07-28"):
            anyio.run(end_to_end, mode, home, recon)
    with tempfile.TemporaryDirectory() as home:
        anyio.run(relay, home)
    with tempfile.TemporaryDirectory() as home:
        anyio.run(mcp_off, home)
    print("%d/%d checks passed (%d fixture rows)" % (checks - fails, checks, rows))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
