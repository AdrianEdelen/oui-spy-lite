# Changelog

All notable modifications in **OUI-SPY Lite** (GPLv3 derivative of `colonelpanichacks/oui-spy-recon` `0.2.359` and `colonelpanichacks/oui-spy-recon-blue`).

## v2027.1.0 (2027-01-01)

### Changed
- **First CalVer Stable baseline (`2027.1.0+20270100`):** Switched versioning from SemVer to single-source CalVer (`vYYYY.M.MICRO`, Android `versionCode = YYYYMM * 100 + MICRO`) aligning Git tags, `app/pubspec.yaml`, Android `versionName`/`versionCode`, and `app/lib/data/updater.dart` 1:1.
- **Preserved Stable behavior:** Retains the solidified `v0.3.0` Stable Android app (`com.ouispy.lite`) and ESP32-S3 firmware (`[env:ouispy]`) behavior with all in-progress experimental features compiled out at build time.
- **Single-branch trunk & Experimental channel:** Standardized development on `main` with zero-cost compile-time flags (`ExpFlags` / `OUISPY_EXP_*`), dual-mode CI gates, and rolling `experimental` pre-releases (`com.ouispy.lite.experimental`, `[env:ouispy_experimental]`).

## v0.3.0 (2027-01-01)

### Changed
- **Clean split between `This Phone` and `OUI-SPY Board` settings:** Separated phone-local alert controls (sound, notifications, volume, vibrate, alarm channel, per-category phone sounds, muted/known/mine, Following sensitivity, offline maps) from board hardware controls (buzzer, alert LED, buzzer volume, per-category board buzzer mutes, presets, custom signatures, firmware, Doctor, and collapsible `Board Advanced` with BLE scan duty, Bluetooth PIN, and raw console). Removed inline duplicate Test buttons, the 4-mode switcher chips, and the duplicate GitHub Firmware Repo tile.
- **Strict offline and call-and-response contract:** Collapsed offline board controls to a single status row instead of dimmed interactive chips; never guesses `?? true` / `?? 45` before `TLM`/`RST`/`det`/`blescan` replies arrive; opens the board picker when toggling Bluetooth ON with no paired board; routes every board command (`setAudio`, `setBuzzVol`, `setBuzzCat`, `det`, `blescan`, `blepin`, `alias`, `setTracking`) through a unified FIFO wire queue with verb-scoped `ERR` matching, monotonic `Stopwatch` watchdogs, OTA watchdog suppression, and explicit confirmed/failed feedback. Stopped auto-overwriting board NVS `bmask` on connect.
- **Rebuilt reachable secondary views:** Replaced `DeviceDetail` with lean `LiteDeviceView`, replaced `NodeFiltersView` with lean `LiteSignaturesView` (keeping binary `mfadd`/`mfdel`), removed pushed duplicate `AlertsView` route (bell and banner switch to `Track → Alerts`), bound `ConsoleView` strictly to the connected board with Lite verbs and redacted search filtering, simplified `FollowSettings`, hardened `PairingPinSettings`, and removed SD-card / Recon-only UI from `SavedMapsView` and `MapMakerView`.
- **Dead-code & manifest cleanup:** Unwired unused upstream Recon/MCP/Car/FPV/SDR/ATAK/Home Assistant/DroneScout/Auto boot hooks, deleted 12 unreachable leaf files, removed `AircraftLayer`, ADS-B/AIS chips, and dashboard tile proxying from `MapView`, and fell back offline `App.link` to phone-local `LocalMesh.phoneOf(m)` instead of a stopped `Dashboard`.

