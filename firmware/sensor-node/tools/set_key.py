#!/usr/bin/env python3
"""Give a mesh sensor node (or any OUI SPY node on USB) the fleet key, from the key file.

    python3 set_key.py /dev/cu.usbmodemXXXX [~/.config/ouispy/fleet_key]

The key goes from the file to the node's console (`meshkey <key>`) and is never printed: the
script shows only the node's answer ("OK fleet key set ..."). The node keeps the key in NVS at
once and seals its frames with it from then on (no restart).

The port is opened once, its lines left as the computer sets them and never toggled: on an
ESP32-C6 or C5 (USB Serial/JTAG) a toggle resets the chip, and after a flash over USB it then
waits in its bootloader until it is unplugged and plugged back in. Opening the port may still
restart the node, so the script waits for it to speak (its TLM, every 5 s) before sending.
"""
import os
import sys
import time

try:
    import serial
except ImportError:
    sys.exit("pyserial is needed: python3 -m pip install pyserial")


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__.strip())
        return 2
    port = sys.argv[1]
    path = os.path.expanduser(sys.argv[2] if len(sys.argv) > 2 else "~/.config/ouispy/fleet_key")
    with open(path, encoding="utf-8") as f:
        key = f.read().strip()
    if not (8 <= len(key) <= 63) or " " in key:
        sys.exit("the key file does not hold a fleet key (8-63 characters, no spaces)")
    s = serial.Serial(port, 115200, timeout=0.2)
    try:
        # up first: a line from it (TLM comes every 5 s once a computer reads its port)
        end = time.time() + 15
        up = False
        while time.time() < end and not up:
            line = s.readline().decode(errors="replace").strip()
            up = line.startswith(("TLM ", "[SENSOR]", "SENSE ", "RST ", "[MESH]"))
        if not up:
            print("the node said nothing in 15 s: is it the right port, and its firmware running?")
            return 1
        s.write(("meshkey " + key + "\n").encode())
        end = time.time() + 4
        while time.time() < end:
            line = s.readline().decode(errors="replace").strip()
            if line.startswith("OK fleet key") or line.startswith("ERR key"):
                print(line)
                return 0 if line.startswith("OK") else 1
        print("no answer to meshkey from the node")
        return 1
    finally:
        s.close()


if __name__ == "__main__":
    sys.exit(main())
