# The OUI-SPY build (ouispy/platformio.ini, BOARD_OUISPY_XIAO): the bare XIAO ESP32-S3 has no
# C5, so the C5's firmware updates (c5_ota.cpp) are left out there; hl_shell.cpp answers the
# mesh's calls into them (nothing is ever a C5 image to this board). Every other build (the
# Recon's) builds everything, as it always has: this script changes nothing there.
#
# The mesh sensor node (sensor-node/platformio.ini, BOARD_OUISPY_SENSOR): the mesh's own files and
# nothing of the Recon's node layer (rb_*: its screen, phone link, wardrive, logs). Its main.cpp
# answers the mesh's calls into them.
Import("env")


def _defined(name):
    for d in env.get("CPPDEFINES", []):
        if d == name or (isinstance(d, (list, tuple)) and d and d[0] == name):
            return True
    return False


if _defined("BOARD_OUISPY_XIAO"):
    env.Replace(SRC_FILTER=["+<*>", "-<c5_ota.cpp>"])
elif _defined("BOARD_OUISPY_SENSOR"):
    env.Replace(SRC_FILTER=["-<*>", "+<mesh.cpp>", "+<mesh_ota.cpp>", "+<ride_core.c>", "+<sense_core.c>"])
