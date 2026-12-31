#!/usr/bin/env python3
"""Tile icons for the Recon screen (launcher.cpp) from the board's art:
4-bit alpha masks (0-15), tinted with the tile's accent when drawn (flat).

  fpv.png              the FPV board's silkscreen drone (white on clear;
                       the app's assets/art/fpv.png)        -> icon_fpv.h
  eye-art.png          the eye with the slash (black on white;
                       hardware/xiao147-carrier)              -> icon_eye.h
  mushskull-noant.png  the mushroom skull without its antenna (black on
                       white; make_mushskull.py --no-antenna) -> icon_skull.h,
                       and big for OFFENSIVE's tile -> icon_skull_big.h
  masonjar.png         the capture jar (black on white;
                       hardware/xiao147-carrier/masonjar-silk.png) -> icon_jar.h
  yagi.png             the yagi on the board's back (hardware/xiao147-carrier/
                       yagi-silk.png): drawn after it with four elements (its
                       sixteen do not read at tile size), two crossed in an X
                       corner to corner, meeting in the middle -> icon_yagis.h,
                       and the app's SDR mark, app/assets/art/yagis.png
  bear spider hawk squirrel marmot axe .png
                       the board's animals and axe (*-silk.png, black on
                       white), as solid silhouettes      -> icon_<name>.h
  @prop                a drone's prop, drawn here: three blades a third of a
                       turn apart about the hub, its shaft hole, with a margin
                       so it sits smaller in its tile    -> icon_prop.h (ROTOR MIC)
  @motion              a motion tracker's screen, drawn here: range rings fanned
                       from its foot, three spokes, blips (the user's
                       picture, its text left out)  -> icon_motion.h (PRESENCE)
  @gamepad             a gamepad, drawn here: two grips, a cross and two
                       buttons cut out                   -> icon_gamepad.h (GAMES)
  @car                 the app's car (app/assets/art/marker-car.png), its lines
                       made to read this small        -> icon_car.h (FREEDRIVER),
                       and the app's FREEDRIVER mark, app/assets/art/car.png
  map markers          the quad (drones), the skull (nodes), the squirrel
                       (wardriven devices)                -> icon_m_*.h

    python3 make_icons.py               # writes ../src/icon_*.h
    python3 make_icons.py icon_prop.h   # only the ones named
"""
import os
import sys
from PIL import Image, ImageFilter, ImageOps

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "src")
ONLY = set(sys.argv[1:])   # the outputs to write; none named: all of them


def wanted(out):
    return not ONLY or out in ONLY


def mask(name, white_on_clear):
    im = Image.open(os.path.join(HERE, name))
    if white_on_clear:
        return im.convert("RGBA").split()[3]
    return ImageOps.invert(im.convert("L"))


def despeckle(a, min_px):
    """Drop the ink blobs smaller than min_px (the faint specks)."""
    import numpy as np, cv2
    m = (np.asarray(a) > 127).astype(np.uint8)
    n, lab, st, _ = cv2.connectedComponentsWithStats(m, 8)
    keep = np.zeros(n, bool)
    keep[1:] = st[1:, 4] >= min_px
    return Image.fromarray((keep[lab] * 255).astype(np.uint8))


def hull_outline(a, stroke, keep_top):
    """The body as its convex hull's outline (a stroke stroke px wide), so a
    sketchy, broken side reads whole; the art kept as it is above keep_top
    (a fraction of the height: the jar's lid rings)."""
    import numpy as np, cv2
    m = (np.asarray(a) > 127).astype(np.uint8)
    pts = cv2.findNonZero(m)
    hull = cv2.convexHull(pts)
    out = np.zeros_like(m)
    cv2.polylines(out, [hull], True, 1, stroke)
    ys = pts[:, 0, 1]
    cut = int(ys.min() + keep_top * (ys.max() - ys.min()))
    out[:cut] |= m[:cut]
    return Image.fromarray((out * 255).astype(np.uint8))


