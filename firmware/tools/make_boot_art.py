#!/usr/bin/env python3
"""Boot art for the Recon display (lib/recon_shell/src/boot_art_data.h).

The power-on clip: 320x172 frames that shell_boot_art() (boot_art.cpp) plays at --fps. Each
frame is kept as a baseline JPEG (4:2:0, its own optimized Huffman tables), which lib/clip_jpg
decodes a few frames ahead of its time. With each frame goes a colour for the NeoPixels (k_boot_led),
the hue of the frame's vivid pixels.

  tools/make_boot_art.py <frames dir | frame files...> [--fps 30] [--quality 75]
                         [--light 2.0] [--keep 0.45]
                         [--logo-frames 64-109] [--logo-box 16,40,306,108] [--logo-white 0.7]

The panel shows the clip darker than a monitor does, so each frame is made lighter first, in the clip's
own colours: --light on the light alone (the dark parts up to so many times as light, black stays black),
--keep how far the colours follow it. Not more: channel by channel and with the saturation turned up
(until 2026-12-12) half the picture stood at full and the night sky was pink ("too bright/over saturated";
the defaults are the user's pick of three).
The OUI SPY RECON banner's letters, pale lavender-white, read grey against the bright magenta sky ("the
logo itself isn't bright enough"): in its frames and its box they go --logo-white of the way to white,
RECON's cyan letters to a bright neon cyan, the sky left as it is (a letter's green is near its red, the
sky's a third of it).
The frames are the clip's images (PNG), in name order. From a video:
  ffmpeg -i clip.mp4 frames/f_%04d.png

Every frame is checked against what the decoder takes (baseline, three components with Y 2x2 and
Cb/Cr 1x1, 8-bit quantizer tables, no restart interval; and the S3's ROM decoder, TJpgDec R0.01b, could
still play it: no segment over its 512-byte input buffer, its work area within BOOT_ART_POOL), and
decoded again here to report how close it stays to its source. Needs Pillow and numpy. Run from
oui-spy-recon-blue/.
"""
import argparse
import colorsys
import io
import math
import os
import struct
import sys

import numpy as np
from PIL import Image, ImageChops, ImageStat

W, H = 320, 172            # the panel
SZBUF = 512                # TJpgDec R0.01b JD_SZBUF: every segment it loads must fit
POOL = 4096                # the work area boot_art.cpp gives the decoder

ap = argparse.ArgumentParser(description=__doc__.split('\n')[1])
ap.add_argument('frames', nargs='+', help='a directory of frames, or the frame files in order')
ap.add_argument('--fps', type=int, default=30)
ap.add_argument('--quality', type=int, default=75, help='JPEG quality (default 75)')
ap.add_argument('--light', type=float, default=2.0,
                help='the light y goes to 1-(1-y)^this: the dark parts so many times as light (default 2.0); 1 leaves '
                     'the frames as they are')
ap.add_argument('--keep', type=float, default=0.45,
                help='how far the colours follow the light, 0 .. 1 (default 0.45)')
ap.add_argument('--logo-frames', default='64-109',
                help="the frames (from 1) where the OUI SPY RECON banner shows (default this clip's, 64-109)")
ap.add_argument('--logo-box', default='16,40,306,108', help="x0,y0,x1,y1 round its letters (default this clip's)")
ap.add_argument('--logo-white', type=float, default=0.7,
                help='its letters taken this far to white, 0 leaves them (default 0.7)')
args = ap.parse_args()


def lifted(im):
    if args.light == 1:
        return im
    a = np.asarray(im, dtype=float) / 255
    y = a @ [0.299, 0.587, 0.114]
    to = 1 - (1 - y) ** args.light
    c = a - y[..., None]
    k = np.where(y > 1e-4, to / np.maximum(y, 1e-4), args.light) ** args.keep
    hi, lo = np.maximum(c.max(2), 1e-6), np.maximum(-c.min(2), 1e-6)
    k = np.minimum(k, np.minimum((1 - to) / hi, to / lo))      # nothing over the top, nothing under black
    return Image.fromarray(np.clip((to[..., None] + c * k[..., None]) * 255 + 0.5, 0, 255).astype('uint8'))


