#!/usr/bin/env python3
"""OUI-SPY Doctor — standalone USB serial diagnostic CLI for OUI-SPY Lite."""

from __future__ import annotations

import argparse
import glob
import json
import os
import re
import select
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

PW_RE = re.compile(r"\b(pass(?:word|wd)?|pwd|psk|appass|ap_pass)\b(\s*[:=]\s*)(.*)$", re.IGNORECASE)
PIN_RE = re.compile(r"\bblepin \d{6}\b")
BLESCAN_RE = re.compile(r"^OK blescan\s+(\d+)\s*%?(?:\s+(passive|active))?")
AUDIO_RE = re.compile(r"^OK audio\s+(?:buzzer=)?([01])\s+(?:led=)?([01])")

RESET_REASONS = {
    1: "Power-on",
    2: "External pin",
    3: "Software",
    4: "Panic / crash",
    5: "Interrupt WDT",
    6: "Task WDT",
    7: "Watchdog",
    8: "Deep sleep",
    9: "Brownout",
    10: "SDIO",
    11: "USB",
    12: "JTAG",
    13: "eFuse",
    14: "Power glitch",
    15: "CPU lockup",
}

try:
    from alert_catalog_gen import DEFAULT_CYCLE_ORDER
except ImportError:
    DEFAULT_CYCLE_ORDER = ("flock", "police", "glasses", "tracker", "follow", "drone", "hit")


def redact(line: str) -> str:
    """Strip Wi-Fi/AP passwords and BLE pairing PINs from raw console output."""
    out = PW_RE.sub(lambda m: f"{m.group(1)}{m.group(2)}***", line)
    return PIN_RE.sub("blepin ***", out)


def format_bytes(n: int) -> str:
    if n >= 1024 * 1024:
        return f"{n / (1024 * 1024):.1f} MB"
    if n >= 1024:
        return f"{n / 1024:.0f} KB"
    return f"{n} B"


def format_uptime(seconds: int) -> str:
    if seconds < 60:
        return f"{seconds}s"
    m, s = divmod(seconds, 60)
    if m < 60:
        return f"{m}m {s}s"
    h, m = divmod(m, 60)
    return f"{h}h {m}m"


@dataclass
class Check:
    id: str
    title: str
    status: str  # pass | warn | fail | skip
    summary: str
    hint: str = ""

    def to_dict(self) -> dict[str, Any]:
        return {
            "id": self.id,
            "title": self.title,
            "status": self.status,
            "summary": self.summary,
            "hint": self.hint,
        }