def solid(a, close):
    """A solid silhouette: gaps closed, the holes inside filled (the silk's
    texture is noise at tile size; the outline is what reads)."""
    import numpy as np, cv2
    m = (np.asarray(a) > 127).astype(np.uint8)
    k = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (close, close))
    m = cv2.morphologyEx(m, cv2.MORPH_CLOSE, k)
    pad = np.pad(m, 1)
    ff = pad.copy()
    cv2.floodFill(ff, None, (0, 0), 1)
    m = (pad | (1 - ff))[1:-1, 1:-1]
    return Image.fromarray((m * 255).astype(np.uint8))


def pin_art():
    """The MAP tile's pin, drawn here (no board art for it) at the art's scale: a teardrop
    with a round hole, solid like the animals so the MODULES page reads as one set."""
    import math
    import numpy as np, cv2
    s = 800
    m = np.zeros((s, s), np.uint8)
    cx, cy, r = s // 2, 300, 230
    cv2.circle(m, (cx, cy), r, 255, -1)
    # the point: tangents from the tip to the circle, so the drop's sides are straight and smooth
    tip = (cx, 760)
    d = tip[1] - cy
    t = math.acos(r / d)
    p1 = (int(cx - r * math.sin(t)), int(cy + r * math.cos(t)))
    p2 = (int(cx + r * math.sin(t)), int(cy + r * math.cos(t)))
    cv2.fillPoly(m, [np.array([p1, p2, tip], np.int32)], 255)
    cv2.circle(m, (cx, cy), 92, 0, -1)
    return Image.fromarray(m)


def thermo_art():
    """The SENSORS tile's thermometer, drawn here: a tube with its scale, filled to two
    thirds, on a round bulb; solid like the animals."""
    import numpy as np, cv2
    s = 800
    m = np.zeros((s, s), np.uint8)
    cx, top, bot, r = 340, 70, 540, 92        # the tube, its round top and where it meets the bulb
    cv2.rectangle(m, (cx - r, top + r), (cx + r, bot), 255, -1)
    cv2.circle(m, (cx, top + r), r, 255, -1)
    cv2.rectangle(m, (cx - r + 44, top + r), (cx + r - 44, 300), 0, -1)   # the empty part of the tube
    cv2.circle(m, (cx, top + r), r - 44, 0, -1)
    cv2.circle(m, (cx, 640), 150, 255, -1)    # the bulb
    for y in (180, 270, 360, 450):            # the scale, to the right of the tube
        cv2.rectangle(m, (cx + r + 30, y - 16), (cx + r + 130, y + 16), 255, -1)
    return Image.fromarray(m)


def chip_art():
    """The MCP tile's chip, drawn here: a square die with four pins on each side and a
    core in a ring; solid like the animals."""
    import numpy as np, cv2
    s = 800
    m = np.zeros((s, s), np.uint8)
    a, b = 200, 600                           # the die
    cv2.rectangle(m, (a, a), (b, b), 255, -1)
    for k in range(4):                        # the pins, four a side
        p = a + 40 + k * 100
        cv2.rectangle(m, (p, a - 110), (p + 50, a), 255, -1)
        cv2.rectangle(m, (p, b), (p + 50, b + 110), 255, -1)
        cv2.rectangle(m, (a - 110, p), (a, p + 50), 255, -1)
        cv2.rectangle(m, (b, p), (b + 110, p + 50), 255, -1)
    cv2.rectangle(m, (290, 290), (510, 510), 0, -1)     # the ring
    cv2.rectangle(m, (350, 350), (450, 450), 255, -1)   # the core
    return Image.fromarray(m)


def yagi_art(n=6):
    """One yagi, drawn after the board's (yagi.png, the back's silkscreen): a boom with its
    elements, round-ended, and the handle below; n elements from its tip (six, not the art's
    sixteen, so they still read at tile size; SDR's X has four, its middle bare). PIL alone."""
    from PIL import ImageDraw
    w, h = 300, 900
    m = Image.new("L", (w, h), 0)
    d = ImageDraw.Draw(m)
    cx, t = w // 2, 46                        # the boom's middle, its width and the elements' thickness
    r = t // 2
    d.rectangle([cx - r, 30, cx + r, 700], fill=255)
    for k in range(n):                        # the elements, as long as the board's, round at the ends
        y = 70 + k * 100
        d.rectangle([cx - 95, y - r, cx + 95, y + r], fill=255)
        d.ellipse([cx - 95 - r, y - r, cx - 95 + r, y + r], fill=255)
        d.ellipse([cx + 95 - r, y - r, cx + 95 + r, y + r], fill=255)
    d.rectangle([cx - 52, 690, cx + 52, 880], fill=255)          # the handle
    return m


