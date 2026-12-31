# DOOM's part of a build (unified/platformio.ini, env recon_doom): where its variables go. They are linked
# at addresses of their own, with nothing behind them until DOOM is opened (lib/doom/doom_window.ld). After
# the link their starting values are moved from there, where no image can load them, into doom_data_image in
# the flash, and the finished .bin is looked through for anything left at those addresses: the board would
# not start with it.
import os
import struct
import sys

WINDOW = (0x3D500000, 0x3D800000)
# a game's window: its part of the linked file, where the values go, its last address
GAMES = (("DOOM", ".doom_window.data", "doom_data_image", "_doom_bss_end"),
         ("Quake 2", ".quake_window.data", "quake_data_image", "_quake_bss_end"))
FILLED = 0x444F4F4D


def sections(b):
    """name -> (header offset, type, address, file offset, size) of a 32-bit little-endian ELF."""
    if b[:6] != b"\x7fELF\x01\x01":
        raise SystemExit("doom_build: not a 32-bit ELF")
    shoff, = struct.unpack_from("<I", b, 0x20)
    size, n, strx = struct.unpack_from("<HHH", b, 0x2E)
    names, = struct.unpack_from("<I", b, shoff + strx * size + 0x10)
    out = {}
    for i in range(n):
        at = shoff + i * size
        name, typ, _, addr, off, length = struct.unpack_from("<IIIIII", b, at)
        end = b.index(b"\0", names + name)
        out[b[names + name:end].decode()] = (at, typ, addr, off, length)
    return out


def symbol(b, sec, want):
    """A symbol's (address, size)."""
    _, _, _, off, length = sec[".symtab"]
    stroff = sec[".strtab"][3]
    key = want.encode() + b"\0"
    for at in range(off, off + length, 16):
        name, value, size = struct.unpack_from("<III", b, at)
        if b[stroff + name:stroff + name + len(key)] == key:
            return value, size
    raise SystemExit("doom_build: no %s in the linked file" % want)


def move_data(elf):
    if ".doom_window.data" not in sections(open(elf, "rb").read()):
        raise SystemExit("doom_build: DOOM's variables are not in their window")
    for game in GAMES:
        move_game(elf, *game)


def move_game(elf, game, part, image, last):
    b = bytearray(open(elf, "rb").read())
    sec = sections(b)
    if part not in sec:
        return                          # not in this build
    head, typ, addr, off, length = sec[part]
    if typ == 8:
        return                          # done before
    img, size = symbol(b, sec, image)
    if length > size - 16:
        raise SystemExit("doom_build: %d bytes of %s's variables, room for %d in %s: raise it" % (length, game, size - 16, image))
    for _, t, a, o, n in sec.values():
        if t != 8 and a <= img < a + n:
            at = o + img - a
            break
    else:
        raise SystemExit("doom_build: %s is in no section" % image)
    struct.pack_into("<II", b, at, FILLED, length)
    b[at + 16:at + 16 + length] = b[off:off + length]
    struct.pack_into("<I", b, head + 4, 8)          # SHT_NOBITS: nothing of it in the image
    open(elf, "wb").write(b)
    print("%s's variables: %d bytes of starting values to the flash, %d KB mapped in while it is open"
          % (game, length, (symbol(b, sec, last)[0] - addr + 1023) // 1024))


def check_bin(path):
    b = open(path, "rb").read()
    at, n = 24, b[1]
    for _ in range(n):
        addr, size = struct.unpack_from("<II", b, at)
        if addr < WINDOW[1] and addr + size > WINDOW[0]:
            os.remove(path)
            raise SystemExit("doom_build: the image would load %d bytes at 0x%08X: the board would not start" % (size, addr))
        at += 8 + size


if "Import" in globals():
    Import("env")                       # noqa: F821
    top = os.path.abspath(os.path.join(env.subst("$PROJECT_DIR"), ".."))    # noqa: F821
    # before the core's own scripts: the first to name a section has it
    env.Prepend(LINKFLAGS=["-T", os.path.join(top, "lib", "doom", "doom_window.ld")])           # noqa: F821
    if "RB_QUAKE" in str(env.get("BUILD_FLAGS", "")):                                           # noqa: F821
        env.Prepend(LINKFLAGS=["-T", os.path.join(top, "lib", "quake2", "quake_window.ld")])    # noqa: F821
    env.AddPostAction("$BUILD_DIR/${PROGNAME}.elf", lambda target, source, env: move_data(target[0].get_abspath()))     # noqa: F821
    env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", lambda target, source, env: check_bin(target[0].get_abspath()))     # noqa: F821
elif __name__ == "__main__":
    for p in sys.argv[1:]:
        check_bin(p) if p.endswith(".bin") else move_data(p)