@dataclass
class Snapshot:
    port: str = ""
    node_id: str = ""
    kind: str = ""
    fw: str = ""
    mode: str = ""
    chip_rev: int | None = None
    cores: int | None = None
    mhz: int | None = None
    flash_mb: int | None = None
    part: str = ""
    ota_pending: bool | None = None
    reset_reason: int | None = None
    crash: str = ""
    uptime_s: int | None = None
    heap_free: int | None = None
    heap_min: int | None = None
    heap_big: int | None = None
    psram_free: int | None = None
    psram_big: int | None = None
    nvs_free: int | None = None
    nvs_used: int | None = None
    nvs_total: int | None = None
    wd_on: bool | None = None
    filters: int | None = None
    wd_wifi0: int | None = None
    wd_ble0: int | None = None
    wd_wifi1: int | None = None
    wd_ble1: int | None = None
    buzz_vol: int | None = None
    buzz_mask: int | None = None
    buzz_cat_count: int | None = None
    buzz_cat_ids: list[str] = field(default_factory=list)
    buzzer_on: bool | None = None
    led_on: bool | None = None
    ble_pct: int | None = None
    ble_passive: bool | None = None
    bat_mv: int | None = None
    bat_pct: int | None = None
    has_diag: bool = False
    has_tlm: bool = False
    has_lite_fields: bool = False
    lines_heard: int = 0
    raw_lines: list[str] = field(default_factory=list)

    @property
    def wd_wifi_delta(self) -> int | None:
        if self.wd_wifi0 is None or self.wd_wifi1 is None:
            return None
        return self.wd_wifi1 - self.wd_wifi0

    @property
    def wd_ble_delta(self) -> int | None:
        if self.wd_ble0 is None or self.wd_ble1 is None:
            return None
        return self.wd_ble1 - self.wd_ble0

    def ingest_line(self, raw_line: str) -> None:
        line = raw_line.strip()
        if not line:
            return
        self.lines_heard += 1
        if len(self.raw_lines) < 60:
            self.raw_lines.append(redact(line))
        if line.startswith("BUZZCFG "):
            data = _try_json(line[8:])
            if data is not None:
                self._apply_buzzcfg(data)
            return
        if line.startswith("DIAG "):
            data = _try_json(line[5:])
            if data is not None:
                self._apply_diag(data)
            return
        if line.startswith("TLM "):
            data = _try_json(line[4:])
            if data is not None:
                self._apply_tlm(data)
            return
        if line.startswith("RST "):
            data = _try_json(line[4:])
            if data is not None:
                self.node_id = _str(data.get("node") or data.get("id"), self.node_id)
                self.fw = _str(data.get("fw"), self.fw)
            return
        m = BLESCAN_RE.match(line)
        if m:
            self.ble_pct = int(m.group(1))
            if m.group(2):
                self.ble_passive = m.group(2) == "passive"
            return
        a = AUDIO_RE.match(line)
        if a:
            self.buzzer_on = a.group(1) == "1"
            self.led_on = a.group(2) == "1"

    def _apply_buzzcfg(self, j: dict[str, Any]) -> None:
        self.has_lite_fields = True
        if "vol" in j:
            self.buzz_vol = _int(j.get("vol"))
        if "mask" in j:
            self.buzz_mask = _int(j.get("mask"))
        if "on" in j:
            self.buzzer_on = _bool(j.get("on"))
        cats = j.get("cats")
        if isinstance(cats, list):
            ids = [str(c["id"]) for c in cats if isinstance(c, dict) and c.get("id")]
            if ids:
                self.buzz_cat_ids = ids
                self.buzz_cat_count = len(ids)

    def _apply_diag(self, j: dict[str, Any]) -> None:
        self.has_diag = True
        self.node_id = _str(j.get("id"), self.node_id)
        self.kind = _str(j.get("kind"), self.kind)
        self.fw = _str(j.get("fw"), self.fw)
        self.mode = _str(j.get("mode"), self.mode)
        self.chip_rev = _int(j.get("chip_rev")) if "chip_rev" in j else self.chip_rev
        self.cores = _int(j.get("cores")) if "cores" in j else self.cores
        self.mhz = _int(j.get("mhz")) if "mhz" in j else self.mhz
        self.flash_mb = _int(j.get("flash_mb")) if "flash_mb" in j else self.flash_mb
        self.part = _str(j.get("part"), self.part)
        if "ota_pending" in j:
            self.ota_pending = _bool(j.get("ota_pending"))
        if "reset" in j:
            self.reset_reason = _int(j.get("reset"))
        if "crash" in j:
            self.crash = str(j.get("crash") or "").strip()
        self.uptime_s = _int(j.get("up_s")) if "up_s" in j else self.uptime_s
        self.heap_free = _int(j.get("heap")) if "heap" in j else self.heap_free
        self.heap_min = _int(j.get("heap_min")) if "heap_min" in j else self.heap_min
        self.heap_big = _int(j.get("heap_big")) if "heap_big" in j else self.heap_big
        self.psram_free = _int(j.get("psram")) if "psram" in j else self.psram_free
        self.psram_big = _int(j.get("psram_big")) if "psram_big" in j else self.psram_big
        self.nvs_free = _int(j.get("nvs_free")) if "nvs_free" in j else self.nvs_free
        self.nvs_used = _int(j.get("nvs_used")) if "nvs_used" in j else self.nvs_used
        self.nvs_total = _int(j.get("nvs_tot")) if "nvs_tot" in j else self.nvs_total
        if "wd" in j:
            self.wd_on = _bool(j.get("wd"))
        if "filters" in j:
            self.filters = _int(j.get("filters"))
        if "bvol" in j and "bmask" in j:
            self.has_lite_fields = True
            self.buzz_vol = _int(j.get("bvol"))
            self.buzz_mask = _int(j.get("bmask"))
        if "bcats" in j:
            self.buzz_cat_count = _int(j.get("bcats"))
        if "bon" in j:
            self.buzzer_on = _bool(j.get("bon"))
        if "lon" in j:
            self.led_on = _bool(j.get("lon"))
        if "ble_pct" in j:
            self.ble_pct = _int(j.get("ble_pct"))
        if "ble_passive" in j:
            self.ble_passive = _bool(j.get("ble_passive"))

    def _apply_tlm(self, j: dict[str, Any]) -> None:
        self.has_tlm = True
        self.node_id = _str(j.get("id"), self.node_id)
        self.kind = _str(j.get("kind"), self.kind)
        self.mode = _str(j.get("app"), self.mode)
        if self.uptime_s is None:
            self.uptime_s = _int(j.get("up"))
        if self.heap_free is None:
            self.heap_free = _int(j.get("heap"))
        if self.nvs_free is None:
            self.nvs_free = _int(j.get("nvs"))
        if self.filters is None:
            self.filters = _int(j.get("filters"))
        if "wdon" in j:
            self.wd_on = _bool(j.get("wdon"))
        if "bvol" in j and "bmask" in j:
            self.has_lite_fields = True
            self.buzz_vol = _int(j.get("bvol"))
            self.buzz_mask = _int(j.get("bmask"))
        if "bon" in j:
            self.buzzer_on = _bool(j.get("bon"))
        if "lon" in j:
            self.led_on = _bool(j.get("lon"))
        if "bat_mv" in j:
            self.bat_mv = _int(j.get("bat_mv"))
        if "bat_pct" in j:
            self.bat_pct = _int(j.get("bat_pct"))
        wd = j.get("wd")
        if isinstance(wd, list) and len(wd) >= 2:
            w, b = _int(wd[0]), _int(wd[1])
            if w is not None and b is not None:
                if self.wd_wifi0 is None:
                    self.wd_wifi0 = w
                    self.wd_ble0 = b
                self.wd_wifi1 = w
                self.wd_ble1 = b