def yagis_art():
    """SDR's tile: two yagis crossed in an X, each corner to corner at 45 degrees and the two
    meeting in the middle (the user: "more at an angle, corner to corner angle and meet in the
    middle"); their tips up and out, their handles down. Each crosses the other at the middle of
    its length, on the bare boom between its elements and its handle (yagi_art(4): four elements
    there, so the crossing stays clean), the booms square to each other; solid like the animals."""
    import math
    from PIL import ImageChops
    a = yagi_art(4)
    w, h = a.size
    top, bot = a.getbbox()[1], a.getbbox()[3]
    px, py = w / 2, (top + bot) / 2            # where the booms cross: the middle of its length
    r = math.hypot(max(px, w - px), max(py - top, bot - py)) + 4
    s = int(2 * r) + 4
    can = Image.new("L", (s, s), 0)
    can.paste(a, (int(s / 2 - px), int(s / 2 - py)))
    left = can.rotate(45, resample=Image.BICUBIC)
    right = can.transpose(Image.FLIP_LEFT_RIGHT).rotate(-45, resample=Image.BICUBIC)
    both = ImageChops.lighter(left, right)
    return both.point(lambda v: 255 if v > 127 else 0)


def prop_art():
    """ROTOR MIC's tile: a drone's three-blade prop seen from above, solid like the animals (the
    user: "rotor mic, tri rotor, smaller"). Each blade's leading edge runs near straight, its
    trailing edge bulges a third of the way out and the tip is round and swept back; the blades a
    third of a turn apart about the hub, which has the shaft's hole, the first pointing up. Drawn
    with PIL alone (no OpenCV) at 1000 px; tile() gives it a margin (pad), so it sits smaller in
    its tile than the art that fills the band."""
    import math
    from PIL import ImageDraw
    s, R, r0 = 1000, 400, 30
    cx = cy = s / 2
    m = Image.new("L", (s, s), 0)
    d = ImageDraw.Draw(m)
    for k in range(3):
        th = math.radians(-90 + 120 * k)
        ax, ay, px, py = math.cos(th), math.sin(th), -math.sin(th), math.cos(th)
        up, dn = [], []
        for i in range(161):
            u = i / 160
            r = r0 + (R - r0) * u
            tip = math.sqrt(max(0.0, 1 - u ** 8))                                  # the round tip
            le = (26 + 38 * math.sin(math.pi * min(1, u / 0.9)) ** 0.9) * tip       # leading edge
            te = (26 + 78 * (u ** 0.65) * (1 - u) ** 0.9 * 1.9) * tip              # trailing edge
            mid = 26 * u ** 2.2                                                     # swept back
            up.append((r, mid - le))
            dn.append((r, mid + te))
        d.polygon([(cx + x * ax + y * px, cy + x * ay + y * py) for x, y in up + dn[::-1]], fill=255)
    d.ellipse([cx - 80, cy - 80, cx + 80, cy + 80], fill=255)                       # the hub
    d.ellipse([cx - 30, cy - 30, cx + 30, cy + 30], fill=0)                         # the shaft's hole
    return m


