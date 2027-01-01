#!/usr/bin/env python3
"""Check that exp/* and feat/* PRs do not alter Stable firmware or app output."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys

TARGET_SECTIONS = (
    ".flash.text",
    ".iram0.text",
    ".dram0.data",
    ".dram0.bss",
    ".flash.rodata",
)

PROTECTED_APP_FILES = frozenset({
    "app/android/app/src/main/AndroidManifest.xml",
    "app/android/app/build.gradle.kts",
    "app/pubspec.yaml",
    "app/pubspec.lock",
})

READELF_SEC_RE = re.compile(
    r"^\s*(?:\[\s*\d+\]\s+)?(\.[A-Za-z0-9_.-]+)\s+\S+\s+[0-9a-fA-F]+\s+[0-9a-fA-F]+\s+([0-9a-fA-F]+)"
)
HUNK_RE = re.compile(r"^@@ .* @@")


def parse_nm_output(text: str) -> list[tuple[str, str]]:
    """Parse `nm --defined-only -P` output into a sorted list of (symbol_name, symbol_type)."""
    syms: list[tuple[str, str]] = []
    for raw in text.splitlines():
        line = raw.strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) < 2:
            continue
        syms.append((parts[0], parts[1]))
    syms.sort()
    return syms


def parse_readelf_sections(text: str) -> dict[str, int]:
    """Parse `readelf -S -W` output for TARGET_SECTIONS sizes (in bytes)."""
    wanted = set(TARGET_SECTIONS)
    sizes: dict[str, int] = {}
    for raw in text.splitlines():
        m = READELF_SEC_RE.match(raw)
        if not m:
            continue
        name = m.group(1)
        if name in wanted:
            sizes[name] = int(m.group(2), 16)
    return sizes


def compare_elf_snapshots(
    base_syms: list[tuple[str, str]],
    base_secs: dict[str, int],
    head_syms: list[tuple[str, str]],
    head_secs: dict[str, int],
) -> list[str]:
    """Return human-readable issue strings if Stable ELF symbols or section sizes changed."""
    issues: list[str] = []

    base_set = set(base_syms)
    head_set = set(head_syms)
    # Also preserve multiplicity if duplicate local symbols exist.
    if base_syms != head_syms:
        added = sorted(head_set - base_set)
        removed = sorted(base_set - head_set)
        if added:
            sample = ", ".join(f"{n} ({t})" for n, t in added[:20])
            suffix = f" (+{len(added) - 20} more)" if len(added) > 20 else ""
            issues.append(f"Added Stable ELF symbols ({len(added)}): {sample}{suffix}")
        if removed:
            sample = ", ".join(f"{n} ({t})" for n, t in removed[:20])
            suffix = f" (+{len(removed) - 20} more)" if len(removed) > 20 else ""
            issues.append(f"Removed Stable ELF symbols ({len(removed)}): {sample}{suffix}")
        if not added and not removed:
            issues.append(
                f"Stable ELF symbol multiplicity changed (base={len(base_syms)}, head={len(head_syms)})"
            )

    for sec in TARGET_SECTIONS:
        b = base_secs.get(sec)
        h = head_secs.get(sec)
        if b != h:
            delta = "n/a" if (b is None or h is None) else f"{h - b:+d} B"
            issues.append(f"Stable ELF section {sec} size changed: base={b} head={h} ({delta})")

    return issues


def _is_always_allowed(path: str, status: str) -> bool:
    if path.startswith("app/test/"):
        return True
    if path == "app/lib/data/exp_flags.dart":
        return True
    if path.startswith("app/lib/data/") and path.endswith("_gen.dart"):
        return True
    if path.startswith("app/android/app/src/experimental/") or path.startswith("app/android/app/src/rc/"):
        return True
    if status == "A" and path.startswith("app/lib/") and path.endswith(".dart"):
        return True
    return False


def _is_code_line(line: str) -> bool:
    s = line.strip()
    if not s:
        return False
    if s.startswith("//") or s.startswith("/*") or s.startswith("*") or s.startswith("*/"):
        return False
    if s.startswith("import ") or s.startswith("export ") or s.startswith("part "):
        return False
    return True


def _has_exp_guard_marker(line: str) -> bool:
    return "ExpFlags." in line or "isExperimentalBuild" in line or "// exp-only:" in line


def parse_diff_hunks(diff_text: str) -> list[list[str]]:
    """Extract added lines (without leading '+') grouped by diff hunk."""
    hunks: list[list[str]] = []
    cur: list[str] | None = None
    for raw in diff_text.splitlines():
        if HUNK_RE.match(raw):
            if cur is not None:
                hunks.append(cur)
            cur = []
            continue
        if cur is not None and raw.startswith("+") and not raw.startswith("+++"):
            cur.append(raw[1:])
    if cur is not None:
        hunks.append(cur)
    return hunks


def check_app_diff_entries(
    name_status_entries: list[tuple[str, str]],
    diff_hunks_by_path: dict[str, list[list[str]]],
) -> list[str]:
    """Validate changed app/ files against Stable-invariance rules for exp/* and feat/* PRs."""
    violations: list[str] = []

    for status, path in name_status_entries:
        if not path.startswith("app/"):
            continue
        if _is_always_allowed(path, status):
            continue

        if path in PROTECTED_APP_FILES:
            violations.append(
                f"{path} ({status}): protected Stable app/build file cannot be modified on exp/* or feat/* PRs "
                "(use app/android/app/src/experimental/AndroidManifest.xml for experimental manifest additions, "
                "or apply the 'allow-stable-change' label if intentional)."
            )
            continue

        if status == "D" and (path.startswith("app/lib/") or path.startswith("app/android/app/src/main/")):
            violations.append(
                f"{path} (D): deleting existing files under app/lib/ or app/android/app/src/main/ alters Stable "
                "(gate behind ExpFlags or use a chore/* / graduate/* branch / 'allow-stable-change' label)."
            )
            continue

        if path.startswith("app/android/app/src/main/kotlin/"):
            hunks = diff_hunks_by_path.get(path, [])
            if not hunks:
                violations.append(
                    f"{path} ({status}): modifying existing Kotlin code requires '// exp-only:' on every added code hunk "
                    "(or apply the 'allow-stable-change' label)."
                )
                continue
            for idx, lines in enumerate(hunks, start=1):
                code_lines = [ln for ln in lines if _is_code_line(ln)]
                if not code_lines:
                    continue
                if not any("// exp-only:" in ln for ln in lines):
                    violations.append(
                        f"{path} hunk #{idx}: added Kotlin code is missing '// exp-only:' marker "
                        "(or apply the 'allow-stable-change' label if intentional)."
                    )
            continue

        if path.startswith("app/lib/") and path.endswith(".dart") and status in ("M", "T", "R", "C"):
            hunks = diff_hunks_by_path.get(path, [])
            added_all = [ln for lines in hunks for ln in lines]
            added_code = [ln for ln in added_all if _is_code_line(ln)]
            if added_code and not any(_has_exp_guard_marker(ln) for ln in added_all):
                violations.append(
                    f"{path} ({status}): modified existing Dart file without referencing 'ExpFlags.', "
                    "'isExperimentalBuild', or '// exp-only:' (gate the change or apply 'allow-stable-change')."
                )
            continue

    return violations


def _git_name_status(base: str, head: str) -> list[tuple[str, str]]:
    proc = subprocess.run(
        ["git", "diff", "--name-status", f"{base}...{head}", "--", "app/"],
        check=True,
        capture_output=True,
        text=True,
    )
    entries: list[tuple[str, str]] = []
    for raw in proc.stdout.splitlines():
        line = raw.strip()
        if not line:
            continue
        parts = line.split("\t")
        code = parts[0][0]
        if code in ("R", "C") and len(parts) >= 3:
            old_path, new_path = parts[1], parts[2]
            if code == "R":
                entries.append(("D", old_path))
                entries.append(("M", new_path))
            else:
                entries.append(("A", new_path))
        elif len(parts) >= 2:
            entries.append((code, parts[1]))
    return entries


def _git_diff_hunks(base: str, head: str, path: str) -> list[list[str]]:
    proc = subprocess.run(
        ["git", "diff", "-U0", f"{base}...{head}", "--", path],
        check=True,
        capture_output=True,
        text=True,
    )
    return parse_diff_hunks(proc.stdout)


def cmd_elf_compare(args: argparse.Namespace) -> int:
    base_nm = subprocess.run(
        [args.nm, "--defined-only", "-P", args.base_elf],
        check=True,
        capture_output=True,
        text=True,
    ).stdout
    head_nm = subprocess.run(
        [args.nm, "--defined-only", "-P", args.head_elf],
        check=True,
        capture_output=True,
        text=True,
    ).stdout
    base_sec = subprocess.run(
        [args.readelf, "-S", "-W", args.base_elf],
        check=True,
        capture_output=True,
        text=True,
    ).stdout
    head_sec = subprocess.run(
        [args.readelf, "-S", "-W", args.head_elf],
        check=True,
        capture_output=True,
        text=True,
    ).stdout

    b_syms = parse_nm_output(base_nm)
    h_syms = parse_nm_output(head_nm)
    b_secs = parse_readelf_sections(base_sec)
    h_secs = parse_readelf_sections(head_sec)

    issues = compare_elf_snapshots(b_syms, b_secs, h_syms, h_secs)
    if issues:
        print("FAIL: Stable firmware ELF invariance check failed:", file=sys.stderr)
        for item in issues:
            print(f"  - {item}", file=sys.stderr)
        print(
            "Wrap new/changed firmware code behind #if OUISPY_EXP_* (defaulting to OUISPY_EXPERIMENTAL), "
            "or apply the 'allow-stable-change' PR label if intentional.",
            file=sys.stderr,
        )
        return 1

    print(
        f"PASS: Stable ELF invariant ({len(h_syms)} defined symbols, "
        + ", ".join(f"{s}={h_secs.get(s, 'n/a')}" for s in TARGET_SECTIONS)
        + ")"
    )
    return 0


def cmd_app_diff(args: argparse.Namespace) -> int:
    entries = _git_name_status(args.base, args.head)
    hunks_by_path: dict[str, list[list[str]]] = {}
    for status, path in entries:
        if status in ("M", "T", "R", "C") and (
            path.startswith("app/android/app/src/main/kotlin/")
            or (path.startswith("app/lib/") and path.endswith(".dart"))
        ):
            hunks_by_path[path] = _git_diff_hunks(args.base, args.head, path)

    violations = check_app_diff_entries(entries, hunks_by_path)
    if violations:
        print("FAIL: Stable app invariance check failed:", file=sys.stderr)
        for v in violations:
            print(f"  - {v}", file=sys.stderr)
        return 1

    print(f"PASS: Stable app diff guard ({len(entries)} app/ entries checked)")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="cmd", required=True)

    elf_p = sub.add_parser("elf-compare", help="Compare base and head Stable ESP32-S3 ELFs")
    elf_p.add_argument("--base-elf", required=True)
    elf_p.add_argument("--head-elf", required=True)
    elf_p.add_argument("--nm", required=True)
    elf_p.add_argument("--readelf", required=True)
    elf_p.set_defaults(func=cmd_elf_compare)

    app_p = sub.add_parser("app-diff", help="Verify app/ diffs are gated for exp/* and feat/* PRs")
    app_p.add_argument("--base", required=True)
    app_p.add_argument("--head", required=True)
    app_p.set_defaults(func=cmd_app_diff)

    args = ap.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
