#!/usr/bin/env python3
"""Generate firmware C++, Flutter Dart, and Python alert catalog files from shared/alert_catalog.json.

Usage:
  python3 tools/gen_alert_catalog.py          # validate and write generated files
  python3 tools/gen_alert_catalog.py --check  # validate and fail if any generated file is stale
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
CATALOG_PATH = ROOT / "shared" / "alert_catalog.json"
DET_PRESETS_PATH = ROOT / "firmware" / "lib" / "blue_modes" / "src" / "det_presets.h"

OUT_CPP = ROOT / "firmware" / "lib" / "oui_mesh" / "src" / "rb_alert_catalog_gen.h"
OUT_DART = ROOT / "app" / "lib" / "data" / "alert_catalog_gen.dart"
OUT_PY = ROOT / "tools" / "alert_catalog_gen.py"

IDENT_RE = re.compile(r"^[a-z][a-z0-9_]*$")
PRESET_BLOCK_RE = re.compile(r"const\s+RbPreset\s+k_rbPresets\[\]\s*=\s*\{(.*?)\};", re.DOTALL)
PRESET_ROW_RE = re.compile(r'\{\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,')


def _fail(msg: str) -> None:
    print(f"ERROR: {msg}", file=sys.stderr)
    raise SystemExit(1)


def _c_str(s: str) -> str:
    return json.dumps(s, ensure_ascii=True)


def _dart_str(s: str) -> str:
    esc = s.replace("\\", "\\\\").replace("'", "\\'").replace("$", "\\$")
    return f"'{esc}'"


def parse_det_presets(path: Path) -> list[tuple[str, str]]:
    text = path.read_text(encoding="utf-8")
    m = PRESET_BLOCK_RE.search(text)
    if not m:
        _fail(f"Could not find k_rbPresets[] in {path}")
    presets: list[tuple[str, str]] = []
    for raw_line in m.group(1).splitlines():
        line = raw_line.split("//", 1)[0].strip()
        if not line:
            continue
        rm = PRESET_ROW_RE.search(line)
        if not rm:
            _fail(f"Could not parse preset row in {path}: {raw_line.strip()}")
        presets.append((rm.group(1), rm.group(2)))
    if not presets:
        _fail(f"Parsed zero presets from {path}")
    return presets


def validate_catalog(data: dict[str, Any], det_presets: list[tuple[str, str]]) -> None:
    if data.get("version") != 1:
        _fail(f"Unsupported catalog version: {data.get('version')!r}")

    limits = data.get("seq_limits")
    if not isinstance(limits, dict):
        _fail("Missing seq_limits object")
    for k in ("max_notes", "min_hz", "max_hz", "min_ms", "max_ms", "max_total_ms"):
        v = limits.get(k)
        if not isinstance(v, int) or v <= 0:
            _fail(f"seq_limits.{k} must be a positive integer, got {v!r}")
    if limits["min_hz"] >= limits["max_hz"]:
        _fail("seq_limits.min_hz must be < max_hz")
    if limits["min_ms"] >= limits["max_ms"]:
        _fail("seq_limits.min_ms must be < max_ms")

    tones = data.get("tones")
    if not isinstance(tones, list) or not tones:
        _fail("tones must be a non-empty list")
    if tones[0].get("id") != "off" or tones[0].get("notes") != []:
        _fail("tones[0] must be id='off' with empty notes[]")

    tone_ids: set[str] = set()
    for i, t in enumerate(tones):
        tid = t.get("id", "")
        if not isinstance(tid, str) or not IDENT_RE.match(tid):
            _fail(f"tones[{i}].id invalid: {tid!r}")
        if tid in tone_ids:
            _fail(f"Duplicate tone id: {tid!r}")
        tone_ids.add(tid)
        if not isinstance(t.get("label"), str) or not t["label"]:
            _fail(f"tones[{i}].label must be a non-empty string")
        notes = t.get("notes")
        if not isinstance(notes, list):
            _fail(f"tones[{i}].notes must be a list")
        if i == 0:
            continue
        if not notes:
            _fail(f"Non-silent tone {tid!r} must have at least 1 note")
        if len(notes) > limits["max_notes"]:
            _fail(f"Tone {tid!r} has {len(notes)} notes > max_notes ({limits['max_notes']})")
        total_ms = 0
        for j, pair in enumerate(notes):
            if not (isinstance(pair, list) and len(pair) == 2 and all(isinstance(x, int) for x in pair)):
                _fail(f"Tone {tid!r} note[{j}] must be [hz, ms], got {pair!r}")
            hz, ms = pair
            if hz != 0 and not (limits["min_hz"] <= hz <= limits["max_hz"]):
                _fail(f"Tone {tid!r} note[{j}] hz={hz} out of range")
            if not (limits["min_ms"] <= ms <= limits["max_ms"]):
                _fail(f"Tone {tid!r} note[{j}] ms={ms} out of range")
            total_ms += ms
        if total_ms > limits["max_total_ms"]:
            _fail(f"Tone {tid!r} total duration {total_ms}ms > max_total_ms ({limits['max_total_ms']}ms)")

    sys_tones = data.get("system_tones")
    if not isinstance(sys_tones, dict):
        _fail("system_tones must be an object")
    for sname, notes in sys_tones.items():
        if not isinstance(notes, list) or not notes:
            _fail(f"system_tones.{sname} must be a non-empty list")
        for j, pair in enumerate(notes):
            if not (isinstance(pair, list) and len(pair) == 2 and all(isinstance(x, int) for x in pair)):
                _fail(f"system_tones.{sname}[{j}] must be [hz, ms], got {pair!r}")

    cats = data.get("categories")
    if not isinstance(cats, list) or not cats:
        _fail("categories must be a non-empty list")
    if len(cats) > 32:
        _fail(f"categories count {len(cats)} exceeds 32-bit mask limit")

    seen_ids: set[str] = set()
    seen_bits: set[int] = set()
    preset_owners: dict[str, str] = {}
    prefix_by_cat: dict[str, set[str]] = {}
    for i, c in enumerate(cats):
        cid = c.get("id", "")
        if not isinstance(cid, str) or not IDENT_RE.match(cid):
            _fail(f"categories[{i}].id invalid: {cid!r}")
        if cid in seen_ids:
            _fail(f"Duplicate category id: {cid!r}")
        if len(cid) > 13:
            _fail(f"Category id {cid!r} exceeds 13 chars (NVS key 't_<id>' must be <= 15 chars)")
        seen_ids.add(cid)

        bit = c.get("bit")
        if not isinstance(bit, int) or bit < 0 or bit >= 32:
            _fail(f"Category {cid!r} bit invalid: {bit!r}")
        if bit in seen_bits:
            _fail(f"Duplicate category bit: {bit}")
        seen_bits.add(bit)
        if cid == "hit" and bit != 0:
            _fail("Category 'hit' must be bit 0")

        if not isinstance(c.get("label"), str) or not c["label"]:
            _fail(f"Category {cid!r} missing label")
        if not isinstance(c.get("priority"), int) or not (0 <= c["priority"] <= 255):
            _fail(f"Category {cid!r} priority must be 0..255")
        if not isinstance(c.get("default_on"), bool):
            _fail(f"Category {cid!r} default_on must be bool")
        dt = c.get("default_tone")
        if dt not in tone_ids:
            _fail(f"Category {cid!r} default_tone {dt!r} not in tones[]")

        prefixes = c.get("preset_prefixes") or []
        prefix_by_cat[cid] = set(prefixes)
        for pname in c.get("presets") or []:
            if pname in preset_owners:
                _fail(f"Preset {pname!r} mapped to both {preset_owners[pname]!r} and {cid!r}")
            preset_owners[pname] = cid

        vib = c.get("vibrate")
        if not isinstance(vib, list) or not vib or not all(isinstance(x, int) and x >= 0 for x in vib):
            _fail(f"Category {cid!r} vibrate must be a non-empty list of non-negative ints")

    expected_bits = set(range(len(cats)))
    if seen_bits != expected_bits:
        _fail(f"Category bits must be contiguous 0..{len(cats) - 1}, got {sorted(seen_bits)}")
    if "hit" not in seen_ids:
        _fail("Category 'hit' is required as fallback bit 0")

    # Drift check against firmware/lib/blue_modes/src/det_presets.h
    det_preset_map = dict(det_presets)
    for pname, label in det_presets:
        if pname not in preset_owners:
            _fail(
                f"Preset {pname!r} (label {label!r}) from det_presets.h is not mapped to any category "
                f"in shared/alert_catalog.json"
            )
        owner = preset_owners[pname]
        want_prefix = f"{label}:"
        if want_prefix not in prefix_by_cat[owner]:
            _fail(
                f"Preset {pname!r} in category {owner!r} is missing required preset_prefix {want_prefix!r} "
                f"(found {sorted(prefix_by_cat[owner])})"
            )
    for pname, owner in sorted(preset_owners.items()):
        if pname not in det_preset_map:
            _fail(f"Catalog maps preset {pname!r} (category {owner!r}), which does not exist in det_presets.h")


def render_cpp(data: dict[str, Any]) -> str:
    limits = data["seq_limits"]
    tones = data["tones"]
    cats = sorted(data["categories"], key=lambda c: c["bit"])
    tone_idx = {t["id"]: i for i, t in enumerate(tones)}
    classify_order = [c["bit"] for c in sorted(cats, key=lambda c: (c["classify_order"], c["bit"]))]

    all_mask = (1 << len(cats)) - 1
    default_mask = sum((1 << c["bit"]) for c in cats if c["default_on"])

    lines: list[str] = [
        "/* AUTO-GENERATED by tools/gen_alert_catalog.py from shared/alert_catalog.json — DO NOT EDIT. */",
        "#pragma once",
        "",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
        "struct RbNote {",
        "    uint16_t hz;",
        "    uint16_t ms;",
        "};",
        "",
        "struct RbToneDef {",
        "    const char *id;",
        "    const char *label;",
        "    const RbNote *notes;",
        "    uint8_t note_count;",
        "};",
        "",
        "struct RbAlertCatDef {",
        "    uint8_t id;",
        "    const char *key;",
        "    const char *label;",
        "    uint8_t priority;",
        "    uint8_t default_tone;",
        "    bool default_on;",
        "    const char *const *aliases;",
        "    uint8_t alias_count;",
        "    const char *const *preset_prefixes;",
        "    uint8_t preset_prefix_count;",
        "    const char *const *match_terms;",
        "    uint8_t match_term_count;",
        "    const char *const *match_tokens;",
        "    uint8_t match_token_count;",
        "    const char *const *exact_matches;",
        "    uint8_t exact_match_count;",
        "};",
        "",
        f"static constexpr uint8_t RB_SEQ_MAX_NOTES = {limits['max_notes']};",
        f"static constexpr uint16_t RB_SEQ_MIN_HZ = {limits['min_hz']};",
        f"static constexpr uint16_t RB_SEQ_MAX_HZ = {limits['max_hz']};",
        f"static constexpr uint16_t RB_SEQ_MIN_MS = {limits['min_ms']};",
        f"static constexpr uint16_t RB_SEQ_MAX_MS = {limits['max_ms']};",
        f"static constexpr uint32_t RB_SEQ_MAX_TOTAL_MS = {limits['max_total_ms']};",
        "",
        "static constexpr uint8_t RB_TONE_OFF = 0;",
        f"static constexpr uint8_t RB_TONE_COUNT = {len(tones)};",
        f"static constexpr uint8_t RB_CAT_COUNT = {len(cats)};",
        f"static constexpr uint32_t RB_CAT_MASK_ALL = 0x{all_mask:X}u;",
        f"static constexpr uint32_t RB_CAT_MASK_DEFAULT = 0x{default_mask:X}u;",
        "",
    ]

    for c in cats:
        lines.append(f"static constexpr uint8_t RB_CAT_{c['id'].upper()} = {c['bit']};")

    lines += [
        "",
        'static_assert(RB_CAT_COUNT > 0 && RB_CAT_COUNT <= 32, "alert category count out of 32-bit mask bounds");',
        "",
        "#ifdef RB_ALERT_CATALOG_IMPL",
        "",
    ]

    # Tone note arrays
    for t in tones:
        notes = t["notes"]
        if not notes:
            continue
        pairs = ", ".join(f"{{ {hz}, {ms} }}" for hz, ms in notes)
        lines.append(f"static const RbNote k_rbToneNotes_{t['id']}[] = {{ {pairs} }};")
    lines.append("")
    lines.append("static const RbToneDef k_rbTones[] = {")
    for t in tones:
        notes = t["notes"]
        arr_expr = f"k_rbToneNotes_{t['id']}" if notes else "nullptr"
        lines.append(f"    {{ {_c_str(t['id'])}, {_c_str(t['label'])}, {arr_expr}, {len(notes)} }},")
    lines.append("};")
    lines.append('static_assert(sizeof(k_rbTones) / sizeof(k_rbTones[0]) == RB_TONE_COUNT, "k_rbTones size mismatch");')
    lines.append("")

    # Category string arrays
    for c in cats:
        cid = c["id"]
        for field_name, suffix in (
            ("aliases", "Aliases"),
            ("preset_prefixes", "Prefixes"),
            ("match_terms", "Terms"),
            ("match_tokens", "Tokens"),
            ("exact_matches", "Exact"),
        ):
            vals = c.get(field_name) or []
            if not vals:
                continue
            elems = ", ".join(_c_str(v) for v in vals)
            lines.append(f"static const char *const k_rbCat{suffix}_{cid}[] = {{ {elems} }};")
    lines.append("")
    lines.append("static const RbAlertCatDef k_rbAlertCats[] = {")
    for c in cats:
        cid = c["id"]
        def arr_pair(field_name: str, suffix: str) -> str:
            vals = c.get(field_name) or []
            if not vals:
                return "nullptr, 0"
            return f"k_rbCat{suffix}_{cid}, {len(vals)}"

        default_on = "true" if c["default_on"] else "false"
        lines.append(
            f"    {{ {c['bit']}, {_c_str(cid)}, {_c_str(c['label'])}, {c['priority']}, {tone_idx[c['default_tone']]}, {default_on}, "
            f"{arr_pair('aliases', 'Aliases')}, "
            f"{arr_pair('preset_prefixes', 'Prefixes')}, "
            f"{arr_pair('match_terms', 'Terms')}, "
            f"{arr_pair('match_tokens', 'Tokens')}, "
            f"{arr_pair('exact_matches', 'Exact')} }},"
        )
    lines.append("};")
    lines.append('static_assert(sizeof(k_rbAlertCats) / sizeof(k_rbAlertCats[0]) == RB_CAT_COUNT, "k_rbAlertCats size mismatch");')
    lines.append("")
    cls_elems = ", ".join(str(x) for x in classify_order)
    lines.append(f"static const uint8_t k_rbClassifyOrder[] = {{ {cls_elems} }};")
    lines.append('static_assert(sizeof(k_rbClassifyOrder) / sizeof(k_rbClassifyOrder[0]) == RB_CAT_COUNT, "k_rbClassifyOrder size mismatch");')
    lines.append("")
    lines.append("#endif  // RB_ALERT_CATALOG_IMPL")
    lines.append("")
    return "\n".join(lines)


def render_dart(data: dict[str, Any]) -> str:
    limits = data["seq_limits"]
    tones = data["tones"]
    sys_tones = data["system_tones"]
    cats = sorted(data["categories"], key=lambda c: c["bit"])
    cats_ui = sorted(cats, key=lambda c: (c["ui_order"], c["bit"]))
    cats_cls = sorted(cats, key=lambda c: (c["classify_order"], c["bit"]))

    all_mask = (1 << len(cats)) - 1
    default_mask = sum((1 << c["bit"]) for c in cats if c["default_on"])

    preset_pairs: list[tuple[str, str]] = []
    for c in cats:
        for p in c.get("presets") or []:
            preset_pairs.append((p, c["id"]))

    def fmt_notes(notes: list[list[int]]) -> str:
        if not notes:
            return "[]"
        return "[" + ", ".join(f"({hz}, {ms})" for hz, ms in notes) + "]"

    def fmt_strs(vals: list[str]) -> str:
        if not vals:
            return "[]"
        return "[" + ", ".join(_dart_str(v) for v in vals) + "]"

    lines: list[str] = [
        "// AUTO-GENERATED by tools/gen_alert_catalog.py from shared/alert_catalog.json — DO NOT EDIT.",
        "",
        "class AlertSeqLimits {",
        "  const AlertSeqLimits({",
        "    required this.maxNotes,",
        "    required this.minHz,",
        "    required this.maxHz,",
        "    required this.minMs,",
        "    required this.maxMs,",
        "    required this.maxTotalMs,",
        "  });",
        "",
        "  final int maxNotes;",
        "  final int minHz;",
        "  final int maxHz;",
        "  final int minMs;",
        "  final int maxMs;",
        "  final int maxTotalMs;",
        "}",
        "",
        "class AlertToneDef {",
        "  const AlertToneDef({",
        "    required this.id,",
        "    required this.label,",
        "    required this.notes,",
        "  });",
        "",
        "  final String id;",
        "  final String label;",
        "  final List<(int, int)> notes;",
        "}",
        "",
        "class AlertCategoryDef {",
        "  const AlertCategoryDef({",
        "    required this.id,",
        "    required this.bit,",
        "    required this.label,",
        "    required this.sfx,",
        "    required this.settingsKey,",
        "    required this.uiOrder,",
        "    required this.priority,",
        "    required this.defaultOn,",
        "    required this.defaultTone,",
        "    required this.icon,",
        "    required this.color,",
        "    required this.aliases,",
        "    required this.presets,",
        "    required this.presetPrefixes,",
        "    required this.classifyOrder,",
        "    required this.matchTerms,",
        "    required this.matchTokens,",
        "    required this.exactMatches,",
        "    required this.vibrate,",
        "  });",
        "",
        "  final String id;",
        "  final int bit;",
        "  final String label;",
        "  final String sfx;",
        "  final String settingsKey;",
        "  final int uiOrder;",
        "  final int priority;",
        "  final bool defaultOn;",
        "  final String defaultTone;",
        "  final String icon;",
        "  final String color;",
        "  final List<String> aliases;",
        "  final List<String> presets;",
        "  final List<String> presetPrefixes;",
        "  final int classifyOrder;",
        "  final List<String> matchTerms;",
        "  final List<String> matchTokens;",
        "  final List<String> exactMatches;",
        "  final List<int> vibrate;",
        "}",
        "",
        "const alertSeqLimits = AlertSeqLimits(",
        f"  maxNotes: {limits['max_notes']},",
        f"  minHz: {limits['min_hz']},",
        f"  maxHz: {limits['max_hz']},",
        f"  minMs: {limits['min_ms']},",
        f"  maxMs: {limits['max_ms']},",
        f"  maxTotalMs: {limits['max_total_ms']},",
        ");",
        "",
        f"const alertAllMask = 0x{all_mask:X};",
        f"const alertDefaultMask = 0x{default_mask:X};",
        "",
        "const alertTones = <AlertToneDef>[",
    ]
    for t in tones:
        lines.append(
            f"  AlertToneDef(id: {_dart_str(t['id'])}, label: {_dart_str(t['label'])}, notes: {fmt_notes(t['notes'])}),"
        )
    lines.append("];")
    lines.append("")
    lines.append("const alertSystemTones = <String, List<(int, int)>>{")
    for sname, notes in sys_tones.items():
        lines.append(f"  {_dart_str(sname)}: {fmt_notes(notes)},")
    lines.append("};")
    lines.append("")
    lines.append("const alertCategories = <AlertCategoryDef>[")
    for c in cats:
        vib = "[" + ", ".join(str(x) for x in c["vibrate"]) + "]"
        lines += [
            "  AlertCategoryDef(",
            f"    id: {_dart_str(c['id'])},",
            f"    bit: {c['bit']},",
            f"    label: {_dart_str(c['label'])},",
            f"    sfx: {_dart_str(c['sfx'])},",
            f"    settingsKey: {_dart_str(c['settings_key'])},",
            f"    uiOrder: {c['ui_order']},",
            f"    priority: {c['priority']},",
            f"    defaultOn: {'true' if c['default_on'] else 'false'},",
            f"    defaultTone: {_dart_str(c['default_tone'])},",
            f"    icon: {_dart_str(c['icon'])},",
            f"    color: {_dart_str(c['color'])},",
            f"    aliases: {fmt_strs(c.get('aliases') or [])},",
            f"    presets: {fmt_strs(c.get('presets') or [])},",
            f"    presetPrefixes: {fmt_strs(c.get('preset_prefixes') or [])},",
            f"    classifyOrder: {c['classify_order']},",
            f"    matchTerms: {fmt_strs(c.get('match_terms') or [])},",
            f"    matchTokens: {fmt_strs(c.get('match_tokens') or [])},",
            f"    exactMatches: {fmt_strs(c.get('exact_matches') or [])},",
            f"    vibrate: {vib},",
            "  ),",
        ]
    lines.append("];")
    lines.append("")

    ui_indices = ", ".join(f"alertCategories[{c['bit']}]" for c in cats_ui)
    cls_indices = ", ".join(f"alertCategories[{c['bit']}]" for c in cats_cls)
    lines.append(f"final alertCategoriesByUiOrder = <AlertCategoryDef>[{ui_indices}];")
    lines.append(f"final alertCategoriesByClassifyOrder = <AlertCategoryDef>[{cls_indices}];")
    lines.append("")
    lines.append("const alertPresetToCategory = <String, String>{")
    for p, cid in preset_pairs:
        lines.append(f"  {_dart_str(p)}: {_dart_str(cid)},")
    lines.append("};")
    lines.append("")
    lines += [
        "AlertCategoryDef? alertCategoryById(String id) {",
        "  for (final c in alertCategories) {",
        "    if (c.id == id) return c;",
        "  }",
        "  return null;",
        "}",
        "",
        "AlertToneDef? alertToneById(String id) {",
        "  for (final t in alertTones) {",
        "    if (t.id == id) return t;",
        "  }",
        "  return null;",
        "}",
        "",
        "List<(int, int)> alertToneNotes(String toneId) => alertToneById(toneId)?.notes ?? const [];",
        "",
    ]
    return "\n".join(lines)


def render_py(data: dict[str, Any]) -> str:
    tones = data["tones"]
    cats = sorted(data["categories"], key=lambda c: c["bit"])
    cats_ui = sorted(cats, key=lambda c: (c["ui_order"], c["bit"]))
    all_mask = (1 << len(cats)) - 1
    cycle_order = [c["id"] for c in cats_ui]

    lines: list[str] = [
        "# AUTO-GENERATED by tools/gen_alert_catalog.py from shared/alert_catalog.json — DO NOT EDIT.",
        '"""Generated alert categories and piezo tone definitions for OUI-SPY Doctor CLI."""',
        "",
        "from __future__ import annotations",
        "",
        f"ALL_CAT_MASK = 0x{all_mask:X}",
        f"DEFAULT_CYCLE_ORDER: tuple[str, ...] = {tuple(cycle_order)!r}",
        "",
        "ALERT_TONES: tuple[dict[str, object], ...] = (",
    ]
    for t in tones:
        notes_t = tuple((hz, ms) for hz, ms in t["notes"])
        lines.append(f"    {{'id': {t['id']!r}, 'label': {t['label']!r}, 'notes': {notes_t!r}}},")
    lines += [
        ")",
        "",
        "ALERT_CATEGORIES: tuple[dict[str, object], ...] = (",
    ]
    for c in cats:
        lines.append(
            f"    {{'id': {c['id']!r}, 'bit': {c['bit']!r}, 'label': {c['label']!r}, "
            f"'default_on': {c['default_on']!r}, 'default_tone': {c['default_tone']!r}}},"
        )
    lines.append(")")
    lines.append("")
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Generate alert catalog outputs and check preset drift.")
    ap.add_argument("--check", action="store_true", help="Fail if generated files are missing or stale.")
    args = ap.parse_args(argv)

    data = json.loads(CATALOG_PATH.read_text(encoding="utf-8"))
    det_presets = parse_det_presets(DET_PRESETS_PATH)
    validate_catalog(data, det_presets)

    outputs = {
        OUT_CPP: render_cpp(data),
        OUT_DART: render_dart(data),
        OUT_PY: render_py(data),
    }

    if args.check:
        stale = []
        for path, content in outputs.items():
            if not path.exists() or path.read_text(encoding="utf-8") != content:
                stale.append(str(path.relative_to(ROOT)))
        if stale:
            _fail(f"Generated alert catalog files are stale: {', '.join(stale)}. Run: python3 tools/gen_alert_catalog.py")
        print(
            f"OK alert catalog ({len(data['tones'])} tones, {len(data['categories'])} categories, "
            f"{len(det_presets)} presets verified)"
        )
        return 0

    for path, content in outputs.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
        print(f"Wrote {path.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