def motion_art():
    """PRESENCE's tile: a motion tracker's screen, the user's pick for the radars, the mesh's
    motion sensors (their picture): range rings fanned up from its foot, the centre line and two
    at 45 degrees, the thick band near the foot, the base it stands on, and blips out by the far
    ring (someone moving). The screen's text and readouts left out. Drawn with PIL alone, 1000 px
    tall and wide enough for the whole fan, solid like the animals."""
    import math
    from PIL import ImageDraw
    w, h = 1800, 1000
    ox, oy = w / 2, 860                           # its foot: where the tracker is
    span = 72                                     # degrees each side of straight up
    m = Image.new("L", (w, h), 0)
    d = ImageDraw.Draw(m)

    def ring(r0, r1):                             # the fan between radii r0 and r1, solid
        a0, a1 = -90 - span, -90 + span
        d.pieslice([ox - r1, oy - r1, ox + r1, oy + r1], a0, a1, fill=255)
        d.pieslice([ox - r0, oy - r0, ox + r0, oy + r0], a0, a1, fill=0)

    def spoke(deg, r0, r1, w):                    # a line out from the foot, deg from straight up
        t = math.radians(deg)
        d.line([(ox + r0 * math.sin(t), oy - r0 * math.cos(t)), (ox + r1 * math.sin(t), oy - r1 * math.cos(t))], fill=255, width=w)

    ring(770, 820)                                # the far ring
    ring(570, 614)                                # the middle one
    ring(250, 370)                                # the thick band near the foot
    for deg in (-45, 0, 45):
        spoke(deg, 370, 790, 40)
    d.ellipse([ox - 44, oy - 160 - 44, ox + 44, oy - 160 + 44], fill=255)   # the foot's dot, under the centre line
    half = 820 * math.sin(math.radians(span))
    d.rectangle([ox - half, oy + 40, ox + half, oy + 92], fill=255)       # its base
    for deg, rr, br in ((-26, 690, 62), (-15, 706, 54), (21, 700, 64), (31, 676, 48), (-55, 668, 46)):   # the blips
        t = math.radians(deg)
        bx, by = ox + rr * math.sin(t), oy - rr * math.cos(t)
        d.ellipse([bx - br, by - br, bx + br, by + br], fill=255)
    return m


CAR_W = 84     # the car's tile icon fills its tile's icon band side to side (launcher.cpp: 100 less 8 a side)


def gamepad_art():
    """GAMES' tile: a gamepad, drawn here: two grips under a wide body, a cross and two buttons
    cut out of it; solid like the animals. PIL alone."""
    from PIL import ImageDraw
    m = Image.new("L", (1000, 700), 0)
    d = ImageDraw.Draw(m)
    d.rounded_rectangle([110, 120, 890, 470], 170, fill=255)                      # the body
    for k in (-1, 1):                                                            # the grips, out and down
        x = 500 + k * 285
        for i in range(101):
            t = i / 100
            r = 165 - 78 * t
            cx, cy = x + k * 105 * t, 300 + 265 * t
            d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=255)
    d.rounded_rectangle([222, 258, 418, 322], 12, fill=0)                         # the cross
    d.rounded_rectangle([288, 192, 352, 388], 12, fill=0)
    for cx, cy in ((612, 348), (728, 232)):                                      # the buttons
        d.ellipse([cx - 52, cy - 52, cx + 52, cy + 52], fill=0)
    return m


def car_art():
    """FREEDRIVER's tile: the car the app's maps have (marker-car.png, 240 x 65 of ink), the same one
    in the same outline, solid like the animals, with what makes it read as that car at tile size cut
    out of it: the windscreen and the side glass, the arch round each wheel, the rims about their
    hubs, and the side trim, which is one row of the tile's pixels. Drawn with PIL alone, 8 times the
    size of the app's drawing; x, y below are that drawing's."""
    from PIL import ImageDraw
    a = Image.open(os.path.join(HERE, *[".."] * 5, "app", "assets", "art", "marker-car.png")).convert("RGBA").split()[3]
    a = a.crop(a.getbbox()).point(lambda v: 255 if v > 100 else 0)
    w, h = a.size
    f = Image.new("L", (w + 2, h + 2), 0)         # its outline filled: all that the outside does not reach
    f.paste(a, (1, 1))
    ImageDraw.floodfill(f, (0, 0), 128)
    f = f.point(lambda v: 0 if v == 128 else 255).crop((1, 1, w + 1, h + 1))
    k = 8
    m = f.resize((w * k, h * k), Image.LANCZOS).point(lambda v: 255 if v > 127 else 0)
    d = ImageDraw.Draw(m)

    def poly(*pts):
        d.polygon([(x * k, y * k) for x, y in pts], fill=0)

    def disc(cx, cy, r, v):
        d.ellipse([(cx - r) * k, (cy - r) * k, (cx + r) * k, (cy + r) * k], fill=v)

    poly((86, 17.2), (100, 5.7), (104, 5.7), (94, 17.2))                                  # the windscreen
    poly((99, 17.2), (107.5, 5.7), (139, 5.7), (149, 10.5), (151, 12.5), (143, 17.2))     # the side glass
    row = h / round(h * CAR_W / w)                                                        # a row of the tile
    d.rectangle([26 * k, round(9 * row * k), 214 * k - 1, round(10 * row * k) - 1], fill=0)   # the trim
    for cx in (41, 182):                          # the wheels: the arch, the tyre, the rim, its hub
        for r, v in ((22, 0), (18.5, 255), (12, 0), (4, 255)):
            disc(cx, 47.5, r, v)
    d.rectangle([0, 64.5 * k, w * k, h * k], fill=0)                                      # flat on the road
    d.rectangle([204 * k, 44.5 * k, w * k, h * k], fill=0)                                # nothing hangs behind the rear wheel
    return m