def logo_lit(im, n):
    """Frame n (from 1): the banner's letters (green near their red, unlike the magenta sky's)
    taken --logo-white of the way to white, the cyan ones (red well under green: RECON) to a neon
    cyan, eased in and out over three frames as it comes and goes."""
    lo, hi = (int(v) for v in args.logo_frames.split('-'))
    if args.logo_white <= 0 or not lo <= n <= hi:
        return im
    k = args.logo_white * min(1.0, (n - lo + 1) / 3, (hi - n + 1) / 3)
    x0, y0, x1, y1 = (int(v) for v in args.logo_box.split(','))
    px = im.load()
    for y in range(y0, y1):
        for x in range(x0, x1):
            r, g, b = px[x, y]
            w = (min(1.0, max(0.0, (g - 110) / 40)) * min(1.0, max(0.0, (g / (r + 1) - 0.55) / 0.2))
                 * min(1.0, max(0.0, (b - 140) / 30)))
            if w > 0:
                f = k * w
                cy = min(1.0, max(0.0, (0.85 - r / (g + 1)) / 0.25))   # 1: a cyan letter (RECON)
                tr = 255 * (1 - cy) + 90 * cy                           # white, or neon cyan's red
                px[x, y] = (round(r + (tr - r) * f), round(g + (255 - g) * f), round(b + (255 - b) * f))
    return im


paths = args.frames
if len(paths) == 1 and os.path.isdir(paths[0]):
    d = paths[0]
    paths = sorted(os.path.join(d, f) for f in os.listdir(d)
                   if f.lower().endswith(('.png', '.jpg', '.jpeg', '.bmp')))
if not paths:
    sys.exit('make_boot_art: no frames')


def align4(n):
    return (n + 3) & ~3


