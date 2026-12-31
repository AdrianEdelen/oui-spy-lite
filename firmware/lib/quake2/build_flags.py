# PlatformIO drops an -include given in library.json: every file here is built with q2_plat.h first
import os

Import("env")                                                                           # noqa: F821
env.Append(CCFLAGS=["-include", os.path.join(os.getcwd(), "q2_plat.h")])                # noqa: F821
# common.ini's -mfix-esp32-psram-cache-issue is for the first ESP32; here it would only be slower
env.Replace(CCFLAGS=[f for f in env["CCFLAGS"] if f != "-mfix-esp32-psram-cache-issue"])  # noqa: F821
