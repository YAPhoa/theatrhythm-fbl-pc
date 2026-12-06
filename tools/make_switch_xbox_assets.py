#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Derive the Switch-layout button icons and Live Info pad from the Xbox art.

    python tools/make_switch_xbox_assets.py

A Switch pad has the Xbox letters in other places: B at the bottom (the game's Cross), A on the
right (Circle), Y on the left (Square) and X on top (Triangle). This swaps A<->B and X<->Y in the
checked-in Xbox art and writes:
  - assets/button_icons/switch.png and switch.bc7 (tools/encode_button_icons.py), from xbox.png:
    the Symbol sprites trade places (Symbol1 B, Symbol2 A, Symbol3 X, Symbol4 Y on the Xbox sheet);
  - assets/controller_pad/switch.png and switch.bc7 (tools/encode_controller_pad.py), from xbox.png:
    the four face buttons' caps of both pads trade places, blended in at their rims.
Needs Pillow, numpy and etcpak. Adapted from limen123's theatrhythm-fbl-pc-tffscores-integration fork.
"""
import json
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image

PORT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(PORT / 'tools'))
import encode_controller_pad  # noqa: E402

ICON_PAIRS = [('BK_Symbol1', 'BK_Symbol2'), ('BK_Symbol3', 'BK_Symbol4'),
              ('WT_Symbol1', 'WT_Symbol2'), ('WT_Symbol3', 'WT_Symbol4')]
# Centres of the face button caps in assets/controller_pad/xbox.png (top row first), with the radius
# inside which a cap is moved whole and the one where the blend into the pad ends.
LARGE = {'Y': (372.89, 321.82), 'B': (403.28, 348.90), 'X': (340.72, 352.77), 'A': (371.27, 380.03)}
SMALL = {'Y': (167.11, 140.03), 'B': (180.62, 151.99), 'X': (152.92, 153.80), 'A': (166.44, 165.65)}
LARGE_RADII, SMALL_RADII = (17.8, 19.2), (7.6, 8.8)


def make_button_icons():
    folder = PORT / 'assets' / 'button_icons'
    rects = {r['name']: r for r in json.loads((folder / 'sprite_rects.json').read_text())}
    im = Image.open(folder / 'xbox.png').convert('RGBA')
    out = im.copy()
    for a_name, b_name in ICON_PAIRS:
        a, b = rects[a_name], rects[b_name]
        if (a['w'], a['h']) != (b['w'], b['h']):
            raise SystemExit(f'{a_name} and {b_name} differ in size')
        crop_a = im.crop((a['x'], a['y'], a['x'] + a['w'], a['y'] + a['h']))
        crop_b = im.crop((b['x'], b['y'], b['x'] + b['w'], b['y'] + b['h']))
        out.paste(crop_b, (a['x'], a['y']))
        out.paste(crop_a, (b['x'], b['y']))
    switch_png = folder / 'switch.png'
    out.save(switch_png)
    subprocess.run([sys.executable, str(PORT / 'tools' / 'encode_button_icons.py'), str(switch_png)], check=True)


def sample_bilinear(arr, xs, ys):
    h, w, _ = arr.shape
    x0 = np.floor(xs).astype(int)
    y0 = np.floor(ys).astype(int)
    fx = (xs - x0)[..., None]
    fy = (ys - y0)[..., None]
    x1 = np.clip(x0 + 1, 0, w - 1)
    y1 = np.clip(y0 + 1, 0, h - 1)
    x0 = np.clip(x0, 0, w - 1)
    y0 = np.clip(y0, 0, h - 1)
    top = arr[y0, x0] * (1.0 - fx) + arr[y0, x1] * fx
    bottom = arr[y1, x0] * (1.0 - fx) + arr[y1, x1] * fx
    return top * (1.0 - fy) + bottom * fy


def swap_caps(src, dst, c1, c2, radii):
    """The cap around c1 and the one around c2 trade places in dst (read from src)."""
    r_inner, r_outer = radii
    h, w, _ = src.shape
    for (dcx, dcy), (scx, scy) in ((c1, c2), (c2, c1)):
        x0 = max(0, int(np.floor(dcx - r_outer - 1)))
        x1 = min(w, int(np.ceil(dcx + r_outer + 2)))
        y0 = max(0, int(np.floor(dcy - r_outer - 1)))
        y1 = min(h, int(np.ceil(dcy + r_outer + 2)))
        yy, xx = np.mgrid[y0:y1, x0:x1]
        dx = xx.astype(float) - dcx
        dy = yy.astype(float) - dcy
        alpha = np.clip((r_outer - np.sqrt(dx * dx + dy * dy)) / (r_outer - r_inner), 0.0, 1.0)[..., None]
        sampled = sample_bilinear(src, scx + dx, scy + dy)
        dst[y0:y1, x0:x1] = dst[y0:y1, x0:x1] * (1.0 - alpha) + sampled * alpha


def make_controller_pad():
    folder = PORT / 'assets' / 'controller_pad'
    src = np.array(Image.open(folder / 'xbox.png').convert('RGBA'), dtype=np.float64)
    dst = src.copy()
    for caps, radii in ((LARGE, LARGE_RADII), (SMALL, SMALL_RADII)):
        swap_caps(src, dst, caps['Y'], caps['X'], radii)
        swap_caps(src, dst, caps['B'], caps['A'], radii)
    drawing = Image.fromarray(np.clip(np.round(dst), 0, 255).astype(np.uint8), 'RGBA')
    encode_controller_pad.encode(drawing, 'switch')


def main():
    make_button_icons()
    make_controller_pad()
    return 0


if __name__ == '__main__':
    sys.exit(main())