def pool_need(jpg, name):
    """The decoder's work area for this JPEG, by TJpgDec R0.01b's own allocations (alloc_pool
    rounds each block up to 4 bytes): the input buffer, a dequantizer table per DQT table, the
    bit counts, code words and values of each Huffman table, then at SOS the IDCT/RGB buffer
    and the MCU buffer. Refuses anything that decoder rejects."""
    def bad(why):
        sys.exit(f'make_boot_art: {name}: {why} (the ROM JPEG decoder would refuse it)')
    if jpg[:2] != b'\xff\xd8' or jpg[-2:] != b'\xff\xd9':
        bad('not a whole JPEG')
    need, i, ny = align4(SZBUF), 2, 0
    while True:
        if jpg[i] != 0xFF:
            bad(f'no marker at {i}')
        m = jpg[i + 1]
        ln = struct.unpack('>H', jpg[i + 2:i + 4])[0] - 2
        seg = jpg[i + 4:i + 4 + ln]
        if m in (0xC0, 0xC4, 0xDB, 0xDA) and ln > SZBUF:
            bad(f'segment {m:02X} is {ln} bytes, over {SZBUF}')
        if m == 0xC0:                                   # SOF0, baseline
            h, w = struct.unpack('>HH', seg[1:5])
            if (w, h) != (W, H):
                bad(f'{w}x{h}, not {W}x{H}')
            if seg[5] != 3:
                bad('not three components')
            samp = [seg[7 + 3 * c] for c in range(3)]
            if samp != [0x22, 0x11, 0x11]:
                bad(f'sampling {samp}, not 4:2:0')
            ny = 4
        elif m in (0xC1, 0xC2, 0xC3, 0xC5, 0xC6, 0xC7, 0xC9, 0xCA, 0xCB, 0xCD, 0xCE, 0xCF):
            bad(f'SOF{m - 0xC0}: only baseline (SOF0) decodes')
        elif m == 0xDD:
            bad('a restart interval')
        elif m == 0xDB:                                 # DQT: 65 bytes a table, 8-bit only
            if ln % 65:
                bad('a quantizer table that is not 8-bit')
            for t in range(ln // 65):
                if seg[65 * t] & 0xF0:
                    bad('a 16-bit quantizer table')
                need += 64 * 4
        elif m == 0xC4:                                 # DHT
            p = 0
            while p < ln:
                if seg[p] & 0xEE:
                    bad('a Huffman table id over 1')
                n = sum(seg[p + 1:p + 17])
                need += align4(16) + align4(2 * n) + align4(n)
                p += 17 + n
        elif m == 0xDA:                                 # SOS: then the entropy-coded data
            sel = [seg[2 + 2 * c] for c in range(seg[0])]
            if seg[0] != 3 or sel != [0x00, 0x11, 0x11]:
                bad(f'scan tables {sel}')
            if not ny:
                bad('SOS before SOF0')
            need += align4(max(ny * 64 * 2 + 64, 256)) + align4((ny + 2) * 64)
            return need
        i += 4 + ln


def psnr(a, b):
    err = ImageStat.Stat(ImageChops.difference(a, b)).rms
    mse = sum(e * e for e in err) / 3
    return 99.0 if mse == 0 else 10 * math.log10(255 * 255 / mse)


def hue_of(im):
    """A frame's colour for the NeoPixels, before smoothing: the hue of its vivid pixels as a vector
    (each pixel weighted by saturation x value^2, so the sky and the art count, the black does not),
    their mean saturation, and the weight."""
    x = y = ws = sw = 0.0
    small = im.resize((64, 34), Image.BOX)
    for r, g, b in (small.get_flattened_data() if hasattr(small, 'get_flattened_data') else small.getdata()):
        h, s, v = colorsys.rgb_to_hsv(r / 255, g / 255, b / 255)
        w = s * v * v
        x += w * math.cos(2 * math.pi * h)
        y += w * math.sin(2 * math.pi * h)
        ws += w * s
        sw += w
    return x, y, ws, sw


jpgs, hues, worst_pool, worst_psnr = [], [], 0, 99.0
for n, p in enumerate(paths, 1):
    im = Image.open(p).convert('RGB')
    if im.size != (W, H):
        sys.exit(f'make_boot_art: {p} is {im.size[0]}x{im.size[1]}, the panel is {W}x{H}')
    hues.append(hue_of(im))
    im = logo_lit(lifted(im), n)
    b = io.BytesIO()
    im.save(b, 'JPEG', quality=args.quality, subsampling=2, optimize=True, progressive=False)
    jpg = b.getvalue()
    worst_pool = max(worst_pool, pool_need(jpg, p))
    worst_psnr = min(worst_psnr, psnr(im, Image.open(io.BytesIO(jpg)).convert('RGB')))
    jpgs.append(jpg)
if worst_pool > POOL:
    sys.exit(f'make_boot_art: a frame needs {worst_pool} bytes of decoder work area, over {POOL}')

# The NeoPixels follow the clip: each frame's hue smoothed over LED_SPAN frames either side (so the
# grain does not make them flicker), saturated (an LED's pale colour reads as white), at full value:
# the display scales it to its LED level.
LED_SPAN = 3
leds = []
for i in range(len(hues)):
    near = hues[max(0, i - LED_SPAN):i + LED_SPAN + 1]
    x, y = sum(h[0] for h in near), sum(h[1] for h in near)
    sw = sum(h[3] for h in near)
    sat = max(0.8, min(1.0, sum(h[2] for h in near) / sw)) if sw else 0.0
    hue = (math.atan2(y, x) / (2 * math.pi)) % 1.0
    leds.append(tuple(round(255 * c) for c in colorsys.hsv_to_rgb(hue, sat, 1.0)))

blob = b''.join(jpgs)
at = [0]
for j in jpgs:
    at.append(at[-1] + len(j))
words = blob + b'\0' * (-len(blob) % 4)

out = 'lib/recon_shell/src/boot_art_data.h'
with open(out, 'w') as f:
    f.write('/* Generated by tools/make_boot_art.py: do not edit. */\n#pragma once\n#include <stdint.h>\n\n')
    f.write(f'#define BOOT_ART_W {W}\n#define BOOT_ART_H {H}\n')
    f.write(f'#define BOOT_ART_FPS {args.fps}\n#define BOOT_ART_FRAMES {len(jpgs)}\n')
    f.write(f'#define BOOT_ART_POOL {POOL}   /* the decoder\'s work area; the most a frame needs is {worst_pool} */\n\n')
    f.write('/* frame i is the baseline JPEG k_boot_art_jpg[k_boot_art_at[i] .. k_boot_art_at[i + 1]) */\n')
    f.write('static const uint32_t k_boot_art_at[BOOT_ART_FRAMES + 1] = {\n')
    for i in range(0, len(at), 8):
        f.write(','.join(str(v) for v in at[i:i + 8]) + ',\n')
    f.write('};\n\n/* the JPEGs back to back, four bytes a word (little-endian, as the S3 reads them) */\n')
    f.write(f'static const uint32_t k_boot_art_words[{len(words) // 4}] = {{\n')
    vals = struct.unpack(f'<{len(words) // 4}I', words)
    for i in range(0, len(vals), 8):
        f.write(','.join(f'0x{v:08x}' for v in vals[i:i + 8]) + ',\n')
    f.write('};\n#define k_boot_art_jpg ((const uint8_t *)k_boot_art_words)\n\n')
    f.write('/* the NeoPixels\' colour at each frame, brightest channel 255 (boot_art.cpp scales it to the LED level) */\n')
    f.write('static const uint8_t k_boot_led[BOOT_ART_FRAMES][3] = {\n')
    for i in range(0, len(leds), 8):
        f.write(','.join('{%d,%d,%d}' % c for c in leds[i:i + 8]) + ',\n')
    f.write('};\n')
print(f'{out}: {len(jpgs)} frames {W}x{H} at {args.fps} fps ({len(jpgs) / args.fps:.2f} s), light {args.light} keep {args.keep}, '
      f'quality {args.quality}, '
      f'{len(blob) // 1024} KB (largest frame {max(len(j) for j in jpgs) // 1024} KB), '
      f'decoder work area {worst_pool} of {POOL} bytes, worst frame {worst_psnr:.1f} dB from its source')
print('NeoPixels, every 10th frame: ' + ' '.join('#%02x%02x%02x' % c for c in leds[::10]))