### Security & Reliability
- Disabled cleartext HTTP (`usesCleartextTraffic="false"`) and stripped unused permissions, exported services, activities, providers, and `<queries>` from `AndroidManifest.xml`.
- Disabled plaintext credential fallback (`Secrets.plainFallback => false`), added Android Keystore recovery on corrupted reads, and rethrew non-empty secret write failures.
- Cleared saved GitHub PAT when changing firmware repos, attached `Authorization` only on hop 0 to `api.github.com`, rejected path traversal in fallback manifests, added 30s stream timeouts, wrote cache metadata atomically, failed closed on missing/invalid cached SHA-256, made PAT input write-only, and rejected URLs in the local `.bin` picker.
- Canonicalized console/reply redaction (`redactConsoleLine`), rejected CR/LF/NUL in outbound commands, made FAA Remote ID lookups opt-in (`false` by default), prevented `BoardDoctor` from counting echoed phone commands or leaking raw GPS coordinates, and queued offline Quick Silence via persisted `pendingBoardSilence` with guarded reconciliation on connect.

### Tests
- Expanded unit and widget regression tests across offline/pre-TLM/stock-FW/Lite-FW states, FIFO queue confirmation, CR/LF & throwing-send resilience, `blepin` quiet/redaction, OTA watchdog suppression, offline Quick Silence reconciliation, day-2 session auto-resume, `BoardDoctor`, `RepoFwService`, `Secrets`, and layout smoke checks for all reachable screens.

## v0.2.1 (2026-12-31)

### Fixes
- **False "Connected" state when offline or disconnected:**
  - Stopped `App.rewire()` from falling back to the unused `Dashboard` singleton when `useDash == false` and no USB/BLE board exists (it now detaches `Board.I`).
  - Added `Backend.connected` (overridden by `LocalMesh.connected => link.open` and `Dashboard.connected => _running && c.up`), changed `Board.attached` to reflect actual transport liveness instead of `_b != null`, subscribed `Board` to `LocalMesh.link.state` so dropped links immediately wipe stale state (`modeId`, `hasLiteFw`, `buzzVol`, `firmware`, `nodeId`, RX state), and called `reset()` on `Board.detach()`.
  - Updated `App.board` to prefer an actually open link, moved `m.changed()` outside `if (!up)` in `LocalMesh.start()`, replaced the hardcoded 1500ms USB probe timer with a `_usbUp` link-state listener, guarded offline setters/`send`/`setTracking`, and switched `TrackView`/`LiteFirmwareView` to `Board.viaLabel`.
  - Added saved-board offline status labels in `TrackView` and **Settings → Connection → Bluetooth**.
- **Strict call-and-response board confirmation:**
  - Added `BoardCmdResult` and `Board.sendAndConfirm()` so every board control (`setAudio`, `setBuzzVol`, `setBuzzCat`, `syncBuzzCatsMask`, `testBoardBeep`, `setBleScanPct`, `switchModeConfirmed`, `setTracking`, and `setQuickSilence`) waits for an explicit `OK` / `ERR` reply from the board before mutating state.
  - Added inline busy spinners and clear confirmed vs failed/timeout toast feedback across Settings, Track, Doctor, and Quick Silence (leaving UI state unchanged or snapping sliders back on failure).
- **Conditional Board Buzzer Volume UI:** Replaced the always-shown disabled slider with a concise one-line status row when offline (`Connect board to adjust`) or on stock firmware (`Install OUI-SPY Lite firmware for more features` with `Install` action), showing the live interactive slider only when connected with Lite firmware. Added `tlm` + `buzzvol` to `Board.probe()` so volume state populates immediately on connect.
- **Live board RX activity & log-tail strip:** Converted `ReconFrame` to show live RX freshness on the top-bar status pill (`Tracking · live`, `Connected · 2s`, `Quiet 15s`) plus a compact 26px monospaced RX tail strip while connected, tappable to open a live-streaming **Live Board Feed** sheet with direct links to **OUI-SPY Doctor** and **Full Console**.
- **Neutral product copy & agent rules:** Replaced conversation-specific labels and documentation phrasing with standalone product terminology (`Sessions`, `Known devices (ignored)`, `Install OUI-SPY Lite firmware for more features`, `recognized third-party devices`, `modern 64-bit Android phones`) and added `AGENTS.md`.

