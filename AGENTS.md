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

## 3. SemVer & Release Gates
- Follow strict SemVer (`PATCH` for fixes, `MINOR` for UI/feature changes, `MAJOR` for breaking changes).
- Before tagging a release: run `flutter analyze --no-pub` (0 errors, 0 warnings), `flutter test --no-pub` (covering real views across offline, pre-TLM, stock FW, Lite FW, timeout/`ERR`/`OK`, and link drop), `python3 tools/test_ouispy_doctor.py`, C++ host test (`firmware/test/host/rb_buzz_lite_test.cpp`), and `aapt2` APK + manifest verification.
- Channel workflow: `main` is stable (`v*` tags, `com.ouispy.lite`); `nightly` is a thin rebased stack of exploratory commits on top of `main` (push-driven rolling prerelease, `com.ouispy.lite.nightly`). Author each exploratory feature as a self-contained commit (or small feature branch); cherry-pick or PR proven features into `main`, drop failed experiments, and rebase `nightly` onto `main` (`git push --force-with-lease`) so `nightly` coalesces back to the exact same commit as `main` when no experiments remain. Keep channel/CI config shared across both branches.
- Keep `AdrianEdelen/oui-spy-lite` private until explicitly approved to make public.
