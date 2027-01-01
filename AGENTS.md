# OUI-SPY Lite — Repo Rules

Cross-project behavior rules live in `~/src/agents/rules/global.md` (single source of truth). This file holds only rules specific to `oui-spy-lite`.

## 1. Hardware Truthfulness & Call-and-Response
- Never display `Connected` unless an actual transport link is open (`Backend.connected`).
- Dropping or detaching a link immediately wipes stale board state (`modeId`, `hasLiteFw`, `buzzVol`, `buzzCatMask`, `buzzerOn`, `ledOn`, `ctl.wdOn`, `firmware`, `nodeId`, RX timestamp/lines).
- Keep board-mirror state strictly nullable (`bool?`, `int?`) until reported by `TLM`/`RST`/`det`/`blescan` — never guess defaults (`?? true`, `?? 45`).
- Route every board write through the single serialized `LocalMesh`/`Board.sendAndConfirm` wire queue: verb-scoped `ERR` handling, `quiet: true` + reply redaction for secrets (`blepin`), control-char rejection (`\r`/`\n`/`\x00`), inline busy state, zero optimistic flips, and explicit feedback on failures or partial/offline outcomes.
- Keep `This Phone` alert preferences separate from `OUI-SPY Board` hardware controls — never overwrite board NVS (`bmask`) automatically on connect.

## 2. Single-Device Scope & Hygiene
- Keep UI focused on one regular 2-PCB OUI-SPY (no Recon/Tab5/multi-node/Car/MCP/FPV/SDR/SD-card controls).
- Offline board controls collapse to concise status/action rows instead of dimmed chip walls or dead sliders.
- Keep UI copy, labels, and docs neutral and standalone (never reference conversation anecdotes or personal hardware).
- Never modify upstream snapshot directories (`snapshots/`).

## 3. CalVer & Release Gates
- Follow CalVer (`vYYYY.M.MICRO`, e.g. `v2027.1.0`, `v2027.1.1`, `v2027.2.0`; no leading zeros on month so Git tags, `pubspec.yaml`, Android `versionName`, and `updater.dart` match 1:1). Stable Android `versionCode` is `YYYYMM * 100 + MICRO` (e.g. `20270100`); Experimental rolling builds use `com.ouispy.lite.experimental` with `YYYY.M.MICRO-exp.<sha>` and monotonic UTC-minute `versionCode`.
- Before tagging a release: verify both Stable and Experimental build modes pass — `flutter analyze --no-pub` (0 errors, 0 warnings), `flutter test --no-pub` with default Stable flags and with `--dart-define=APP_CHANNEL=experimental`, `python3 tools/test_ouispy_doctor.py`, C++ host tests (`firmware/test/host/rb_buzz_lite_test.cpp`, `firmware/test/host/fw_codec_test.cpp`, `firmware/test/host/mesh_ota_test.cpp`) with both `-DOUISPY_EXPERIMENTAL=0` and `-DOUISPY_EXPERIMENTAL=1`, and `aapt2` APK + manifest verification.
- Channel workflow: single-branch trunk development on `main` (no separate long-lived `nightly` or `experimental` branch, no auto-sync bots). Gate speculative or in-progress features behind zero-cost compile-time flags (`ExpFlags` / `isExperimentalBuild` in `app/lib/data/exp_flags.dart`, `OUISPY_EXPERIMENTAL` / `OUISPY_EXP_*` in `firmware/lib/oui_mesh/src/ouispy_exp.h`). Tagged `v*` releases build Stable (`com.ouispy.lite`, `[env:ouispy]`) with experimental code stripped at compile time; pushes to `main` automatically build and publish rolling **Experimental** pre-releases (`com.ouispy.lite.experimental`, `[env:ouispy_experimental]`, `.github/workflows/experimental.yml`). Graduate proven experiments to Stable by removing their flag guard in a small PR; discard failed experiments by deleting the flagged code or reverting the squash commit. Keep rare invasive rewrites in a PR branch until ready.
- Keep `AdrianEdelen/oui-spy-lite` private until explicitly approved to make public.
