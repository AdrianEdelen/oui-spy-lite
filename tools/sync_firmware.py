#!/usr/bin/env python3
"""Validate an ESP32-S3 ouispyblue firmware binary and sync it into app assets and dist/."""

import argparse
import datetime
import hashlib
import json
import pathlib
import re
import shutil
import struct
import sys

APP_DESC_MAGIC = 0xABCD5432
MIN_SIZE = 64 * 1024
MAX_SIZE = 3200 * 1024  # 3.2 MB OTA slot on default_8MB.csv
CHIP_ESP32S3 = 9
EXPECTED_KIND = "ouispyblue"
MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"]
BUILD_RE = re.compile(r"([A-Z][a-z]{2}) ([ \d]\d) (\d{4}) (\d\d):(\d\d):(\d\d)")


def read_cstr(data: bytes, start: int, end: int) -> str:
    chunk = data[start:end]
    nul = chunk.find(b"\x00")
    if nul >= 0:
        chunk = chunk[:nul]
    return chunk.decode("latin1").strip()


def extract_build_stamp(data: bytes) -> str:
    text = data.decode("latin1")
    best_dt = None
    best_str = ""
    for m in BUILD_RE.finditer(text):
        mon_s = m.group(1)
        if mon_s not in MONTHS:
            continue
        try:
            dt = datetime.datetime(
                int(m.group(3)),
                MONTHS.index(mon_s) + 1,
                int(m.group(2).strip()),
                int(m.group(4)),
                int(m.group(5)),
                int(m.group(6)),
            )
        except ValueError:
            continue
        if best_dt is None or dt > best_dt:
            best_dt = dt
            best_str = m.group(0)
    return best_str


def validate_and_describe(
    bin_path: pathlib.Path,
    tag: str | None,
    channel: str | None = None,
    commit: str | None = None,
) -> dict:
    if not bin_path.is_file():
        raise SystemExit(f"ERROR: firmware binary not found: {bin_path}")
    data = bin_path.read_bytes()
    size = len(data)
    if size < MIN_SIZE or size > MAX_SIZE:
        raise SystemExit(f"ERROR: invalid firmware size {size} bytes (expected {MIN_SIZE}..{MAX_SIZE})")
    if data[0] != 0xE9:
        raise SystemExit(f"ERROR: byte 0 is 0x{data[0]:02X}, expected 0xE9 (ESP32 app image)")
    chip = struct.unpack_from("<H", data, 12)[0]
    if chip != CHIP_ESP32S3:
        raise SystemExit(f"ERROR: chip ID is {chip}, expected {CHIP_ESP32S3} (ESP32-S3)")
    magic = struct.unpack_from("<I", data, 32)[0]
    if magic != APP_DESC_MAGIC:
        raise SystemExit(f"ERROR: app description magic is 0x{magic:08X}, expected 0x{APP_DESC_MAGIC:08X}")
    marker = f"OUISPY-KIND={EXPECTED_KIND}".encode("ascii")
    if marker not in data:
        raise SystemExit(f"ERROR: missing {marker.decode('ascii')} marker in binary")

    version = read_cstr(data, 48, 80)
    project = read_cstr(data, 80, 112)
    compile_time = read_cstr(data, 112, 128)
    compile_date = read_cstr(data, 128, 144)
    build = extract_build_stamp(data) or f"{compile_date} {compile_time}".strip()
    elf = data[0xB0:0xB4].hex()
    sha256 = hashlib.sha256(data).hexdigest()

    info = {
        "size": size,
        "sha256": sha256,
        "build": build,
        "chip": chip,
        "elf": elf,
        "version": version,
        "project": project,
    }
    if tag:
        info["tag"] = tag
    if channel:
        info["channel"] = channel
    if commit:
        info["commit"] = commit
    return info


def main() -> int:
    repo_root = pathlib.Path(__file__).resolve().parent.parent
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--bin",
        default=str(repo_root / "firmware/ouispy/.pio/build/ouispy/firmware.bin"),
        help="Path to compiled firmware.bin",
    )
    ap.add_argument(
        "--app-dir",
        default=str(repo_root / "app"),
        help="Path to Flutter app directory",
    )
    ap.add_argument(
        "--dist-dir",
        default=str(repo_root / "dist"),
        help="Path to release output directory",
    )
    ap.add_argument(
        "--tag",
        default="",
        help="Optional release version tag (e.g. v0.1.0)",
    )
    ap.add_argument(
        "--channel",
        default="",
        help="Optional release channel (e.g. stable or experimental)",
    )
    ap.add_argument(
        "--commit",
        default="",
        help="Optional git commit SHA (e.g. 7-char short SHA)",
    )
    args = ap.parse_args()

    bin_path = pathlib.Path(args.bin).resolve()
    app_fw_dir = pathlib.Path(args.app_dir).resolve() / "assets/firmware"
    dist_dir = pathlib.Path(args.dist_dir).resolve()
    tag = args.tag.strip() or None
    channel = args.channel.strip() or None
    commit = args.commit.strip() or None

    info = validate_and_describe(bin_path, tag, channel=channel, commit=commit)

    app_fw_dir.mkdir(parents=True, exist_ok=True)
    app_bin = app_fw_dir / "ouispyblue.bin"
    shutil.copy2(bin_path, app_bin)

    bundled_entry = {
        "file": "ouispyblue.bin",
        "size": info["size"],
        "sha256": info["sha256"],
        "build": info["build"],
        "chip": info["chip"],
        "elf": info["elf"],
    }
    if tag:
        bundled_entry["tag"] = tag
    if channel:
        bundled_entry["channel"] = channel
    if commit:
        bundled_entry["commit"] = commit
    app_manifest = app_fw_dir / "manifest.json"
    app_manifest.write_text(json.dumps({"ouispyblue": bundled_entry}, indent=1) + "\n", encoding="utf-8")

    dist_dir.mkdir(parents=True, exist_ok=True)
    dist_bin = dist_dir / "ouispyblue-lite.bin"
    shutil.copy2(bin_path, dist_bin)

    dist_manifest_data = {
        "kind": EXPECTED_KIND,
        "file": "ouispyblue-lite.bin",
        "size": info["size"],
        "sha256": info["sha256"],
        "build": info["build"],
        "chip": info["chip"],
        "elf": info["elf"],
    }
    if tag:
        dist_manifest_data["tag"] = tag
    if channel:
        dist_manifest_data["channel"] = channel
    if commit:
        dist_manifest_data["commit"] = commit
    dist_manifest = dist_dir / "firmware-manifest.json"
    dist_manifest.write_text(json.dumps(dist_manifest_data, indent=1) + "\n", encoding="utf-8")

    print(f"Synced {bin_path} -> {app_bin} and {dist_bin}")
    print(f"  size:   {info['size']} bytes")
    print(f"  sha256: {info['sha256']}")
    print(f"  build:  {info['build']}")
    print(f"  elf:    {info['elf']}")
    if tag:
        print(f"  tag:    {tag}")
    if channel:
        print(f"  channel:{' '}{channel}")
    if commit:
        print(f"  commit: {commit}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