def evaluate(s: Snapshot) -> list[Check]:
    """Run the 9 board diagnostic checks on a collected Snapshot."""
    checks: list[Check] = []

    # 1. Link & Console
    if s.lines_heard == 0 and not s.has_tlm and not s.has_diag:
        checks.append(Check(
            "link", "Link & Console", "fail",
            "Board did not answer console commands.",
            "Check your USB data cable and serial port permissions.",
        ))
    elif not s.has_tlm and not s.has_diag:
        checks.append(Check(
            "link", "Link & Console", "warn",
            f"Heard {s.lines_heard} line(s), but no TLM/DIAG JSON.",
            "Verify the board is running OUI-SPY Lite firmware rather than legacy firmware.",
        ))
    else:
        via = f" via {s.port}" if s.port else ""
        checks.append(Check(
            "link", "Link & Console", "pass",
            f"Connected{via} · {s.lines_heard} console line(s) received.",
        ))

    # 2. Firmware & Identity
    if not s.kind and not s.fw:
        checks.append(Check(
            "identity", "Firmware & Identity", "fail",
            "Could not determine firmware kind or build stamp.",
            "Reconnect the board or flash OUI-SPY Lite firmware.",
        ))
    elif s.kind == "ouispyblue" and (not s.has_diag or not s.has_lite_fields):
        fw_part = f" ({s.fw})" if s.fw else ""
        checks.append(Check(
            "identity", "Firmware & Identity", "warn",
            f"Stock ouispyblue{fw_part} without Lite diagnostics.",
            "Install OUI-SPY Lite firmware to unlock volume, distinct beeps, and full Doctor checks.",
        ))
    else:
        parts = [s.kind or "unknown"]
        if s.fw:
            parts.append(s.fw)
        if s.node_id:
            parts.append(s.node_id)
        checks.append(Check("identity", "Firmware & Identity", "pass", " · ".join(parts)))

    # 3. Memory & Storage
    if s.heap_free is None and s.nvs_free is None:
        checks.append(Check("memory", "Memory & Storage", "skip", "No heap or NVS stats received."))
    else:
        parts = []
        if s.heap_free is not None:
            parts.append(f"Heap {format_bytes(s.heap_free)}")
        if s.heap_min is not None:
            parts.append(f"min {format_bytes(s.heap_min)}")
        if s.heap_big is not None:
            parts.append(f"block {format_bytes(s.heap_big)}")
        if s.psram_free is not None and s.psram_free > 0:
            parts.append(f"PSRAM {format_bytes(s.psram_free)}")
        if s.nvs_free is not None:
            tot = f"/{s.nvs_total}" if s.nvs_total is not None else ""
            parts.append(f"NVS {s.nvs_free}{tot} free")
        if s.part:
            parts.append(s.part)
        summary = " · ".join(parts)
        if (
            (s.heap_free is not None and s.heap_free < 30000)
            or (s.heap_big is not None and s.heap_big < 12000)
            or (s.nvs_free is not None and s.nvs_free < 20)
        ):
            checks.append(Check(
                "memory", "Memory & Storage", "fail", summary,
                "Low memory or NVS space. Reboot or remove unused custom signatures.",
            ))
        elif (
            (s.heap_free is not None and s.heap_free < 60000)
            or (s.nvs_free is not None and s.nvs_free < 60)
            or s.ota_pending is True
        ):
            suffix = " · OTA verify pending" if s.ota_pending else ""
            hint = "New firmware awaits verification; keep it booted briefly." if s.ota_pending else "Memory or NVS headroom is tight."
            checks.append(Check("memory", "Memory & Storage", "warn", summary + suffix, hint))
        else:
            checks.append(Check("memory", "Memory & Storage", "pass", summary))

    # 4. Reset & Stability
    if not s.has_diag:
        checks.append(Check(
            "stability", "Reset & Stability", "skip",
            "Requires OUI-SPY Lite v0.2+ firmware (diag).",
        ))
    else:
        rr = s.reset_reason if s.reset_reason is not None else 0
        label = RESET_REASONS.get(rr, f"Unknown ({rr})")
        up = format_uptime(s.uptime_s) if s.uptime_s is not None else "unknown"
        if s.crash or rr in {4, 5, 6, 7}:
            crash_part = f" · crash: {s.crash}" if s.crash else ""
            checks.append(Check(
                "stability", "Reset & Stability", "fail",
                f"Reset: {label} · uptime {up}{crash_part}",
                "Board recorded a crash or watchdog reset.",
            ))
        elif rr == 9 or ((s.uptime_s or 99) < 10 and rr not in {0, 1, 3}):
            checks.append(Check(
                "stability", "Reset & Stability", "warn",
                f"Reset: {label} · uptime {up}",
                "Check USB power cable or battery for brownouts.",
            ))
        else:
            checks.append(Check(
                "stability", "Reset & Stability", "pass",
                f"Reset: {label} · uptime {up} · no crash recorded.",
            ))

    # 5. BLE Scan Duty
    if s.ble_pct is None:
        checks.append(Check(
            "ble", "BLE Scan Duty", "warn",
            "BLE scan duty not reported.",
            "Check Settings > Advanced > BLE Scan Duty.",
        ))
    elif s.ble_pct < 15:
        passive = " (passive)" if s.ble_passive else ""
        checks.append(Check(
            "ble", "BLE Scan Duty", "fail",
            f"Duty {s.ble_pct}%{passive}.",
            "Raise BLE scan duty to 30%–70%.",
        ))
    else:
        mode = "" if s.ble_passive is None else (" · passive" if s.ble_passive else " · active")
        checks.append(Check("ble", "BLE Scan Duty", "pass", f"Duty {s.ble_pct}%{mode}."))

    # 6. Detector & Filters
    if s.filters is None and not s.mode:
        checks.append(Check("detector", "Detector & Filters", "skip", "No detector state received."))
    elif s.filters == 0:
        checks.append(Check(
            "detector", "Detector & Filters", "fail",
            f"0 active signature filters loaded (mode: {s.mode or 'unknown'}).",
            "Enable at least one detection preset.",
        ))
    elif s.mode and s.mode != "detector":
        checks.append(Check(
            "detector", "Detector & Filters", "warn",
            f'Mode is "{s.mode}" ({s.filters if s.filters is not None else "?"} filters loaded).',
            "Switch to detector mode (Start Tracking) for alerts.",
        ))
    else:
        checks.append(Check(
            "detector", "Detector & Filters", "pass",
            f"Detector active · {s.filters if s.filters is not None else '?'} filters loaded.",
        ))

    # 7. Wi-Fi RF Intake
    wd_wifi = s.wd_wifi_delta
    if wd_wifi is None or (s.wd_on is False and wd_wifi == 0):
        msg = "Tracking is paused (wd off)." if s.wd_on is False else "Need two TLM samples to measure Wi-Fi intake."
        checks.append(Check("wifi_rf", "Wi-Fi RF Intake", "skip", msg))
    elif wd_wifi > 0:
        checks.append(Check("wifi_rf", "Wi-Fi RF Intake", "pass", f"+{wd_wifi} Wi-Fi frames during sample (total {s.wd_wifi1})."))
    else:
        checks.append(Check(
            "wifi_rf", "Wi-Fi RF Intake", "warn",
            f"0 new Wi-Fi frames during sample (total {s.wd_wifi1}).",
            "Move near an active Wi-Fi AP or check antenna.",
        ))

    # 8. BLE RF Intake
    wd_ble = s.wd_ble_delta
    if wd_ble is None or (s.wd_on is False and wd_ble == 0):
        msg = "Tracking is paused (wd off)." if s.wd_on is False else "Need two TLM samples to measure BLE intake."
        checks.append(Check("ble_rf", "BLE RF Intake", "skip", msg))
    elif wd_ble > 0:
        checks.append(Check("ble_rf", "BLE RF Intake", "pass", f"+{wd_ble} BLE adverts during sample (total {s.wd_ble1})."))
    else:
        checks.append(Check(
            "ble_rf", "BLE RF Intake", "warn",
            f"0 new BLE adverts during sample (total {s.wd_ble1}).",
            "Confirm BLE scan duty >= 30% and a BLE device is nearby.",
        ))

    # 9. Buzzer & Mute Mask
    if not s.has_lite_fields:
        checks.append(Check(
            "buzzer", "Buzzer & Mute Mask", "skip",
            "Stock firmware does not report buzzer volume or category mask.",
        ))
    else:
        mask_hex = f"0x{(s.buzz_mask or 0):02x}"
        if s.buzzer_on is False:
            checks.append(Check(
                "buzzer", "Buzzer & Mute Mask", "warn",
                f"Hardware buzzer is OFF (vol {s.buzz_vol or 0}%, mask {mask_hex}).",
                "Toggle Board Buzzer ON in the app or run `audio 1 1`.",
            ))
        elif (s.buzz_vol or 0) == 0:
            checks.append(Check(
                "buzzer", "Buzzer & Mute Mask", "warn",
                f"Board buzzer volume is 0% (mask {mask_hex}).",
                "Raise buzzer volume with `buzzvol 45 pip` or in the app.",
            ))
        else:
            checks.append(Check(
                "buzzer", "Buzzer & Mute Mask", "pass",
                f"Buzzer ON · vol {s.buzz_vol or 0}% · mask {mask_hex}.",
            ))

    return checks