def prepare(name, white_on_clear, thicken=0, close=0, speck=0, hull=None, fill=0):
    """The art as a clean silhouette, cropped to its ink."""
    a = pin_art() if name == "@pin" else thermo_art() if name == "@thermo" else chip_art() if name == "@chip" \
        else yagis_art() if name == "@yagis" else prop_art() if name == "@prop" \
        else motion_art() if name == "@motion" else car_art() if name == "@car" else gamepad_art() if name == "@gamepad" else mask(name, white_on_clear)
    if fill:
        a = solid(a, fill)
    if speck:
        a = despeckle(a, speck)
    if hull:
        a = hull_outline(a, *hull)
    a = a.crop(a.getbbox())
    if close:                                   # fill the small gaps (texture), keep the big holes (sockets)
        a = a.filter(ImageFilter.MaxFilter(close)).filter(ImageFilter.MinFilter(close))
    if thicken:
        a = a.filter(ImageFilter.MaxFilter(thicken))
    return a


def write(out, sym, about, name, w, h, v):
    rows = ["    " + ", ".join(str(v[y * w + x]) for x in range(w)) + "," for y in range(h)]
    with open(os.path.join(SRC, out), "w") as f:
        f.write("/* %s (art/%s), %dx%d, 4-bit alpha (0-15). Made by art/make_icons.py. */\n" % (about, name, w, h))
        f.write("#pragma once\n#include <stdint.h>\n")
        f.write("#define ICON_%s_W %d\n#define ICON_%s_H %d\n" % (sym, w, sym, h))
        f.write("static const uint8_t k_icon_%s[ICON_%s_W * ICON_%s_H] = {\n%s\n};\n" % (sym.lower(), sym, sym, "\n".join(rows)))


# Tile icons are stored large, cropped to the ink with no padding: the launcher scales each
# one down (area average, so the edges stay smooth) to fill its tile's icon band top to
# bottom, centred both ways, whatever height the page's titles leave it.
TILE_H, TILE_WMAX = 44, 72


