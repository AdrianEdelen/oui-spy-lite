#!/usr/bin/env bash
set -euo pipefail

TOOLS_DIR="$HOME/.platformio/ci-tools"
BIN_DIR="$TOOLS_DIR/bin"
VENV_DIR="$TOOLS_DIR/venv"
CCACHE_BIN="$BIN_DIR/ccache"
CCACHE_URL="https://github.com/ccache/ccache/releases/download/v4.14.4/ccache-4.14.4-linux-x86_64-musl-static.tar.xz"

mkdir -p "$BIN_DIR"

# 1. Static ccache cached inside ~/.platformio/ci-tools (fallback to apt if download fails).
if [ ! -x "$CCACHE_BIN" ] && ! command -v ccache >/dev/null 2>&1; then
  TMPD="$(mktemp -d)"
  if curl -fsSL --retry 2 --connect-timeout 15 "$CCACHE_URL" -o "$TMPD/ccache.tar.xz" && \
     tar -xJf "$TMPD/ccache.tar.xz" -C "$TMPD"; then
    FOUND="$(find "$TMPD" -type f -name ccache | head -n 1 || true)"
    if [ -n "$FOUND" ]; then
      install -m 0755 "$FOUND" "$CCACHE_BIN"
    fi
  fi
  rm -rf "$TMPD"

  if [ ! -x "$CCACHE_BIN" ] && ! command -v ccache >/dev/null 2>&1; then
    echo "Static ccache download failed; falling back to apt-get."
    sudo apt-get update -qq && sudo apt-get install -y -qq --no-install-recommends ccache
  fi
fi

# 2. PlatformIO venv cached inside ~/.platformio/ci-tools.
if [ ! -x "$VENV_DIR/bin/pio" ] || ! "$VENV_DIR/bin/pio" --version >/dev/null 2>&1; then
  rm -rf "$VENV_DIR"
  python3 -m venv "$VENV_DIR"
  "$VENV_DIR/bin/pip" install -q platformio
fi

if [ -n "${GITHUB_PATH:-}" ]; then
  echo "$BIN_DIR" >> "$GITHUB_PATH"
  echo "$VENV_DIR/bin" >> "$GITHUB_PATH"
fi
export PATH="$BIN_DIR:$VENV_DIR/bin:$PATH"

pio --version
ccache --version | head -n 1
