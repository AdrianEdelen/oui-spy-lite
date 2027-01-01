#!/usr/bin/env bash
set -euo pipefail

SDK_ROOT="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-/usr/local/lib/android/sdk}}"
NDK_DIR="$SDK_ROOT/ndk"
CMAKE_DIR="$SDK_ROOT/cmake"

CHOSEN_NDK=""
if [ -d "$NDK_DIR" ]; then
  CHOSEN_NDK="$(find "$NDK_DIR" -mindepth 1 -maxdepth 1 -type d -exec basename {} \; \
    | grep -E '^(28|29)\.' | sort -V | tail -n 1 || true)"
  if [ -z "$CHOSEN_NDK" ]; then
    CHOSEN_NDK="$(find "$NDK_DIR" -mindepth 1 -maxdepth 1 -type d -exec basename {} \; \
      | grep -E '^[3-9][0-9]*\.' | sort -V | tail -n 1 || true)"
  fi
fi

if [ -n "$CHOSEN_NDK" ] && [ -f "$NDK_DIR/$CHOSEN_NDK/source.properties" ]; then
  if [ -n "${GITHUB_ENV:-}" ]; then
    echo "ANDROID_NDK_VERSION=$CHOSEN_NDK" >> "$GITHUB_ENV"
  fi
  echo "Using preinstalled Android NDK: $CHOSEN_NDK"
else
  CHOSEN_NDK=""
  echo "No suitable preinstalled NDK 28+/29+/30+ found under $NDK_DIR; using Flutter default."
fi

CHOSEN_CMAKE=""
if [ -d "$CMAKE_DIR" ]; then
  CHOSEN_CMAKE="$(find "$CMAKE_DIR" -mindepth 1 -maxdepth 1 -type d -exec basename {} \; \
    | grep -E '^3\.' | sort -V | tail -n 1 || true)"
fi

if [ -n "$CHOSEN_CMAKE" ] && [ -x "$CMAKE_DIR/$CHOSEN_CMAKE/bin/cmake" ]; then
  if [ -n "${GITHUB_ENV:-}" ]; then
    echo "ANDROID_CMAKE_VERSION=$CHOSEN_CMAKE" >> "$GITHUB_ENV"
  fi
  echo "Using preinstalled Android CMake: $CHOSEN_CMAKE"
else
  CHOSEN_CMAKE=""
  echo "No suitable preinstalled CMake 3.x found under $CMAKE_DIR; using AGP default."
fi

if [ -z "$CHOSEN_NDK" ] || [ -z "$CHOSEN_CMAKE" ] || [ ! -f "$SDK_ROOT/licenses/android-sdk-license" ]; then
  yes | "$SDK_ROOT/cmdline-tools/latest/bin/sdkmanager" --licenses >/dev/null 2>&1 || true
fi
