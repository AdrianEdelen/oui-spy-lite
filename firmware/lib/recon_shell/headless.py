# The OUI-SPY build (ouispy/platformio.ini, BOARD_OUISPY_XIAO): the bare XIAO ESP32-S3 has no
# screen, no touch, no buttons of the Recon's, no C5, no SD card, no IMU, no mic and no
# vibration motor, so this library builds only its services there: the modes' console verbs
# and file transfers (mode_ctl, and cap_del: capdel *), the all-radio capture (rb_capture), the crash record
# (rb_crash), MCP (rb_mcp and its grants, mcp_grants), the FAA records (rid_faa), TALK (talk and
# talk_core: an OUI SPY has no microphone, it talks with an app's), CHAT (chat, chat_core,
# chat_crypto, and its DMs' post-quantum keys: chat_pq, mlkem768), the fox track (fox_track and
# fox_track_core: `fox track`, the hunt's signal where it was heard, the phone's GPS), the probe hunt
# (fox_probe and fox_probe_core: `fox target probe`, from the board's own Wi-Fi sniffer), the sound key's giving
# (skey_link, skey_proto, skey_modem: the fleet key handed to a Recon by the buzzer and the radio), and hl_shell.cpp,
# the shell with no screen that stands in for shell.cpp and the screen's apps. Every other build (the Recon's)
# builds everything, as it always has: this script changes nothing there.
Import("env")


def _defined(name):
    for d in env.get("CPPDEFINES", []):
        if d == name or (isinstance(d, (list, tuple)) and d and d[0] == name):
            return True
    return False


def _flag_on(name, default=False):
    for d in env.get("CPPDEFINES", []):
        if d == name:
            return True
        if isinstance(d, (list, tuple)) and d and d[0] == name:
            if len(d) < 2:
                return True
            return str(d[1]).strip() not in ("0", "", "false", "False")
    return default


if _defined("BOARD_OUISPY_XIAO"):
    prune_services = _flag_on("OUISPY_EXP_PRUNE_SERVICES", _flag_on("OUISPY_EXPERIMENTAL", False))
    src_filter = [
        "-<*>",
        "+<hl_shell.cpp>",
        "+<hl_sniff.cpp>",
        "+<mode_ctl.cpp>",
        "+<rb_crash.cpp>",
    ]
    if not prune_services:
        src_filter += [
            "+<cap_del.c>",
            "+<rb_capture.cpp>",
            "+<rb_mcp.cpp>",
            "+<mcp_grants.c>",
            "+<rid_faa.cpp>",
            "+<talk.cpp>",
            "+<talk_core.c>",
            "+<chat.cpp>",
            "+<chat_core.c>",
            "+<chat_crypto.c>",
            "+<chat_pq.c>",
            "+<mlkem768.c>",
            "+<fox_track.cpp>",
            "+<fox_track_core.c>",
            "+<fox_probe.cpp>",
            "+<fox_probe_core.c>",
            "+<skey_link.cpp>",
            "+<skey_proto.c>",
            "+<skey_modem.c>",
        ]
    # the mesh detect (meshbridge/platformio.ini): the OUI SPY build plus its Meshtastic link
    if _defined("RB_MESH_BRIDGE"):
        src_filter.append("+<md_bridge.cpp>")
    env.Replace(SRC_FILTER=src_filter)
