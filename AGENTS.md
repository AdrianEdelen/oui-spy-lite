# Agent Guidelines — OUI-SPY Lite

## 1. Generalize User Examples (Never Leak Chat Context)

When the user mentions a personal scenario, hobby, device, or anecdote (e.g., riding a bike while wardriving, a friend's AirTag, a specific phone model), treat it strictly as an **illustrative example** to extrapolate the generalized product intent (portable RF logging, recognized third-party devices, modern 64-bit Android phones).

- Do NOT copy personal anecdotes or chat-specific phrasing into UI text, button labels, subtitles, error messages, comments, READMEs, or changelogs.
- Every user-facing string must read as neutral, standalone product copy for someone with zero context from the conversation.
- Example: instead of `"unlock distinct bike beeps"`, write `"Install OUI-SPY Lite firmware for more features"` (or list the general capability plainly: buzzer volume, custom alert tones, diagnostics).

## 2. Hardware Truthfulness & Call-and-Response

- Never display `Connected` unless an actual transport link is open (`Backend.connected`).
- Dropping or detaching a link must immediately wipe stale board state (`modeId`, `hasLiteFw`, `buzzVol`, `firmware`, `nodeId`, RX timestamps/lines).
- Never flip hardware switches, sliders, scan duty, mode chips, or tracking state optimistically. Wait for the board's explicit `OK` / `ERR` reply, show inline busy state while awaiting confirmation, mutate state only on confirmed `OK`, and show clear positive or negative feedback (reverting or leaving unchanged on timeout/error).
- Never render dead/disabled sliders in Settings when offline or on unsupported firmware — show a concise one-line status or install row instead.

## 3. SemVer & Repository Hygiene

- Follow strict SemVer (`PATCH` for bug/reliability fixes such as `0.2.1`, `MINOR` for new features, `MAJOR` for breaking changes).
- Never modify upstream snapshot directories (`snapshots/`).
- Cover connection lifecycle transitions and board call-and-response behavior with real widget/unit tests (using real views, not stubs) before tagging a release.
