#!/usr/bin/env bash
set -euo pipefail

MODE="both"
while [ $# -gt 0 ]; do
  case "$1" in
    --mode)
      if [ $# -lt 2 ]; then
        echo "ERROR: --mode requires an argument (stable|experimental|both)" >&2
        exit 2
      fi
      MODE="$2"
      shift 2
      ;;
    --mode=*)
      MODE="${1#--mode=}"
      shift
      ;;
    -h|--help)
      echo "Usage: $0 [--mode stable|experimental|both]"
      exit 0
      ;;
    *)
      echo "ERROR: unknown argument: $1" >&2
      exit 2
      ;;
  esac
done

case "$MODE" in
  stable) MODES=(0) ;;
  experimental) MODES=(1) ;;
  both) MODES=(0 1) ;;
  *)
    echo "ERROR: invalid --mode '$MODE' (expected stable|experimental|both)" >&2
    exit 2
    ;;
esac

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$REPO_ROOT/firmware"

if [ "${OUISPY_NO_CCACHE:-0}" != "1" ] && command -v ccache >/dev/null 2>&1; then
  CXX=(ccache g++)
else
  CXX=(g++)
fi

TMPDIR_ROOT="$(mktemp -d)"
trap 'rm -rf "$TMPDIR_ROOT"' EXIT

PIDS=()
NAMES=()

spawn() {
  local name="$1"
  shift
  "$@" &
  PIDS+=("$!")
  NAMES+=("$name")
}

wait_all() {
  local failed=0
  local i
  for i in "${!PIDS[@]}"; do
    if ! wait "${PIDS[$i]}"; then
      echo "ERROR: step failed: ${NAMES[$i]}" >&2
      failed=1
    fi
  done
  PIDS=()
  NAMES=()
  if [ "$failed" -ne 0 ]; then
    exit 1
  fi
}

# Compile all requested test binaries and object files in parallel.
spawn "fw_codec_test" "${CXX[@]}" -std=gnu++17 -O1 -Wall -Wextra \
  -I lib/oui_mesh/src \
  test/host/fw_codec_test.cpp -o "$TMPDIR_ROOT/fw_codec_test"

for M in "${MODES[@]}"; do
  if [ "$M" = "0" ]; then
    LABEL="stable"
  else
    LABEL="exp"
  fi
  spawn "rb_buzz_lite_test_${LABEL}" "${CXX[@]}" -std=gnu++17 -O1 -Wall -Wextra \
    "-DOUISPY_EXPERIMENTAL=$M" \
    -I test/host/buzz_stub -I lib/oui_mesh/src \
    test/host/rb_buzz_lite_test.cpp -o "$TMPDIR_ROOT/rb_buzz_lite_test_${LABEL}"

  OUT="$TMPDIR_ROOT/mesh_ota_${M}"
  mkdir -p "$OUT"
  OTA_F=(
    -std=gnu++17 -O1 -g -Wall -Wno-unused-function -Wno-format-truncation -Wno-unknown-warning-option
    "-DOUISPY_EXPERIMENTAL=$M"
    -I test/host/ota_stubs -I test/host/stubs -I lib/oui_mesh/src -I lib/recon_link/src
  )
  spawn "mesh_ota_${LABEL}_home.o" "${CXX[@]}" "${OTA_F[@]}" -DMESH_OTA_SIDE=home -c test/host/mesh_ota_test.cpp -o "$OUT/home.o"
  spawn "mesh_ota_${LABEL}_node.o" "${CXX[@]}" "${OTA_F[@]}" -DMESH_OTA_SIDE=node -c test/host/mesh_ota_test.cpp -o "$OUT/node.o"
  spawn "mesh_ota_${LABEL}_node2.o" "${CXX[@]}" "${OTA_F[@]}" -DMESH_OTA_SIDE=node2 -c test/host/mesh_ota_test.cpp -o "$OUT/node2.o"
  spawn "mesh_ota_${LABEL}_main.o" "${CXX[@]}" "${OTA_F[@]}" -c test/host/mesh_ota_test.cpp -o "$OUT/main.o"
done

wait_all

# Link mesh_ota_test binaries in parallel.
for M in "${MODES[@]}"; do
  OUT="$TMPDIR_ROOT/mesh_ota_${M}"
  spawn "link_mesh_ota_${M}" g++ "$OUT/home.o" "$OUT/node.o" "$OUT/node2.o" "$OUT/main.o" -o "$OUT/mesh_ota_test"
done

wait_all

# Run all compiled tests.
for M in "${MODES[@]}"; do
  if [ "$M" = "0" ]; then
    LABEL="stable"
  else
    LABEL="exp"
  fi
  echo "==> rb_buzz_lite_test (${LABEL})"
  "$TMPDIR_ROOT/rb_buzz_lite_test_${LABEL}"
done

echo "==> fw_codec_test"
"$TMPDIR_ROOT/fw_codec_test"

for M in "${MODES[@]}"; do
  if [ "$M" = "0" ]; then
    LABEL="stable"
  else
    LABEL="exp"
  fi
  echo "==> mesh_ota_test (${LABEL})"
  "$TMPDIR_ROOT/mesh_ota_${M}/mesh_ota_test"
done