### Tests
- Added and updated end-to-end lifecycle, UI, and call-and-response regression tests (`lite_audit_test.dart` tests 5, 15–19) covering fresh offline startup with real `Shell`/`TrackView`/`LiteSettingsView`/`LiteFirmwareView`/`BoardDoctor`, closed→open stock FW→Lite `TLM`→drop lifecycle, dual-link priority (`App.board`), offline setter guards, and strict timeout/`ERR`/`OK` call-and-response handling.

## v0.2.0 (2026-12-31)

### Firmware (`ouispyblue-lite.bin`)
- Added read-only `diag` and on-demand `tlm` console commands to `rb_mesh.cpp`, emitting `DIAG {...}` JSON with chip revision/cores/MHz/flash MB, running OTA partition and pending-verify state, reset reason, last crash summary, uptime, heap/min/largest block, PSRAM, NVS stats, active mode/wardrive/filters, buzzer volume/mask/audio/LED state, and BLE scan duty/passive mode.
- Added weak hooks `rb_crash_last` and `rb_scan_cap` so diagnostics work cleanly across board configurations without tight coupling.

### Android App (`OUI-SPY Lite`, `com.ouispy.lite`)
- **Quick Silence**: Persisted top-bar toggle that silences all app notifications/sounds and mutes the connected board's hardware piezo buzzer (remembering and restoring its prior buzzer state on unmute and re-applying across app restarts and USB/BLE reconnects). Toggling **Board Buzzer** back ON in Settings exits Quick Silence cleanly; the Track screen displays a clickable red banner while silenced.
- **OUI-SPY Doctor** (`BoardDoctor` + `DoctorView`): In-app read-only 10-check diagnostics (**Settings → Board & Firmware → OUI-SPY Doctor**) verifying link/console, firmware identity, memory/NVS, reset/crash stability, BLE scan duty, detector/filters, live Wi-Fi & BLE RF intake deltas, buzzer/mute-mask sync, and phone GPS — plus explicit user-triggered **Test Pip**, **Cycle All 7 Beeps**, **Blink LED**, and conditional **Sync Mute Mask** actions, and redacted **Copy Report** / raw board log.
- **Known Devices**: Parallel to **This is mine** for recognized third-party devices — mutes alerts and excludes the device from Following-you without labeling it yours. Added side-by-side **Mine / Known** controls in `FollowPanel`, **Known** action in device detail and the Following banner, `Known`/`Mine` tags in lists, and a **Known devices** section inside **Muted, Known & My Devices**.
- **Unified Signals Log**: Renamed **All Logged** → **All Signals** (stat cell **Logged** → **Signals**), merging `Wardrive.devices`, `Model.alerts`, and `Model.targets` by MAC so every alert appears even without a matching `WD` packet. Added an **Alerts** filter chip and colored alert/known/mine tags.
- **Dead Bloat Removed**: Deleted 32 unreachable upstream Recon/fleet Dart files, `header_ink.dart`, 7 large unused `assets/art/` PNGs (1.7 MB → 368 KB), dead header widgets from `main.dart`, and removed unused `emoji_picker_flutter` / `image_picker` dependencies.

### Tooling & CI/CD
- Added standalone USB serial CLI [`tools/ouispy_doctor.py`](tools/ouispy_doctor.py) with ESP32-S3 VID `0x303A` auto-detection, `pyserial` / POSIX `termios` fallback, `--replay`, `--json`, `--out`, `--strict`, explicit `--beep` / `--all-beeps`, and password/PIN redaction, plus [`tools/test_ouispy_doctor.py`](tools/test_ouispy_doctor.py) wired into CI.

## v0.1.1 (2026-12-31)