def tile(name, white_on_clear, out, sym, about, pad=0.0, wmax=TILE_WMAX, face=False, **prep):
    """pad: a clear margin round the art, that much of its size each side, so the launcher draws it
    smaller than the art that fills its tile's icon band (ROTOR MIC's prop). wmax: its width at
    most (the car, low and wide, is stored as wide as the band)."""
    if not wanted(out):
        return
    a = prepare(name, white_on_clear, **prep)
    if face:
        # Use the same head framing as the pop-in, then isolate the facial disk.
        a = a.crop((0, 0, a.width, round(a.height * 0.56)))
        a = a.crop(a.getbbox())
        a = a.crop((round(a.width * .18), 0, round(a.width * .86), round(a.height * .53)))
        from PIL import ImageDraw
        # Follow the outer edge of the connected facial disk, retaining both eye highlights.
        disk = a.point(lambda p: 255 if p > 127 else 0)
        ImageDraw.floodfill(disk, (a.width // 2, a.height // 2), 128)
        disk = disk.point(lambda p: 255 if p == 128 else 0)
        disk = ImageOps.expand(disk, 1)
        ImageDraw.floodfill(disk, (0, 0), 128)
        disk = ImageOps.crop(disk, 1).point(lambda p: 0 if p == 128 else 255)
        a = Image.composite(a, Image.new("L", a.size), disk)
        a = a.crop(a.getbbox())
    if pad:
        m = round(max(a.width, a.height) * pad)
        big = Image.new("L", (a.width + 2 * m, a.height + 2 * m), 0)
        big.paste(a, (m, m))
        a = big
    sc = min(wmax / a.width, TILE_H / a.height)
    tw, th = max(1, round(a.width * sc)), max(1, round(a.height * sc))
    sm = a.resize((tw * 4, th * 4), Image.LANCZOS).resize((tw, th), Image.LANCZOS)
    v = [min(15, round(p / 17)) for p in sm.getdata()]
    write(out, sym, about, name.lstrip("@"), tw, th, v)
    for y in range(0, th, 2):
        print("".join(" .:-=+*#%@@@@@@@"[v[y * tw + x]] for x in range(0, tw, 1)))
    print(out, tw, "x", th)


def build(name, white_on_clear, w, h, thicken, out, sym, about, close=0, speck=0, hull=None, fill=0):
    if not wanted(out):
        return
    a = prepare(name, white_on_clear, thicken, close, speck, hull, fill)
    sc = min(w / a.width, h / a.height)
    tw, th = max(1, round(a.width * sc)), max(1, round(a.height * sc))
    sm = a.resize((tw * 4, th * 4), Image.LANCZOS).resize((tw, th), Image.LANCZOS)
    can = Image.new("L", (w, h), 0)
    can.paste(sm, ((w - tw) // 2, (h - th) // 2))
    px = list(can.getdata())
    v = [min(15, round(p / 17)) for p in px]
    rows = ["    " + ", ".join(str(v[y * w + x]) for x in range(w)) + "," for y in range(h)]
    with open(os.path.join(SRC, out), "w") as f:
        f.write("/* %s (art/%s), %dx%d, 4-bit alpha (0-15). Made by art/make_icons.py. */\n" % (about, name, w, h))
        f.write("#pragma once\n#include <stdint.h>\n")
        f.write("#define ICON_%s_W %d\n#define ICON_%s_H %d\n" % (sym, w, sym, h))
        f.write("static const uint8_t k_icon_%s[ICON_%s_W * ICON_%s_H] = {\n%s\n};\n" % (sym.lower(), sym, sym, "\n".join(rows)))
    for y in range(h):
        print("".join(" .:-=+*#%@@@@@@@"[v[y * w + x]] for x in range(w)))
    print(out)


# tile icons: large, the launcher fits each to its tile's icon band (TILE_H above)
tile("fpv.png", True, "icon_fpv.h", "FPV", "The FPV board's silkscreen drone: 5.8G FPV", thicken=9)
tile("eye-art.png", False, "icon_eye.h", "EYE", "The board's ASCII-dot eye with the slash: MODULES", thicken=25)
tile("mushskull-noant.png", False, "icon_skull.h", "SKULL", "The mushroom skull, no antenna: MESH", close=41)
tile("masonjar.png", False, "icon_jar.h", "JAR", "The board's mason jar, packets caught: PCAP", thicken=21, speck=1500, hull=(44, 0.24), close=31)
tile("@pin", False, "icon_pin.h", "PIN", "A map pin, solid like the animals: MAP")
tile("@thermo", False, "icon_thermo.h", "THERMO", "A thermometer, solid like the animals: SENSORS")
tile("marker-owl.png", True, "icon_owl.h", "OWL", "The app's owl (app/assets/art/marker-owl.png), face detail: SENSORS", face=True)
tile("@chip", False, "icon_chip.h", "CHIP", "A chip, solid like the animals: MCP")
tile("@yagis", False, "icon_yagis.h", "YAGIS", "Two of the board's yagis crossed in an X, corner to corner, meeting in the middle: SDR")
tile("@prop", False, "icon_prop.h", "PROP", "A drone's three-blade prop, solid like the animals, drawn smaller: ROTOR MIC", pad=0.14)
tile("@gamepad", False, "icon_gamepad.h", "GAMEPAD", "A gamepad, solid like the animals: GAMES")
tile("@motion", False, "icon_motion.h", "MOTION", "A motion tracker's screen, rings, spokes and blips: PRESENCE, the mesh's radars")
tile("@car", False, "icon_car.h", "CAR", "The car on the app's maps, solid like the animals: FREEDRIVER", wmax=CAR_W)
# the board's animals (hardware/xiao147-carrier/*-silk.png), solid silhouettes
tile("bear.png", False, "icon_bear.h", "BEAR", "The board's standing bear: SETTINGS", fill=41)
tile("spider.png", False, "icon_spider.h", "SPIDER", "The board's spider: DETECTOR", thicken=23, fill=15)
tile("hawk.png", False, "icon_hawk.h", "HAWK", "The board's hawk (the eagle): SKY SPY", fill=15)
tile("raccoon.png", False, "icon_raccoon.h", "RACCOON", "The board's raccoon: FOXHUNT", close=17)
tile("squirrel.png", False, "icon_squirrel.h", "SQUIRREL", "The board's squirrel: WARDRIVE", fill=21)
tile("marmot.png", False, "icon_marmot.h", "MARMOT", "The board's groundhog: FLOCK", fill=31)
tile("axe.png", False, "icon_axe.h", "AXE", "The board's axe: AXEOFF", thicken=9, fill=15)


# The app's marks (app/assets/art): white on clear, 256 x 256, the ink's longest side 244, drawn
# where the app draws a module's mark (its tab on the Mac app's rail, the phone's bar, the heads).
APP_ART = os.path.join(HERE, "..", "..", "..", "..", "..", "app", "assets", "art")


def app_mark(name, out, wide=False, **prep):
    """wide: cropped to the ink, 256 px across (the car: in a square it would be drawn very small;
    the app gives it the width, theme.dart artWide)."""
    if not wanted(out):
        return
    a = prepare(name, False, **prep)
    if wide:
        th = round(a.height * 256 / a.width)
        sm = a.resize((256, th), Image.LANCZOS)
        img = Image.new("RGBA", (256, th), (255, 255, 255, 0))
        img.paste(Image.new("RGBA", (256, th), (255, 255, 255, 255)), (0, 0), sm)
        img.save(os.path.join(APP_ART, out), optimize=True)
        print("app/assets/art/" + out, 256, "x", th)
        return
    sc = 244 / max(a.size)
    tw, th = max(1, round(a.width * sc)), max(1, round(a.height * sc))
    sm = a.resize((tw * 4, th * 4), Image.LANCZOS).resize((tw, th), Image.LANCZOS)
    img = Image.new("RGBA", (256, 256), (255, 255, 255, 0))
    img.paste(Image.new("RGBA", (tw, th), (255, 255, 255, 255)), ((256 - tw) // 2, (256 - th) // 2), sm)
    img.save(os.path.join(APP_ART, out))
    print("app/assets/art/" + out, tw, "x", th)


app_mark("@yagis", "yagis.png")    # SDR, as its tile here
app_mark("@car", "car.png", wide=True)    # FREEDRIVER, as its tile here


# map markers, the same art as the app's (app/tool/make_markers.py): drones the FPV board's
# quad, mesh nodes the skull, wardriven devices the squirrel (zoomed in close)
build("fpv.png", True, 15, 15, 7, "icon_m_quad.h", "M_QUAD", "The FPV board's quad, a map marker: drones")
build("mushskull-noant.png", False, 11, 13, 0, "icon_m_skull.h", "M_SKULL", "The mushroom skull, a map marker: mesh nodes", close=41)
build("mushskull-noant.png", False, 50, 60, 0, "icon_skull_big.h", "SKULL_BIG", "The mushroom skull, no antenna, big: OFFENSIVE's tile, which has no title", close=41)
build("squirrel.png", False, 13, 11, 0, "icon_m_squirrel.h", "M_SQUIRREL", "The squirrel, a map marker: wardriven devices", fill=21)


# the owl's head and upper body, as drawn, for its pop-in (the code pad's): the top of the owl, 120 high
if wanted("icon_owl_pop.h"):
    a = prepare("marker-owl.png", True)
    a = a.crop((0, 0, a.width, round(a.height * 0.56)))
    a = a.crop(a.getbbox())
    H = 120
    tw = round(a.width * H / a.height)
    sm = a.resize((tw * 4, H * 4), Image.LANCZOS).resize((tw, H), Image.LANCZOS)
    write("icon_owl_pop.h", "OWL_POP", "The app's owl, its head and upper body: the code pad's pop-in", "marker-owl.png", tw, H,
          [min(15, round(p / 17)) for p in sm.getdata()])
    print("icon_owl_pop.h", tw, "x", H)
