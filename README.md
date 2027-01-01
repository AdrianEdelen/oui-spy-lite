# OUI-SPY Lite

Streamlined 3-tab Android app and patched ESP32-S3 firmware for the regular 2-PCB **OUI-SPY** (Seeed XIAO ESP32-S3 with piezo buzzer).

> **Upstream attribution & license:** This repository is a modified derivative of `colonelpanichacks/oui-spy-recon` (`0.2.359`) and `colonelpanichacks/oui-spy-recon-blue`, redistributed under the **GNU General Public License v3.0** (see [`LICENSE`](LICENSE) and [`CHANGELOG.md`](CHANGELOG.md)).

---

## Repository Layout

- [`app/`](app/) — Flutter Android app (`com.ouispy.lite`, label **OUI-SPY Lite**), with built-in GitHub Releases firmware fetching + bundled offline fallback.
- [`firmware/`](firmware/) — Patched PlatformIO firmware (`ouispyblue` target for Seeed XIAO ESP32-S3) and host C++ tests (`firmware/test/host/rb_buzz_lite_test.cpp`).
- [`tools/sync_firmware.py`](tools/sync_firmware.py) — Validates a compiled `ouispyblue` ESP32-S3 binary and syncs it into `app/assets/firmware/` and `dist/`.
- [`tools/ouispy_doctor.py`](tools/ouispy_doctor.py) — Standalone USB serial diagnostic CLI (auto-detects ESP32-S3 VID `0x303A`, replay/JSON/strict modes, optional beep tests).
- [`.github/workflows/`](.github/workflows/) — Automated CI (`ci.yml`), rolling experimental pre-release (`experimental.yml`), and tagged CalVer release pipelines (`release.yml`).

---

## Highlights (v2027.1.0)

### Firmware (`ouispyblue-lite.bin`)
- **Real piezo volume (`0–100%`, default `45%`):** NVS-persisted perceptual duty scaling across all buzzer output paths.
- **7 distinct hardware alert melodies:** Flock/ALPR, Police/Axon, Smart Glasses/Wearables, Trackers, Drones (Remote ID), Following, and Other hits — plus per-category hardware mute mask (`buzzvol` / `buzzcat` / `buzztest` / `buzzalert`) and live telemetry (`"bvol"`, `"bmask"`, `"bon"`, `"lon"` in `TLM`).
- **Diagnostics (`diag` & `tlm`):** read-only `DIAG {...}` JSON reporting chip/flash/OTA partition, reset reason, last crash, uptime, heap/min/largest block, PSRAM, NVS stats, mode/filters, buzzer/LED state, and BLE scan duty/passive mode.
- **Simultaneous 2.4 GHz Wi-Fi Flock/ALPR + Police detection:** runs alongside unified `Detector` + wardriving (`wd`), stays active on channels 1–11 in detector mode even when wardriving is off, and uses task-safe queue locking with duplicate-MAC coalescing.
- **Unified classification & fixes:** aligned `rb_buzz_classify()` with app-side `det_kinds.dart` (Raven `3100–3500`, Genetec, Meta `FD5F`, Find My `004C:1219`, Find Hub `FEAA:4`, Axon/i-PRO, `RID`), fixed `pauseScan()` retries on `RB_BUSY`, fixed `alertTick()` with mesh off, suppressed RE-3s spam on bare XIAO boards, and auto-started `detector` on boot.

### Android App (`OUI-SPY Lite`)
- **3 tabs (`Track` / `Map` / `Settings`):** unified **Start Tracking / Pause Tracking** flow, understated flat dark UI (`3px`/`4px` square corners, Phosphor vector icons).
- **Split `OUI-SPY Board` vs `This Phone` settings:** offline board controls collapse to a clean status line; live controls stay disabled until authoritative `TLM`/`RST`/`det`/`blescan` replies arrive; phone-local sounds never write to board NVS.
- **Verified link & FIFO call-and-response controls:** never reports `Connected` without an open transport, wipes stale state on disconnect, routes every board command through a shared FIFO confirmation queue with verb-scoped `ERR` matching and monotonic watchdogs, and displays a live top-bar RX activity indicator and log-tail strip.
- **Lean secondary views & hardened manifest:** streamlined `LiteDeviceView`, `LiteSignaturesView`, `ConsoleView` (board-only, redacted search), `FollowSettings`, `PairingPinSettings` (quiet/redacted, default PIN warning), `SavedMapsView`, and `MapMakerView` (offline device cache only), with `usesCleartextTraffic="false"` and unused upstream components removed from `AndroidManifest.xml`.
- **Quick Silence:** persisted top-bar toggle that silences all app notifications/sounds immediately and reconciles the board buzzer safely once connected and LED state is known.
- **OUI-SPY Doctor:** **Settings → OUI-SPY Board → OUI-SPY Doctor** runs 10 read-only checks (link, firmware identity, memory/NVS, reset/crash stability, BLE scan duty, detector/filters, live Wi-Fi & BLE RF intake, buzzer/mute mask, phone GPS), plus user-triggered **Test Pip**, **Cycle All 7 Beeps**, **Blink LED**, and redacted report copy (raw GPS coordinates omitted).
- **Known Devices:** parallel to **This is mine** for recognized third-party devices — mutes alerts and excludes the device from Following-you without labeling it yours.
- **Unified Signals Log:** **All Signals** merges wardrive packets, targets, and every alert (even `DET`-only hits without a `WD` packet), with an **Alerts** filter chip and `Mine` / `Known` tags.
- **In-app GitHub Releases firmware updater:** **Settings → OUI-SPY Board → OUI-SPY Lite Firmware** checks `AdrianEdelen/oui-spy-lite`, verifies SHA-256 + ESP32-S3 `ouispyblue` headers, caches atomically offline, and flashes over BLE or USB (optional private-repo read-only token stored write-only in encrypted device storage).