### Firmware (`ouispyblue-lite.bin`)
- Added real hardware piezo volume (`0–100%`, default `45%`) persisted in NVS with perceptual duty scaling across all buzzer output paths (minimum duty `>= 1` for non-zero volume).
- Added 7 distinct hardware alert melodies (Flock/ALPR, Police/Axon, Smart Glasses/Wearables, Trackers, Drones/Remote ID, Following, Other) and a 7-bit per-category mute mask (`buzzvol`, `buzzcat`, `buzztest`, `buzzalert` commands).
- Exposed `"bvol"`, `"bmask"`, `"bon"`, and `"lon"` in `TLM` JSON so the app mirrors real board state on connect.
- Added live 2.4 GHz Wi-Fi Flock/ALPR and Police detection running alongside `Detector` + wardriving (`wd`), including a `flock` preset and one-time `flock_v1` migration.
- Fixed Wi-Fi detection queue locking (`portENTER_CRITICAL`) with duplicate-MAC coalescing, and kept 2.4 GHz channels 1–11 active in detector mode even when wardriving is off.
- Passed resolved `detMatch` (Service UUID / CID / OUI) to `rb_buzz_classify()` and aligned firmware classification terms with `app/lib/data/det_kinds.dart` (Raven `3100–3500`, Genetec OUIs, Meta `FD5F`/`0D53`/`03C2`/`FE45`, Find My `004C:1219`, Find Hub `FEAA:4`, Axon/i-PRO, and `RID`).
- Fixed `pauseScan()` retries on `RB_BUSY`, moved `alertTick()` above the mesh-off early return (fixing Locate / Beep three times), suppressed RE-3s buzzer spam on bare XIAO boards, added drone Remote ID hardware beeps, and auto-started `detector` on boot.
- Added self-contained host unit test (`firmware/test/host/rb_buzz_lite_test.cpp`) and extended `buzz_stub/Preferences.h`.

### Android App (`OUI-SPY Lite`, `com.ouispy.lite`)
- Streamlined to 3 tabs (**Track / Map / Settings**) with an understated flat dark UI (`3px`/`4px` square corners, Phosphor vector icons, no neon/brackets/topo/clipart) and unified **Start Tracking / Pause Tracking**.
- Added **GitHub Releases firmware puller** (`RepoFwService` + `LiteFirmwareView`) supporting public repos and private repos via an optional read-only token in **Settings → Advanced** (stored encrypted, sent strictly to `api.github.com`, never forwarded across redirects, verified with SHA-256 + `FwImage.parse` before flashing).
- Fixed Lite firmware install flow: replaced the dead lazy-`ListView` scroll on **Stock firmware detected** with direct navigation to the single-board `LiteFirmwareView` (replacing the upstream fleet `FirmwareView`), populated `LocalMesh.selfId` from `RST` on solo USB boards before any `TLM` arrives, auto-probed board status before flashing, surfaced bundled load errors, and added explicit guidance for legacy Unified Blue boards requiring a one-time USB flash.
- Fixed `Board.hasLiteFw` (explicit flag, guarded setters on stock FW), added `OK audio` / `OK blescan` parsing, synced category mutes + queried `blescan` on connect, removed stale local buzzer/LED/scan-duty UI state, fixed exact build-stamp matching, rendered `_AlertBanner` inside `ReconFrame`, and switched `setTracking` to `WdMode.sessions` with detector-mode wait.
- Cleaned all `flutter analyze` errors and warnings (0 errors, 0 warnings), replaced broken upstream test suite with `lite_audit_test.dart` and `repo_firmware_test.dart`, and added split-per-ABI build support + optional env-based release keystore signing.

### Tooling & CI/CD
- Added `tools/sync_firmware.py` to validate ESP32-S3 `ouispyblue` binaries, compute the newest `Mmm dd yyyy hh:mm:ss` build stamp matching `firmware.dart`, and sync `app/assets/firmware/` + `dist/`.
- Added `.github/workflows/ci.yml` (host C++ test, PlatformIO build, `flutter analyze` strict gate, `flutter test`) and `.github/workflows/release.yml` (end-to-end tag build of firmware + split/universal APKs + `SHA256SUMS.txt` published directly to GitHub Releases).
