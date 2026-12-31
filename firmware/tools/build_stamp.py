# Pre-build: one build time for the whole image (lib/oui_mesh/src/rb_build_stamp.h), so the
# version the Recon reports (RST fw, Settings > Device) is this build's, not the time one
# file last happened to recompile. Same form as __DATE__ " " __TIME__. RB_BUILD_UNIX is the
# same moment in seconds since 1970: the fleet key's counter starts above it (mesh_txctr.h).
import os, time
Import("env")
path = os.path.join(env.subst("$PROJECT_DIR"), "..", "lib", "oui_mesh", "src", "rb_build_stamp.h")
now = int(time.time())
stamp = time.strftime("%b %d %Y %H:%M:%S", time.localtime(now))
if stamp[4] == "0":
    stamp = stamp[:4] + " " + stamp[5:]       # "Nov  8 2026", as __DATE__ writes it
with open(path, "w") as f:
    f.write("/* written by tools/build_stamp.py at every build */\n#pragma once\n#define RB_BUILD \"%s\"\n"
            "#define RB_BUILD_UNIX %dUL\n" % (stamp, now))
