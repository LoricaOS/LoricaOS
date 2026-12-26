#!/usr/bin/env python3
"""Check actual live dock pixels against the theme artwork (requires Pillow).

Pass desktop.ppm from test-desktop.py --glass dark --captures DIR, and
--wallpaper ../lumen/assets/afterglow.png (dawn.png for the light fixture).
Use the idle dock, not one with a hover highlight or an active window.
"""
import argparse
from pathlib import Path
import struct

from PIL import Image

from glass_reference import backdrop, canvas

APPS = Path(__file__).resolve().parents[1] / "rootfs-desktop/apps"
PINS = ("applications", "settings", "filemanager", "terminal",
        "calculator", "editor", "gui-installer")


def check(frame, name, x, y, blur=None):
    # These 144 px tiles reduce to 48 px. Compute the reference independently
    # of Glyph, including the intermediate straight-ARGB cache quantization.
    icon = Image.open(APPS / name / "icon.png")
    if icon.mode != "RGBA" or icon.size != (144, 144):
        raise ValueError(f"{name}: expected a 144×144 RGBA tile, not a flattened icon")
    background = frame.getpixel((x, y))
    src = icon.load()
    partial = 0
    for j in range(48):
        for i in range(48):
            block = [src[i*3+u, j*3+v] for v in range(3) for u in range(3)]
            weight = sum(p[3] for p in block)
            alpha = (weight+4)//9
            expected = background
            rgb = (0, 0, 0)
            if alpha:
                partial += alpha < 255
                rgb = [(sum(p[c]*p[3] for p in block) + weight//2)//weight for c in range(3)]
                expected = tuple((fg*alpha + bg*(255-alpha))//255
                                 for fg, bg in zip(rgb, background))
            if blur and alpha != 255:
                expected = canvas(background[0] > 128, blur(x+i, y+j), rgb, alpha)
            actual = frame.getpixel((x+i, y+j))
            if actual != expected:
                raise ValueError(f"{name} at ({i}, {j}): {actual} instead of {expected}")
    if not partial:
        raise ValueError(f"{name}: no partial coverage at dock size")
    return partial


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--wallpaper", type=Path,
                        help="check glass against the matching native-size Lumen print (PNG or raw)")
    parser.add_argument("frames", nargs="+", type=Path)
    args = parser.parse_args()
    for path in args.frames:
        with Image.open(path) as frame:
            x = frame.width//2 - len(PINS)//2*60 - 24
            y = frame.height - 50 - 24
            blur = None
            if args.wallpaper:
                if args.wallpaper.suffix == ".raw":
                    data = args.wallpaper.read_bytes()
                    pixels = Image.frombytes("RGB", struct.unpack_from("<II", data), data[8:], "raw", "BGRX")
                else:
                    with Image.open(args.wallpaper) as src:
                        pixels = src.convert("RGB")
                if pixels.size != frame.size:
                    raise ValueError("glass reference requires a native-size wallpaper")
                blur = backdrop(pixels.tobytes(), frame.width, (x-24, y-16, 456, 80))
            partial = sum(check(frame, name, x+i*60, y, blur) for i, name in enumerate(PINS))
            print(f"{path}: PASS ({len(PINS)} icons, {partial} partially covered pixels)")


if __name__ == "__main__":
    main()
