# Changelog

All notable modifications in **OUI-SPY Lite** (GPLv3 derivative of `colonelpanichacks/oui-spy-recon` `0.2.359` and `colonelpanichacks/oui-spy-recon-blue`).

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
