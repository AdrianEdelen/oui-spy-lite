#!/usr/bin/env python3
"""Unit tests for tools/ouispy_doctor.py."""

from __future__ import annotations

import io
import json
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

import ouispy_doctor as doc


class DoctorTests(unittest.TestCase):
    def _run_replay(self, lines: list[str], extra: list[str] | None = None) -> tuple[int, str]:
        with tempfile.NamedTemporaryFile("w", suffix=".log", delete=False, encoding="utf-8") as tf:
            tf.write("\n".join(lines) + "\n")
            path = Path(tf.name)
        try:
            buf = io.StringIO()
            args = ["--replay", str(path), *(extra or [])]
            with redirect_stdout(buf):
                rc = doc.main(args)
            return rc, buf.getvalue()
        finally:
            path.unlink(missing_ok=True)

    def test_healthy_lite_board(self) -> None:
        lines = [
            'DIAG {"v":1,"id":"712B3C","kind":"ouispyblue","fw":"Dec 31 2026 23:10:18","chip_rev":2,"cores":2,"mhz":240,"flash_mb":8,"part":"app0","ota_pending":0,"reset":1,"crash":"","up_s":120,"heap":145000,"heap_min":120000,"heap_big":90000,"psram":0,"psram_big":0,"nvs_free":320,"nvs_used":180,"nvs_tot":500,"mode":"detector","wd":1,"filters":18,"bvol":45,"bmask":127,"bon":1,"lon":1,"ble_pct":50,"ble_passive":0}',
            'TLM {"v":1,"id":"712B3C","kind":"ouispyblue","app":"detector","up":120,"heap":145000,"nvs":320,"filters":18,"wdon":1,"wd":[10,20],"bvol":45,"bmask":127,"bon":1,"lon":1}',
            'TLM {"v":1,"id":"712B3C","kind":"ouispyblue","app":"detector","up":125,"heap":144000,"nvs":320,"filters":18,"wdon":1,"wd":[17,31],"bvol":45,"bmask":127,"bon":1,"lon":1}',
        ]
        rc, out = self._run_replay(lines, ["--strict"])
        self.assertEqual(rc, 0, out)
        self.assertIn("9 pass, 0 warn, 0 fail, 0 skip", out)
        self.assertIn("+7 Wi-Fi frames", out)
        self.assertIn("+11 BLE adverts", out)

    def test_stock_firmware_warns_cleanly(self) -> None:
        lines = [
            'TLM {"v":1,"id":"AABBCC","kind":"ouispyblue","app":"detector","up":60,"heap":130000,"nvs":250,"filters":12,"wdon":1,"wd":[5,8]}',
            'TLM {"v":1,"id":"AABBCC","kind":"ouispyblue","app":"detector","up":65,"heap":129000,"nvs":250,"filters":12,"wdon":1,"wd":[9,12]}',
            'OK blescan 50 % active (while a phone is linked; the whole radio otherwise)',
            'OK audio buzzer=1 led=0',
            'RST {"node":"AABBCC","fw":"Dec31 23:10:18U"}',
        ]
        rc, out = self._run_replay(lines, ["--json"])
        self.assertEqual(rc, 0, out)
        rep = json.loads(out)
        by_id = {c["id"]: c for c in rep["checks"]}
        self.assertEqual(by_id["identity"]["status"], "warn")
        self.assertEqual(by_id["stability"]["status"], "skip")
        self.assertEqual(by_id["buzzer"]["status"], "skip")
        self.assertEqual(by_id["ble"]["status"], "pass")
        self.assertEqual(rep["board"]["id"], "AABBCC")
        self.assertIs(rep["board"]["buzzer_on"], True)
        self.assertIs(rep["board"]["led_on"], False)

    def test_unhealthy_board_and_redaction(self) -> None:
        lines = [
            'blepin 123456',
            'ap_pass=SuperSecretWifiPass',
            'DIAG {"v":1,"id":"DEAD01","kind":"ouispyblue","fw":"Dec 31 2026 23:10:18","reset":4,"crash":"LoadProhibited at 0x4200","up_s":4,"heap":18000,"heap_min":10000,"heap_big":8000,"nvs_free":10,"nvs_tot":500,"mode":"detector","wd":1,"filters":0,"bvol":0,"bmask":0,"bon":0,"lon":1,"ble_pct":10,"ble_passive":1}',
            'TLM {"v":1,"id":"DEAD01","kind":"ouispyblue","app":"detector","up":4,"heap":18000,"nvs":10,"filters":0,"wdon":1,"wd":[3,4],"bvol":0,"bmask":0,"bon":0,"lon":1}',
        ]
        rc, out = self._run_replay(lines, ["--json"])
        self.assertEqual(rc, 1)
        self.assertNotIn("123456", out)
        self.assertNotIn("SuperSecretWifiPass", out)
        rep = json.loads(out)
        by_id = {c["id"]: c for c in rep["checks"]}
        self.assertEqual(by_id["memory"]["status"], "fail")
        self.assertEqual(by_id["stability"]["status"], "fail")
        self.assertEqual(by_id["ble"]["status"], "fail")
        self.assertEqual(by_id["detector"]["status"], "fail")
        self.assertEqual(by_id["buzzer"]["status"], "warn")
        self.assertIn("blepin ***", "\n".join(rep["raw"]))
        self.assertIn("ap_pass=***", "\n".join(rep["raw"]))


if __name__ == "__main__":
    unittest.main()
