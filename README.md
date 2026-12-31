# OUI-SPY Lite

Streamlined 3-tab Android app and patched ESP32-S3 firmware for the regular 2-PCB **OUI-SPY** (Seeed XIAO ESP32-S3 with piezo buzzer).

> **Upstream attribution & license:** This repository is a modified derivative of `colonelpanichacks/oui-spy-recon` (`0.2.359`) and `colonelpanichacks/oui-spy-recon-blue`, redistributed under the **GNU General Public License v3.0** (see [`LICENSE`](LICENSE) and [`CHANGELOG.md`](CHANGELOG.md)).

---

## Repository Layout

- [`app/`](app/) — Flutter Android app (`com.ouispy.lite`, label **OUI-SPY Lite**, `0.1.0`), with built-in GitHub Releases firmware fetching + bundled offline fallback.
- [`firmware/`](firmware/) — Patched PlatformIO firmware (`ouispyblue` target for Seeed XIAO ESP32-S3) and host C++ tests (`firmware/test/host/rb_buzz_lite_test.cpp`).
- [`tools/sync_firmware.py`](tools/sync_firmware.py) — Validates a compiled `ouispyblue` ESP32-S3 binary and syncs it into `app/assets/firmware/` and `dist/`.
- [`.github/workflows/`](.github/workflows/) — Automated CI (`ci.yml`) and tagged release pipelines (`release.yml`).

---

## Highlights (v0.1.0)

### Firmware (`ouispyblue-lite.bin`)
- **Real piezo volume (`0–100%`, default `45%`):** NVS-persisted perceptual duty scaling across all buzzer output paths.
- **7 distinct hardware alert melodies:** Flock/ALPR, Police/Axon, Smart Glasses/Wearables, Trackers, Drones (Remote ID), Following, and Other hits — plus per-category hardware mute mask (`buzzvol` / `buzzcat` / `buzztest` / `buzzalert`) and live telemetry (`"bvol"`, `"bmask"`, `"bon"`, `"lon"` in `TLM`).
- **Simultaneous 2.4 GHz Wi-Fi Flock/ALPR + Police detection:** runs alongside unified `Detector` + wardriving (`wd`), stays active on channels 1–11 in detector mode even when wardriving is off, and uses task-safe queue locking with duplicate-MAC coalescing.
- **Unified classification & fixes:** aligned `rb_buzz_classify()` with app-side `det_kinds.dart` (Raven `3100–3500`, Genetec, Meta `FD5F`, Find My `004C:1219`, Find Hub `FEAA:4`, Axon/i-PRO, `RID`), fixed `pauseScan()` retries on `RB_BUSY`, fixed `alertTick()` with mesh off, suppressed RE-3s spam on bare XIAO boards, and auto-started `detector` on boot.

### Android App (`OUI-SPY Lite`)
- **3 tabs (`Track` / `Map` / `Settings`):** unified **Start Tracking / Pause Tracking** flow (switches wardriving to manual sessions mode so Pause stays paused), understated flat dark UI (`3px`/`4px` square corners, Phosphor vector icons, no neon/brackets/topo/clipart).
- **In-app GitHub Releases firmware updater:** go to **Settings → Board & Firmware** to check `AdrianEdelen/oui-spy-lite`, download & verify (SHA-256 + ESP32-S3 `ouispyblue` header check), cache offline, and flash over BLE or USB — with bundled fallback and local file/URL support.
- **Private repo support:** if the repo is private, add a read-only GitHub fine-grained PAT (`Contents: Read`) under **Settings → Advanced → GitHub Firmware Repo**. It is stored in encrypted device storage and sent strictly to `api.github.com` (never forwarded across redirects).
- **Synced board state & alerts:** real hardware buzzer/LED/scan-duty sync, 7 category switches with **Test** buttons, 60 bundled WAV tones, 1-tap mute buttons on alert rows, live alert banner inside the shell, and **Map → Rides** WiGLE CSV / KML export.

---

## Install & Update (Android)

1. Download **`OUI-SPY-Lite-arm64.apk`** (recommended for Pixel 7 Pro and modern Android phones) from [GitHub Releases](../../releases) and install it (package `com.ouispy.lite` sits cleanly alongside the original app).
2. Open **OUI-SPY Lite**, grant Bluetooth, Location, and Notification permissions, and connect in **Settings → Connection** (default BLE PIN: `123456`).
3. Go to **Settings → Board & Firmware** to flash the bundled firmware or pull the latest release straight from GitHub over BLE or USB.
4. Reconnect, tune buzzer volume and category mutes in **Settings → Buzzer & Alert Sounds**, and use **Track → Start Tracking** + **Map → Rides** to log and export rides.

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
python3 tools/sync_firmware.py --tag v0.1.0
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
Push any `v*` tag (e.g. `git tag v0.1.0 && git push origin v0.1.0`) or manually run the **Release** workflow in GitHub Actions. It compiles and tests the firmware, bundles the fresh binary into the app, runs `flutter analyze` + `flutter test`, builds split (`arm64`, `armv7`) and universal APKs + `SHA256SUMS.txt`, and publishes all assets directly to GitHub Releases.

To sign CI APKs consistently so future releases upgrade in place without uninstalling, add these optional repository secrets:
- `ANDROID_KEYSTORE_B64` (base64-encoded `.jks`/`.p12` keystore)
- `ANDROID_KEYSTORE_PASSWORD`
- `ANDROID_KEY_ALIAS`
- `ANDROID_KEY_PASSWORD`

Without those secrets, CI falls back to debug signing.
