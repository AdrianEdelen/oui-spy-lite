#!/usr/bin/env bash
# test/host/back_walk/build.sh <out dir>: the walk (walk.cpp) built against the firmware's own screens, for
# run_tests.sh's back_walk_test, and with the same objects the MIDI units' pages with fingers on them
# (midi_screen.cpp), for its midi_screen_test, FORMAT CARD (card_screen.cpp, card_screen_test) and CAR MODE with the
# app stick (car_screen.cpp, car_screen_test); the programs are <out dir>/walk, <out dir>/midi_screen, <out dir>/card_screen and
# <out dir>/car_screen (relative paths: from the firmware's folder).
#
# Every screen file of lib/recon_shell/src is built as it is: each .cpp that draws with the UI kit (it
# includes ui_kit.h, ui_menu.h, ui_pages.h, ui_bar.h or ui_theme.h), a new one too, but those that drive the
# hardware or a link (NOT_SCREENS); shell.cpp's app switch, shell_back and shell_lights_twice are cut from
# it (nav_cut.sh). The pure helpers the screens read are built too (HELPERS), and the lights' switch
# (neo_led.cpp, lib/oui_mesh/src/rb_led.cpp). Whatever else the screens call answers zero (autostubs.py),
# or as fake_*.cpp says; the headers the host has not got are in inc/.
set -u
cd "$(dirname "$0")/../../.."
OUT=${1:?usage: build.sh <out dir>}
W=test/host/back_walk
L=lib/recon_shell/src
CXX=${CXX:-c++}
CC=${CC:-cc}
NOT_SCREENS=" shell.cpp feedback.cpp map_tiles.cpp sdr_link.cpp app_stick.cpp "   # cut; the lights and motor; the card's tiles; the C5's SDR (fake_radio.cpp)
HELPERS="ui_zoom.cpp fox_sweep.cpp thermal_opts.cpp temp_unit.cpp tracker_core.c drone_pick_core.c fd_pins_core.c map_text_core.c sdr_bands.c mic_dsp.c torch_core.c neo_led.cpp radar_array_core.c array_tracker_core.c"
command -v python3 >/dev/null || { echo "back_walk: python3 is needed (autostubs.py)" >&2; exit 1; }
rm -rf "$OUT"
mkdir -p "$OUT/obj"

# a local an autostub never fills reads as zero, not as what the stack held
ZERO=-ftrivial-auto-var-init=zero
echo 'int main(void) { return 0; }' >"$OUT/zero_probe.c"
$CC $ZERO -c "$OUT/zero_probe.c" -o "$OUT/zero_probe.o" 2>/dev/null || ZERO=
INC="-I $W -I $W/inc -I $L -I lib/oui_mesh/src -I lib/recon_link/src -I lib/blue_modes/src"
DEFS="-DBOARD_OUISPY_RECON -DRB_ALL_MODES -DSHELL_BOOT_APP=-1 -DRB_APP_STICK=1"   # (the last: SETTINGS > CAR APP, not in every build)
CXXFLAGS="-std=gnu++17 -O1 -g -w $ZERO $DEFS"
CFLAGS="-std=gnu11 -O1 -g -w $ZERO $DEFS"

bash $W/nav_cut.sh $L/shell.cpp "$OUT/nav_cut.cpp" || exit 1
srcs=()
for f in $L/*.cpp; do
    case "$NOT_SCREENS" in *" $(basename "$f") "*) continue ;; esac
    grep -qE '#include "(ui_kit|ui_menu|ui_pages|ui_bar|ui_theme)\.h"' "$f" && srcs+=("$f")
done
for h in $HELPERS; do srcs+=("$L/$h"); done
srcs+=(lib/oui_mesh/src/rb_led.cpp "$OUT/nav_cut.cpp" $W/host_shell.cpp $W/walk.cpp $W/world.cpp $W/fake_*.cpp)

export CXX CC CXXFLAGS CFLAGS INC OUT
printf '%s\n' "${srcs[@]}" | xargs -P "$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)" -I{} sh -c '
    src=$1
    o="$OUT/obj/$(printf %s "$src" | tr / _).o"
    case "$src" in
    *.c) $CC $CFLAGS $INC -c "$src" -o "$o" ;;
    *) $CXX $CXXFLAGS $INC -c "$src" -o "$o" ;;
    esac || { echo "back_walk: $src did not build" >&2; exit 255; }' sh {} || exit 1

objs=("$OUT"/obj/*.o)
# what nothing built defines: the probe link's undefined symbols, each made to answer zero
$CXX "${objs[@]}" -o "$OUT/probe" 2>"$OUT/probe_link.txt"
python3 $W/autostubs.py "$OUT/autostubs.s" "$OUT/probe_link.txt" $L lib/oui_mesh/src lib/recon_link/src \
    lib/blue_modes/src $W -- "${objs[@]}" >"$OUT/autostubs.txt" || exit 1
$CC -c "$OUT/autostubs.s" -o "$OUT/autostubs.o" || exit 1
$CXX "${objs[@]}" "$OUT/autostubs.o" -o "$OUT/walk" || exit 1
rest=()
for o in "${objs[@]}"; do [ "$(basename "$o")" = "$(printf %s $W/walk.cpp | tr / _).o" ] || rest+=("$o"); done
$CXX $CXXFLAGS $INC -c $W/midi_screen.cpp -o "$OUT/midi_screen.o" || exit 1
$CXX "${rest[@]}" "$OUT/midi_screen.o" "$OUT/autostubs.o" -o "$OUT/midi_screen" || exit 1
$CXX $CXXFLAGS $INC -c $W/card_screen.cpp -o "$OUT/card_screen.o" || exit 1
$CXX "${rest[@]}" "$OUT/card_screen.o" "$OUT/autostubs.o" -o "$OUT/card_screen" || exit 1
$CXX $CXXFLAGS $INC -c $W/car_screen.cpp -o "$OUT/car_screen.o" || exit 1
$CXX "${rest[@]}" "$OUT/car_screen.o" "$OUT/autostubs.o" -o "$OUT/car_screen" || exit 1
echo "back_walk: built $OUT/walk, $OUT/midi_screen, $OUT/card_screen and $OUT/car_screen ($(tail -1 "$OUT/autostubs.txt"))"
