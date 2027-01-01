#!/usr/bin/env python3
"""Unit tests for tools/check_stable_invariance.py."""

import unittest

from check_stable_invariance import (
    DiffHunk,
    all_commits_approved_by_label,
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

    def test_parse_diff_hunks_captures_added_and_removed(self) -> None:
        diff = (
            "--- a/app/lib/main.dart\n"
            "+++ b/app/lib/main.dart\n"
            "@@ -1,2 +2,2 @@\n"
            "-old1\n"
            "+line1\n"
            "+line2\n"
            "@@ -10,1 +12,1 @@\n"
            "-old2\n"
            "+line3\n"
        )
        self.assertEqual(
            parse_diff_hunks(diff),
            [
                DiffHunk(added=["line1", "line2"], removed=["old1"]),
                DiffHunk(added=["line3"], removed=["old2"]),
            ],
        )

    def test_app_diff_rules_passing(self) -> None:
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
            "app/lib/data/exp_flags.dart": [
                DiffHunk(
                    added=["  /// Feature description.", "  static const bool foo = isExperimentalBuild;"],
                    removed=[],
                )
            ],
            "app/lib/views/lite_settings_view.dart": [
                DiffHunk(added=["if (ExpFlags.inAppUpdater) const SizedBox(),"], removed=[]),
                DiffHunk(added=["if (!ExpFlags.inAppUpdater) oldWidget(),"], removed=["oldWidget(),"]),
            ],
            "app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/Foo.kt": [
                DiffHunk(added=["// exp-only: experimental hook", "val x = 1"], removed=[])
            ],
        }
        self.assertEqual(check_app_diff_entries(entries, hunks), [])

        # Kotlin hunk with only comment/import lines passes.
        v_comment = check_app_diff_entries(
            [("M", "app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/AppEngine.kt")],
            {
                "app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/AppEngine.kt": [
                    DiffHunk(added=["// just a comment"], removed=[])
                ]
            },
        )
        self.assertEqual(v_comment, [])

    def test_app_diff_rules_failing(self) -> None:
        # Unflagged Dart edit.
        v1 = check_app_diff_entries(
            [("M", "app/lib/views/lite_settings_view.dart")],
            {
                "app/lib/views/lite_settings_view.dart": [
                    DiffHunk(added=["final x = 42;"], removed=[])
                ]
            },
        )
        self.assertEqual(len(v1), 1)
        self.assertIn("ExpFlags.", v1[0])

        # Pure deletion hunk in existing Dart file (catches unflagged PR #16).
        v_del_hunk = check_app_diff_entries(
            [("M", "app/lib/main.dart")],
            {"app/lib/main.dart": [DiffHunk(added=[], removed=["IconButton(tooltip: 'Alerts'),"])]},
        )
        self.assertEqual(len(v_del_hunk), 1)
        self.assertIn("hunk #1", v_del_hunk[0])

        # Multi-hunk Dart file where hunk #1 is guarded and hunk #2 is unguarded.
        v_multi = check_app_diff_entries(
            [("M", "app/lib/main.dart")],
            {
                "app/lib/main.dart": [
                    DiffHunk(added=["if (!ExpFlags.foo) widget(),"], removed=["widget(),"]),
                    DiffHunk(added=["final sneaky = true;"], removed=[]),
                ]
            },
        )
        self.assertEqual(len(v_multi), 1)
        self.assertIn("hunk #2", v_multi[0])

        # exp_flags.dart flipping a flag to true or deleting an existing flag.
        v_flag_true = check_app_diff_entries(
            [("M", "app/lib/data/exp_flags.dart")],
            {
                "app/lib/data/exp_flags.dart": [
                    DiffHunk(added=["  static const bool foo = true;"], removed=[])
                ]
            },
        )
        self.assertEqual(len(v_flag_true), 1)
        self.assertIn("isExperimentalBuild", v_flag_true[0])

        v_flag_del = check_app_diff_entries(
            [("M", "app/lib/data/exp_flags.dart")],
            {
                "app/lib/data/exp_flags.dart": [
                    DiffHunk(added=[], removed=["  static const bool foo = isExperimentalBuild;"])
                ]
            },
        )
        self.assertEqual(len(v_flag_del), 1)
        self.assertIn("deleting or modifying", v_flag_del[0])

        # Pure deletion hunk in Kotlin and unguarded new Kotlin file.
        v_kt_del = check_app_diff_entries(
            [("M", "app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/AppEngine.kt")],
            {
                "app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/AppEngine.kt": [
                    DiffHunk(added=[], removed=["foo()"])
                ]
            },
        )
        self.assertEqual(len(v_kt_del), 1)
        self.assertIn("exp-only", v_kt_del[0])

        v_kt_new = check_app_diff_entries(
            [("A", "app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/New.kt")],
            {
                "app/android/app/src/main/kotlin/com/colonelpanic/ouispy/ouispy_mesh/New.kt": [
                    DiffHunk(added=["class New"], removed=[])
                ]
            },
        )
        self.assertEqual(len(v_kt_new), 1)
        self.assertIn("exp-only", v_kt_new[0])

        # Protected files and non-experimental app/ paths.
        for path in (
            "app/android/app/src/main/AndroidManifest.xml",
            "app/android/build.gradle.kts",
            "app/android/settings.gradle.kts",
            "app/assets/foo.png",
            "app/android/app/src/main/res/values/strings.xml",
            "app/native/foo.c",
        ):
            v = check_app_diff_entries([("M", path)], {})
            self.assertEqual(len(v), 1, f"expected violation for {path}")

        # Deleted file under app/lib/.
        v_rm = check_app_diff_entries([("D", "app/lib/data/old.dart")], {})
        self.assertEqual(len(v_rm), 1)
        self.assertIn("deleting", v_rm[0])

    def test_all_commits_approved_by_label(self) -> None:
        approved_pr = {"merged_at": "2027-01-01T00:00:00Z", "labels": [{"name": "allow-stable-change"}]}
        unlabeled_pr = {"merged_at": "2027-01-01T00:00:00Z", "labels": [{"name": "bug"}]}
        unmerged_pr = {"merged_at": None, "labels": [{"name": "allow-stable-change"}]}

        self.assertFalse(all_commits_approved_by_label([]))
        self.assertFalse(all_commits_approved_by_label([[]]))
        self.assertFalse(all_commits_approved_by_label([[unlabeled_pr]]))
        self.assertFalse(all_commits_approved_by_label([[unmerged_pr]]))
        self.assertFalse(all_commits_approved_by_label([[approved_pr], []]))
        self.assertTrue(all_commits_approved_by_label([[approved_pr]]))
        self.assertTrue(all_commits_approved_by_label([[unlabeled_pr, approved_pr], [approved_pr]]))


if __name__ == "__main__":
    unittest.main()
