#!/usr/bin/env bash
# test/host/back_walk/nav_cut.sh <shell.cpp> <out.cpp>: shell.cpp's app switch, shell_back and
# shell_lights_twice as the firmware has them, cut from the file (its "launcher" section up to its "shell
# run" one) with its one-line shell_home, and the walk's way in (walk_back, walk_top_twice, walk_go_home,
# walk_active, walk_keypad). It finds them by those lines: one renamed, it says so.
set -eu
SRC="$1"
OUT="$2"
a=$(grep -n '^/\* -* launcher \*/$' "$SRC" | head -1 | cut -d: -f1)
b=$(grep -n '^/\* -* shell run \*/$' "$SRC" | head -1 | cut -d: -f1)
h=$(grep -n '^void shell_home(void) {.*}$' "$SRC" | head -1 | cut -d: -f1)
if [ -z "$a" ] || [ -z "$b" ] || [ "$a" -ge "$b" ]; then
    echo "nav_cut: shell.cpp's \"launcher\" and \"shell run\" section lines are not there" >&2
    exit 1
fi
if [ -z "$h" ]; then
    echo "nav_cut: shell.cpp's one-line shell_home is not there" >&2
    exit 1
fi
{
    echo '// Cut from shell.cpp by test/host/back_walk/nav_cut.sh: the app switch and each button twice.'
    for i in Arduino.h shell.h apps.h launcher.h ui_kit.h ui_pages.h ui_bar.h feedback.h feedback_core.h neo_led.h rb_led.h; do
        echo "#include \"$i\""
    done
    # Single-screen walk. The real secondary display is covered by glass_display_test.
    echo 'static bool s_glassDrawing; static struct { const App *app; } glass; static void glass_switch() {}'
    echo "#line $a \"$SRC\""
    sed -n -e '/^static bool glass_radio_slot(/,/^void shell_glass_boot_frame(/d' -e "${a},$((b - 1))p" "$SRC"
    echo "#line $h \"$SRC\""
    sed -n "${h}p" "$SRC"
    echo '#line 1 "nav_cut"'
    echo 'void walk_back(void) { shell_back(); }'
    echo 'void walk_top_twice(void) { shell_lights_twice(); }'
    echo 'void walk_go_home(void) { shell_go_home(); }'
    echo 'const App *walk_active(void) { return s_active; }'
    echo 'bool walk_keypad(void) { return s_keypad; }'
} >"$OUT"
