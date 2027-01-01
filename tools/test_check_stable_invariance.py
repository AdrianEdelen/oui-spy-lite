#!/usr/bin/env python3
"""Unit tests for tools/check_stable_invariance.py."""

import unittest

from check_stable_invariance import (
    check_app_diff_entries,
    compare_elf_snapshots,
    parse_diff_hunks,
    parse_nm_output,
    parse_readelf_sections,
)

SAMPLE_NM = """app_main T 42001234 00000080
rb_buzz_init T 42002000 00000040
g_state b 3fc91000 00000010
"""

SAMPLE_READELF = """Section Headers:
  [Nr] Name              Type            Addr     Off    Size   ES Flg Lk Inf Al
  [ 1] .flash.rodata     PROGBITS        3c000020 001020 01a200 00   A  0   0 16
  [ 2] .dram0.data       PROGBITS        3fc90000 01b220 002100 00  WA  0   0 16
  [ 3] .iram0.text       PROGBITS        40374000 01d320 008400 00  AX  0   0 16
  [ 4] .dram0.bss        NOBITS          3fc92100 025720 006500 00  WA  0   0 16
  [ 5] .flash.text       PROGBITS        42000020 026020 120000 00  AX  0   0 16
  [ 6] .comment          PROGBITS        00000000 146020 000100 01  MS  0   0  1
"""


class CheckStableInvarianceTest(unittest.TestCase):
    def test_parse_nm_and_readelf(self) -> None:
        syms = parse_nm_output(SAMPLE_NM)
        self.assertEqual(
            syms,
            [("app_main", "T"), ("g_state", "b"), ("rb_buzz_init", "T")],
        )
        secs = parse_readelf_sections(SAMPLE_READELF)
        self.assertEqual(
            secs,
            {
                ".flash.rodata": 0x01A200,
                ".dram0.data": 0x002100,
                ".iram0.text": 0x008400,
                ".dram0.bss": 0x006500,
                ".flash.text": 0x120000,
            },
        )

    def test_compare_elf_snapshots(self) -> None:
        base_syms = parse_nm_output(SAMPLE_NM)
        base_secs = parse_readelf_sections(SAMPLE_READELF)

        # Identical passes (even if addresses differ in raw nm).
        moved_syms = parse_nm_output(
            "app_main T 42009999 00000080\nrb_buzz_init T 42008888 00000040\ng_state b 3fc99999 00000010\n"
        )
        self.assertEqual(compare_elf_snapshots(base_syms, base_secs, moved_syms, dict(base_secs)), [])

        # Added symbol fails.
        extra_syms = sorted(base_syms + [("exp_only_leak", "T")])
        issues = compare_elf_snapshots(base_syms, base_secs, extra_syms, dict(base_secs))
        self.assertTrue(any("exp_only_leak" in s for s in issues))

        # .flash.text delta fails.
        bigger_secs = dict(base_secs)
        bigger_secs[".flash.text"] += 16
        issues = compare_elf_snapshots(base_syms, base_secs, base_syms, bigger_secs)
        self.assertTrue(any(".flash.text" in s and "+16 B" in s for s in issues))

    def test_app_diff_rules(self) -> None:
        # Passing: flagged Dart edit, new Dart file, experimental manifest, test, exp_flags, generated file.
        entries = [
            ("M", "app/lib/data/exp_flags.dart"),
            ("M", "app/lib/data/foo_gen.dart"),
            ("A", "app/lib/data/new_feature.dart"),
            ("A", "app/android/app/src/experimental/AndroidManifest.xml"),
            ("A", "app/android/app/src/experimental/res/drawable/ic_launcher_badge_exp.xml"),
            ("A", "app/android/app/src/rc/res/drawable/ic_launcher_badge_rc.xml"),
            ("M", "app/test/new_feature_test.dart"),
            ("M", "app/lib/views/lite_settings_view.dart"),
            ("M", "app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/Foo.kt"),
        ]
        hunks = {
            "app/lib/views/lite_settings_view.dart": [["if (ExpFlags.inAppUpdater) const SizedBox(),"]],
            "app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/Foo.kt": [
                ["// exp-only: experimental hook", "val x = 1"]
            ],
        }
        self.assertEqual(check_app_diff_entries(entries, hunks), [])

        # Failing: unflagged Dart edit.
        v1 = check_app_diff_entries(
            [("M", "app/lib/views/lite_settings_view.dart")],
            {"app/lib/views/lite_settings_view.dart": [["final x = 42;"]]},
        )
        self.assertEqual(len(v1), 1)
        self.assertIn("ExpFlags.", v1[0])

        # Failing: AndroidManifest.xml edit.
        v2 = check_app_diff_entries([("M", "app/android/app/src/main/AndroidManifest.xml")], {})
        self.assertEqual(len(v2), 1)
        self.assertIn("protected", v2[0])

        # Failing: deleted file under app/lib/.
        v3 = check_app_diff_entries([("D", "app/lib/data/old.dart")], {})
        self.assertEqual(len(v3), 1)
        self.assertIn("deleting", v3[0])

        # Failing: unguarded Kotlin edit.
        v4 = check_app_diff_entries(
            [("M", "app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/AppEngine.kt")],
            {"app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/AppEngine.kt": [["foo()"]]},
        )
        self.assertEqual(len(v4), 1)
        self.assertIn("exp-only", v4[0])

        # Passing: Kotlin hunk with only comment/import lines.
        v5 = check_app_diff_entries(
            [("M", "app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/AppEngine.kt")],
            {"app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/AppEngine.kt": [["// just a comment"]]},
        )
        self.assertEqual(v5, [])

        # parse_diff_hunks groups hunks cleanly.
        diff = "@@ -1,0 +2,2 @@\n+line1\n+line2\n@@ -10,0 +12,1 @@\n+line3\n"
        self.assertEqual(parse_diff_hunks(diff), [["line1", "line2"], ["line3"]])


if __name__ == "__main__":
    unittest.main()