---

## Install & Update (Android)

1. Download **`OUI-SPY-Lite-arm64.apk`** (recommended for modern 64-bit Android phones) from [GitHub Releases](../../releases) and install it (package `com.ouispy.lite` sits cleanly alongside the original app).
2. Open **OUI-SPY Lite**, grant Bluetooth, Location, and Notification permissions, and connect in **Settings → Connection** (default BLE PIN: `123456`; change it under **Settings → OUI-SPY Board → Board Advanced → Bluetooth PIN**).
3. Go to **Settings → OUI-SPY Board → OUI-SPY Lite Firmware** to flash the bundled firmware or pull the latest release straight from GitHub over BLE or USB.
4. Reconnect, tune buzzer volume and category mutes in **Settings → OUI-SPY Board**, run **OUI-SPY Doctor** to verify health, and use **Track → Start Tracking** + **Map → Sessions** to log and export sessions.

---

## OUI-SPY Doctor CLI (USB)

```bash
python3 tools/ouispy_doctor.py              # auto-detect ESP32-S3 and run 9 read-only checks
python3 tools/ouispy_doctor.py --beep       # also play one buzzer test pip
python3 tools/ouispy_doctor.py --all-beeps  # cycle all 7 board melodies
python3 tools/ouispy_doctor.py --json --out doctor.json
python3 tools/ouispy_doctor.py --replay board.log --strict
```

---

## Building From Source

### Firmware + Sync
```bash
cd firmware
g++ -std=gnu++17 -O1 -Wall -Wextra -I test/host/buzz_stub -I lib/oui_mesh/src test/host/rb_buzz_lite_test.cpp -o /tmp/rb_buzz_lite_test
/tmp/rb_buzz_lite_test

cd ouispy
pio run
cd ../..
python3 tools/sync_firmware.py --tag v2027.1.0
python3 tools/test_ouispy_doctor.py
```

### Android App
```bash
cd app
flutter pub get
flutter analyze
flutter test
flutter build apk --release --split-per-abi
```

### Automated Releases & Android Signing Secrets
Push any CalVer `vYYYY.M.MICRO` tag (e.g. `git tag v2027.1.0 && git push origin v2027.1.0`) or manually run the **Release** workflow in GitHub Actions. It compiles and tests the firmware, bundles the fresh binary into the app, runs `flutter analyze` + `flutter test`, builds split (`arm64`, `armv7`) and universal APKs + `SHA256SUMS.txt`, and publishes all assets directly to GitHub Releases.

To sign CI APKs consistently so future releases upgrade in place without uninstalling, add these optional repository secrets:
- `ANDROID_KEYSTORE_B64` (base64-encoded `.jks`/`.p12` keystore)
- `ANDROID_KEYSTORE_PASSWORD`
- `ANDROID_KEY_ALIAS`
- `ANDROID_KEY_PASSWORD`

Without those secrets, CI falls back to debug signing.

### Release Channels (Stable vs Experimental)
- **Single branch (`main`):** Both Stable and Experimental build from `main` using zero-cost compile-time flags — no separate long-lived branch or syncing required.
  - Flutter app flags live in [`app/lib/data/exp_flags.dart`](app/lib/data/exp_flags.dart) (`ExpFlags` / `isExperimentalBuild`, tree-shaken out of Stable APKs).
  - ESP32-S3 firmware flags live in [`firmware/lib/oui_mesh/src/ouispy_exp.h`](firmware/lib/oui_mesh/src/ouispy_exp.h) (`OUISPY_EXPERIMENTAL` / `OUISPY_EXP_*`, stripped by the preprocessor in `[env:ouispy]` and enabled in `[env:ouispy_experimental]`).
- **Stable (CalVer `vYYYY.M.MICRO` tags, e.g. `v2027.1.0`):** Publishes `OUI-SPY Lite` (`com.ouispy.lite`) and `[env:ouispy]` firmware as the **Latest** GitHub Release with experimental flags disabled.
- **Experimental (rolling pre-release):** `.github/workflows/experimental.yml` runs on pushes to `main` (ignoring pure doc edits) or manual `workflow_dispatch` (including from PR branches), skips unchanged commits, builds with `APP_CHANNEL=experimental` and `-DOUISPY_EXPERIMENTAL=1`, and updates a single rolling **Pre-release** (`experimental`) without affecting **Latest**.
- **Side-by-side Android installs:** Experimental APKs install as **`OUI-SPY Lite Experimental`** (`com.ouispy.lite.experimental`) with a monotonic timestamp `versionCode`, keeping Stable app data separate.
- **In-app firmware switching:** Both Stable and Experimental builds expose **Stable / Experimental** switching inside **Settings → OUI-SPY Board → OUI-SPY Lite Firmware**.
