#!/usr/bin/env python3
"""Unit tests for tools/gen_app_manifest.py."""

import hashlib
import json
import pathlib
import tempfile
import unittest

from gen_app_manifest import build_manifest, main, parse_badging


SAMPLE_ARM64 = """package: name='com.ouispy.lite' versionCode='20272100' versionName='2027.1.0' platformBuildVersionName='16'
sdkVersion:'28'
application-label:'OUI-SPY Lite'
"""

SAMPLE_ARMV7 = """package: name='com.ouispy.lite' versionCode='20271100' versionName='2027.1.0'
application-label:'OUI-SPY Lite'
"""

SAMPLE_UNIVERSAL = """package: name='com.ouispy.lite' versionCode='20270100' versionName='2027.1.0'
application-label:'OUI-SPY Lite'
"""


class GenAppManifestTest(unittest.TestCase):
    def test_parse_badging_handles_split_abi_offsets(self) -> None:
        self.assertEqual(
            parse_badging(SAMPLE_ARM64),
            {
                "package": "com.ouispy.lite",
                "versionCode": 20272100,
                "versionName": "2027.1.0",
                "label": "OUI-SPY Lite",
            },
        )
        self.assertEqual(parse_badging(SAMPLE_ARMV7)["versionCode"], 20271100)
        self.assertEqual(parse_badging(SAMPLE_UNIVERSAL)["versionCode"], 20270100)

    def test_parse_badging_rejects_missing_fields(self) -> None:
        with self.assertRaises(ValueError):
            parse_badging("application-label:'OUI-SPY Lite'\n")
        with self.assertRaises(ValueError):
            parse_badging("package: name='com.ouispy.lite' versionCode='1' versionName='2027.1.0'\n")

    def test_build_manifest_end_to_end_and_rejections(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td)
            arm64 = root / "OUI-SPY-Lite-arm64.apk"
            armv7 = root / "OUI-SPY-Lite-armv7.apk"
            univ = root / "OUI-SPY-Lite-universal.apk"
            arm64.write_bytes(b"arm64-bytes")
            armv7.write_bytes(b"armv7-bytes-123")
            univ.write_bytes(b"universal-bytes!")

            badging_map = {
                arm64: SAMPLE_ARM64,
                armv7: SAMPLE_ARMV7,
                univ: SAMPLE_UNIVERSAL,
            }

            manifest = build_manifest(
                channel="stable",
                tag="v2027.1.0",
                version="2027.1.0",
                build=20270100,
                commit="43a9a39",
                expected_package="com.ouispy.lite",
                expected_label="OUI-SPY Lite",
                apks=[("arm64-v8a", arm64), ("armeabi-v7a", armv7), ("universal", univ)],
                aapt2="mock-aapt2",
                badging_runner=lambda _tool, path: badging_map[path],
                built_at="2027-01-01T18:00:00Z",
            )

            self.assertEqual(manifest["schema"], 1)
            self.assertEqual(manifest["app"], "oui-spy-lite")
            self.assertEqual(manifest["channel"], "stable")
            self.assertEqual(manifest["build"], 20270100)
            self.assertEqual(manifest["builtAt"], "2027-01-01T18:00:00Z")
            apks = manifest["apks"]
            self.assertEqual(apks["arm64-v8a"]["versionCode"], 20272100)
            self.assertEqual(apks["arm64-v8a"]["size"], len(b"arm64-bytes"))
            self.assertEqual(
                apks["arm64-v8a"]["sha256"],
                hashlib.sha256(b"arm64-bytes").hexdigest(),
            )
            self.assertEqual(apks["armeabi-v7a"]["versionCode"], 20271100)
            self.assertEqual(apks["universal"]["versionCode"], 20270100)

            # Wrong package rejected
            with self.assertRaisesRegex(ValueError, "package"):
                build_manifest(
                    channel="rc",
                    tag="v2027.1.1-rc.1",
                    version="2027.1.0",
                    build=20270100,
                    commit="43a9a39",
                    expected_package="com.ouispy.lite.rc",
                    expected_label="OUI-SPY Lite",
                    apks=[("arm64-v8a", arm64)],
                    aapt2="mock-aapt2",
                    badging_runner=lambda _t, _p: SAMPLE_ARM64,
                )

            # Wrong label rejected
            with self.assertRaisesRegex(ValueError, "label"):
                build_manifest(
                    channel="stable",
                    tag="v2027.1.0",
                    version="2027.1.0",
                    build=20270100,
                    commit="43a9a39",
                    expected_package="com.ouispy.lite",
                    expected_label="OUI-SPY Lite Experimental",
                    apks=[("arm64-v8a", arm64)],
                    aapt2="mock-aapt2",
                    badging_runner=lambda _t, _p: SAMPLE_ARM64,
                )

            # Wrong versionName rejected
            with self.assertRaisesRegex(ValueError, "versionName"):
                build_manifest(
                    channel="stable",
                    tag="v2027.1.0",
                    version="2027.1.1",
                    build=20270101,
                    commit="43a9a39",
                    expected_package="com.ouispy.lite",
                    expected_label="OUI-SPY Lite",
                    apks=[("arm64-v8a", arm64)],
                    aapt2="mock-aapt2",
                    badging_runner=lambda _t, _p: SAMPLE_ARM64,
                )

    def test_cli_writes_json_with_stub_aapt2(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td)
            apk = root / "OUI-SPY-Lite-arm64.apk"
            apk.write_bytes(b"apk-data")
            out = root / "dist" / "app-manifest.json"
            stub = root / "aapt2"
            stub.write_text(
                "#!/bin/sh\ncat <<'EOF'\n" + SAMPLE_ARM64 + "EOF\n",
                encoding="utf-8",
            )
            stub.chmod(0o755)
            rc = main([
                "--channel", "stable",
                "--tag", "v2027.1.0",
                "--version", "2027.1.0",
                "--build", "20270100",
                "--commit", "43a9a39",
                "--expected-package", "com.ouispy.lite",
                "--expected-label", "OUI-SPY Lite",
                "--aapt2", str(stub),
                "--apk", f"arm64-v8a={apk}",
                "--out", str(out),
            ])
            self.assertEqual(rc, 0)
            data = json.loads(out.read_text(encoding="utf-8"))
            self.assertEqual(data["apks"]["arm64-v8a"]["file"], apk.name)


if __name__ == "__main__":
    unittest.main()
