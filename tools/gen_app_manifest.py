#!/usr/bin/env python3
"""Generate app-manifest.json from built Android APKs verified via aapt2 dump badging."""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import pathlib
import re
import subprocess
import sys
from typing import Callable

PACKAGE_RE = re.compile(
    r"package:\s+name='([^']+)'\s+versionCode='(\d+)'\s+versionName='([^']+)'"
)
LABEL_RE = re.compile(r"application-label:'([^']*)'")
VALID_CHANNELS = ("stable", "rc", "experimental")


def parse_badging(text: str) -> dict[str, object]:
    """Parse package name, versionCode, versionName, and application-label from aapt2 dump badging."""
    pkg_match = PACKAGE_RE.search(text)
    if not pkg_match:
        raise ValueError("aapt2 badging output missing package/versionCode/versionName line")
    label_match = LABEL_RE.search(text)
    if not label_match:
        raise ValueError("aapt2 badging output missing application-label line")
    return {
        "package": pkg_match.group(1),
        "versionCode": int(pkg_match.group(2)),
        "versionName": pkg_match.group(3),
        "label": label_match.group(1),
    }


def sha256_file(path: pathlib.Path) -> tuple[int, str]:
    """Return (size_bytes, lowercase_sha256_hex) for a file."""
    h = hashlib.sha256()
    size = 0
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            size += len(chunk)
            h.update(chunk)
    return size, h.hexdigest().lower()


def run_aapt2_badging(aapt2: str, apk_path: pathlib.Path) -> str:
    proc = subprocess.run(
        [aapt2, "dump", "badging", str(apk_path)],
        check=True,
        capture_output=True,
        text=True,
    )
    return proc.stdout


def parse_apk_spec(raw: str) -> tuple[str, pathlib.Path]:
    if "=" not in raw:
        raise ValueError(f"Invalid --apk spec {raw!r}; expected ABI=PATH")
    abi, path_s = raw.split("=", 1)
    abi = abi.strip()
    path_s = path_s.strip()
    if not abi or not path_s:
        raise ValueError(f"Invalid --apk spec {raw!r}; expected ABI=PATH")
    return abi, pathlib.Path(path_s)


def build_manifest(
    *,
    channel: str,
    tag: str,
    version: str,
    build: int,
    commit: str,
    expected_package: str,
    expected_label: str,
    apks: list[tuple[str, pathlib.Path]],
    aapt2: str,
    badging_runner: Callable[[str, pathlib.Path], str] = run_aapt2_badging,
    built_at: str | None = None,
) -> dict[str, object]:
    if channel not in VALID_CHANNELS:
        raise ValueError(f"Invalid channel {channel!r}; expected one of {VALID_CHANNELS}")
    if not apks:
        raise ValueError("At least one --apk ABI=PATH entry is required")

    entries: dict[str, dict[str, object]] = {}
    for abi, apk_path in apks:
        if abi in entries:
            raise ValueError(f"Duplicate ABI entry {abi!r}")
        if not apk_path.is_file():
            raise ValueError(f"APK file not found: {apk_path}")
        info = parse_badging(badging_runner(aapt2, apk_path))
        if info["package"] != expected_package:
            raise ValueError(
                f"{apk_path}: package {info['package']!r} != expected {expected_package!r}"
            )
        if info["label"] != expected_label:
            raise ValueError(
                f"{apk_path}: label {info['label']!r} != expected {expected_label!r}"
            )
        if info["versionName"] != version:
            raise ValueError(
                f"{apk_path}: versionName {info['versionName']!r} != expected {version!r}"
            )
        size, digest = sha256_file(apk_path)
        entries[abi] = {
            "file": apk_path.name,
            "size": size,
            "sha256": digest,
            "versionCode": info["versionCode"],
        }

    stamp = built_at or datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    return {
        "schema": 1,
        "app": "oui-spy-lite",
        "channel": channel,
        "tag": tag,
        "version": version,
        "build": build,
        "commit": commit,
        "builtAt": stamp,
        "apks": entries,
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--channel", required=True, choices=VALID_CHANNELS)
    ap.add_argument("--tag", required=True)
    ap.add_argument("--version", required=True)
    ap.add_argument("--build", required=True, type=int)
    ap.add_argument("--commit", required=True)
    ap.add_argument("--expected-package", required=True)
    ap.add_argument("--expected-label", required=True)
    ap.add_argument("--aapt2", required=True)
    ap.add_argument("--apk", action="append", required=True, help="ABI=PATH (repeatable)")
    ap.add_argument("--out", required=True)
    args = ap.parse_args(argv)

    try:
        apk_specs = [parse_apk_spec(raw) for raw in args.apk]
        manifest = build_manifest(
            channel=args.channel.strip(),
            tag=args.tag.strip(),
            version=args.version.strip(),
            build=args.build,
            commit=args.commit.strip(),
            expected_package=args.expected_package.strip(),
            expected_label=args.expected_label.strip(),
            apks=apk_specs,
            aapt2=args.aapt2,
        )
    except (ValueError, subprocess.CalledProcessError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    out_path = pathlib.Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {out_path} ({manifest['channel']} {manifest['version']}, {len(manifest['apks'])} APKs)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
