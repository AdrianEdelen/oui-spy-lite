# OUI-SPY Lite

Streamlined 3-tab Android app and patched ESP32-S3 firmware for the regular 2-PCB **OUI-SPY** (Seeed XIAO ESP32-S3 with piezo buzzer).

> **Upstream attribution & license:** This repository is a modified derivative of `colonelpanichacks/oui-spy-recon` (`0.2.359`) and `colonelpanichacks/oui-spy-recon-blue`, redistributed under the **GNU General Public License v3.0** (see [`LICENSE`](LICENSE)).

---

## Repository Layout

- [`app/`](app/) — Flutter Android app (`com.ouispy.lite`, label **OUI-SPY Lite**), bundling the patched `ouispyblue.bin` firmware for 1-tap BLE/USB OTA updates.
- [`firmware/`](firmware/) — Patched PlatformIO firmware (`ouispyblue` target for Seeed XIAO ESP32-S3).

---

## What Changed

### Firmware (`ouispyblue-lite.bin`)
- **Real piezo buzzer volume (`0–100%`, default `45%`):** persisted in NVS with perceptual duty scaling across every buzzer output path.
- **7 distinct hardware alert melodies:** Flock/ALPR, Police/Axon, Smart Glasses/Wearables, Trackers, Drones (Remote ID), Following, and Other hits — plus per-category hardware mute mask (`buzzvol` / `buzzcat` / `buzztest` / `buzzalert` commands and `"bvol"` / `"bmask"` fields in `TLM`).
- **Simultaneous 2.4 GHz Wi-Fi Flock/ALPR + Police detection:** runs alongside unified `Detector` + wardriving (`wd`), with a `flock` preset and one-time `flock_v1` NVS migration.
- **Bug fixes:**
  - `pauseScan()` retries 4× with backoff on `RB_BUSY` so toggling detection presets sticks reliably.
  - `alertTick()` runs even when mesh is disabled, fixing **Beep three times / Locate / Ident**.
  - Suppressed repetitive RE-3s buzzer spam on bare XIAO boards, added drone Remote ID hardware beeps, and auto-starts `detector` on boot.

### Android App (`OUI-SPY Lite`)
- **3-tab interface (`Track` / `Map` / `Settings`):** Hunt mode and Recon/C5/FPV/SDR/Talk/MCP/Car/Game clutter removed; wardriving and general logging merged into a single **Start Tracking / Pause Tracking** flow.
- **Understated flat UI:** dark flat surfaces with crisp `3px`/`4px` square corners, Phosphor vector icons, normal-case sans labels, no tactical brackets, no neon/topographic backgrounds, and no cartoon clipart.
- **Audio & muting:** board buzzer volume slider (`0–100%`), phone volume (`20–100%`), 7 per-category switches with **Test** buttons, 60 bundled WAV notification tones, 1-tap mute buttons on alert rows, and a **Muted & My Devices** sheet.
- **Map & exports:** vector icon pins, trimmed toolbar, and a **Rides** sheet for 1-tap **WiGLE CSV** and **KML** export.
- **1-tap OTA firmware updater:** bundles only `ouispyblue.bin` (with matching `manifest.json`) to update your board over BLE or USB without needing a PC flasher.

---

## Quick Install & OTA Firmware Update (Android)

1. Download **`OUI-SPY-Lite.apk`** from [GitHub Releases](../../releases) and install it on your Android phone (package `com.ouispy.lite` installs cleanly alongside the original app).
2. Open **OUI-SPY Lite**, grant Bluetooth, Location, and Notification permissions, then go to **Settings → Connection** and pair/connect your OUI-SPY board (default BLE PIN: `123456`).
3. Go to **Settings → Board & Firmware** and run the built-in 1-tap update to flash the bundled patched `ouispyblue.bin` over BLE or USB. (Standalone `ouispyblue-lite.bin` is also attached to the release for USB flashing if needed.)
4. Reconnect, open **Settings → Buzzer & Alert Sounds** to set your preferred buzzer volume and per-category mutes, then use **Track → Start Tracking** to log rides and **Map → Rides** to export WiGLE CSV or KML.

---

## Building From Source

### Firmware
Requires [PlatformIO Core](https://platformio.org/):

```bash
cd firmware/ouispy
pio run
```

The built binary is written to `firmware/ouispy/.pio/build/ouispy/firmware.bin`.

### Android App
Requires Flutter 3.50+ (Dart 3.14+) and Android SDK 36:

```bash
cd app
flutter pub get
flutter test test/lite_audit_test.dart
flutter build apk --release
```

The release APK is written to `app/build/app/outputs/flutter-apk/app-release.apk`.