def auto_detect_port() -> str | None:
    """Find an Espressif ESP32-S3 USB serial port (VID 0x303A) or first likely port."""
    for p in sorted(glob.glob("/dev/serial/by-id/*")):
        name = os.path.basename(p).lower()
        if "espressif" in name or "303a" in name or "xiao" in name or "usb_jtag" in name:
            return os.path.realpath(p)
    # Check Linux sysfs USB vendor ID 303a
    for tty in sorted(glob.glob("/dev/ttyACM*") + glob.glob("/dev/ttyUSB*")):
        base = os.path.basename(tty)
        vid_path = Path(f"/sys/class/tty/{base}/device/../idVendor")
        if not vid_path.exists():
            vid_path = Path(f"/sys/class/tty/{base}/device/../../idVendor")
        try:
            if vid_path.read_text(encoding="utf-8").strip().lower() == "303a":
                return tty
        except OSError:
            pass
    for pat in ("/dev/cu.usbmodem*", "/dev/ttyACM*", "/dev/ttyUSB*"):
        found = sorted(glob.glob(pat))
        if found:
            return found[0]
    return None


class _SerialTransport:
    """Uses pyserial if installed, else falls back to POSIX termios."""

    def __init__(self, port: str, baud: int):
        self.port = port
        self.baud = baud
        self._pyser = None
        self._fd: int | None = None
        self._buf = b""

    def open(self) -> None:
        try:
            import serial  # type: ignore
            self._pyser = serial.Serial(self.port, self.baud, timeout=0.2)
            return
        except ImportError:
            pass
        import termios
        fd = os.open(self.port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        attrs = termios.tcgetattr(fd)
        baud_const = getattr(termios, f"B{self.baud}", termios.B115200)
        attrs[0] = 0
        attrs[1] = 0
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[3] = 0
        attrs[4] = baud_const
        attrs[5] = baud_const
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        self._fd = fd

    def send(self, cmd: str) -> None:
        payload = (cmd.strip() + "\n").encode("utf-8")
        if self._pyser is not None:
            self._pyser.write(payload)
            self._pyser.flush()
        elif self._fd is not None:
            os.write(self._fd, payload)

    def read_lines(self, duration_s: float) -> list[str]:
        out: list[str] = []
        deadline = time.monotonic() + duration_s
        while time.monotonic() < deadline:
            if self._pyser is not None:
                raw = self._pyser.readline()
                if raw:
                    out.append(raw.decode("utf-8", errors="replace").strip())
                continue
            assert self._fd is not None
            wait = max(0.0, min(0.1, deadline - time.monotonic()))
            r, _, _ = select.select([self._fd], [], [], wait)
            if not r:
                continue
            try:
                chunk = os.read(self._fd, 4096)
            except BlockingIOError:
                continue
            if not chunk:
                continue
            self._buf += chunk
            while b"\n" in self._buf:
                line, self._buf = self._buf.split(b"\n", 1)
                out.append(line.decode("utf-8", errors="replace").strip())
        return out

    def close(self) -> None:
        if self._pyser is not None:
            self._pyser.close()
            self._pyser = None
        if self._fd is not None:
            os.close(self._fd)
            self._fd = None


def run_serial(
    port: str,
    baud: int,
    sample_secs: float,
    beep: bool = False,
    all_beeps: bool = False,
) -> Snapshot:
    snap = Snapshot(port=port)
    tr = _SerialTransport(port, baud)
    tr.open()
    try:
        for cmd in ("status", "diag", "tlm", "buzzcfg", "blescan", "det"):
            tr.send(cmd)
        for line in tr.read_lines(1.8):
            snap.ingest_line(line)
        if sample_secs > 0:
            for line in tr.read_lines(sample_secs):
                snap.ingest_line(line)
            tr.send("tlm")
            for line in tr.read_lines(1.2):
                snap.ingest_line(line)
        if beep and snap.has_lite_fields:
            vol = snap.buzz_vol if snap.buzz_vol is not None else 45
            tr.send(f"buzzvol {vol} pip")
            tr.read_lines(0.4)
        if all_beeps and snap.has_lite_fields:
            for cat in (snap.buzz_cat_ids or list(DEFAULT_CYCLE_ORDER)):
                tr.send(f"buzztest {cat}")
                tr.read_lines(1.0)
    finally:
        tr.close()
    return snap


def build_report(snap: Snapshot, checks: list[Check]) -> dict[str, Any]:
    counts = {
        "pass": sum(1 for c in checks if c.status == "pass"),
        "warn": sum(1 for c in checks if c.status == "warn"),
        "fail": sum(1 for c in checks if c.status == "fail"),
        "skip": sum(1 for c in checks if c.status == "skip"),
    }
    return {
        "board": {
            "port": snap.port,
            "id": snap.node_id,
            "kind": snap.kind,
            "fw": snap.fw,
            "mode": snap.mode,
            "chip_rev": snap.chip_rev,
            "cores": snap.cores,
            "mhz": snap.mhz,
            "flash_mb": snap.flash_mb,
            "part": snap.part,
            "uptime_s": snap.uptime_s,
            "heap_free": snap.heap_free,
            "heap_min": snap.heap_min,
            "nvs_free": snap.nvs_free,
            "filters": snap.filters,
            "buzz_vol": snap.buzz_vol,
            "buzz_mask": snap.buzz_mask,
            "buzzer_on": snap.buzzer_on,
            "led_on": snap.led_on,
            "ble_pct": snap.ble_pct,
            "wd_wifi_delta": snap.wd_wifi_delta,
            "wd_ble_delta": snap.wd_ble_delta,
        },
        "summary": counts,
        "checks": [c.to_dict() for c in checks],
        "raw": [redact(l) for l in snap.raw_lines],
    }


def render_text(report: dict[str, Any]) -> str:
    b = report["board"]
    s = report["summary"]
    lines = [
        "OUI-SPY Doctor",
        f"Board: {b['id'] or 'unknown'} ({b['kind'] or 'unknown'}) · {b['fw'] or 'unknown'}",
        f"Summary: {s['pass']} pass, {s['warn']} warn, {s['fail']} fail, {s['skip']} skip",
        "",
    ]
    for c in report["checks"]:
        lines.append(f"[{c['status'].upper():4}] {c['title']}: {c['summary']}")
        if c.get("hint"):
            lines.append(f"       Fix: {c['hint']}")
    return "\n".join(lines)


def _try_json(text: str) -> dict[str, Any] | None:
    try:
        v = json.loads(text)
        return v if isinstance(v, dict) else None
    except ValueError:
        return None


def _str(v: Any, fallback: str) -> str:
    return v if isinstance(v, str) and v else fallback


def _int(v: Any) -> int | None:
    if isinstance(v, bool):
        return int(v)
    if isinstance(v, (int, float)):
        return int(round(v))
    if isinstance(v, str):
        try:
            return int(v)
        except ValueError:
            return None
    return None


def _bool(v: Any) -> bool | None:
    if isinstance(v, bool):
        return v
    if isinstance(v, (int, float)):
        return v != 0
    if isinstance(v, str):
        if v in {"1", "true", "True"}:
            return True
        if v in {"0", "false", "False"}:
            return False
    return None


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="OUI-SPY Doctor USB serial diagnostics")
    ap.add_argument("--port", help="Serial port path (auto-detects ESP32-S3 VID 0x303A)")
    ap.add_argument("--baud", type=int, default=115200, help="Serial baud rate (default 115200)")
    ap.add_argument("--sample-secs", type=float, default=5.0, help="RF intake sample window in seconds")
    ap.add_argument("--beep", action="store_true", help="Send a single volume preview pip (explicit write)")
    ap.add_argument("--all-beeps", action="store_true", help="Cycle all board alert melodies (explicit write)")
    ap.add_argument("--json", action="store_true", help="Print JSON report")
    ap.add_argument("--out", help="Write report output to file")
    ap.add_argument("--replay", help="Replay captured console lines from a text file instead of opening serial")
    ap.add_argument("--strict", action="store_true", help="Exit non-zero on warnings as well as failures")
    args = ap.parse_args(argv)

    if args.replay:
        snap = Snapshot(port=f"replay:{args.replay}")
        for line in Path(args.replay).read_text(encoding="utf-8", errors="replace").splitlines():
            snap.ingest_line(line)
    else:
        port = args.port or auto_detect_port()
        if not port:
            print("No OUI-SPY serial port found. Pass --port or --replay.", file=sys.stderr)
            return 2
        snap = run_serial(port, args.baud, args.sample_secs, beep=args.beep, all_beeps=args.all_beeps)

    checks = evaluate(snap)
    report = build_report(snap, checks)
    output = json.dumps(report, indent=2) if args.json else render_text(report)
    if args.out:
        Path(args.out).write_text(output + "\n", encoding="utf-8")
    print(output)

    if report["summary"]["fail"] > 0:
        return 1
    if args.strict and report["summary"]["warn"] > 0:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
