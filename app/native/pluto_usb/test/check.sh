#!/bin/bash
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/Frameworks" "$tmp/bin"
if [ "$(uname)" = Darwin ]; then
  lib="$tmp/Frameworks/libusb-1.0.dylib"
else
  export LD_LIBRARY_PATH="$tmp/Frameworks"
  lib="$tmp/Frameworks/libusb-1.0.so.0"
fi
c++ -std=c++17 -I../../../../firmware/oui-spy-recon-blue/test/host -shared -fPIC usb_fixture.cpp -o "$lib"
cc -Wall -Wextra check.c -o "$tmp/bin/check" -ldl -lm
"$tmp/bin/check"

cc -Wall -Wextra bench_test.c -o "$tmp/bin/bench" -ldl -lm
"$tmp/bin/bench"
cc -Wall -Wextra fm_test.c -o "$tmp/bin/fm" -lm
"$tmp/bin/fm"
