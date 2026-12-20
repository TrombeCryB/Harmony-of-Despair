#!/usr/bin/env python3
"""Writes launcher icon mipmaps from one square PNG into an Android res directory.

Full-bleed variant of make-icons.py: the artwork is centre-cropped to a square and
scaled to fill the whole 108dp adaptive-icon layer, so launchers that mask icons into
circles or squircles cut the artwork edge-to-edge instead of leaving a padded border.

Usage: make-icons-fullbleed.py <source.png> <res-dir> [focus]
  focus: centre (default) | top | bottom - which square band of a portrait image is used.
"""
import os
import sys

from PIL import Image

DENSITIES = {"mdpi": 1.0, "hdpi": 1.5, "xhdpi": 2.0, "xxhdpi": 3.0, "xxxhdpi": 4.0}


def centre_square(art, focus):
    width, height = art.size
    side = min(width, height)
    if width == height:
        return art
    if height > width:
        if focus == "top":
            box = (0, 0, side, side)
        elif focus == "bottom":
            box = (0, height - side, width, height)
        else:
            top = (height - side) // 2
            box = (0, top, width, top + side)
    else:
        left = (width - side) // 2
        box = (left, 0, left + side, height)
    return art.crop(box)


def main(source, res, focus="centre"):
    art = Image.open(source).convert("RGBA")
    square = centre_square(art, focus)
    for name, scale in DENSITIES.items():
        folder = os.path.join(res, "mipmap-" + name)
        os.makedirs(folder, exist_ok=True)
        legacy = round(48 * scale)
        square.resize((legacy, legacy), Image.Resampling.LANCZOS).save(os.path.join(folder, "ic_launcher.png"))
        layer = round(108 * scale)
        square.resize((layer, layer), Image.Resampling.LANCZOS).save(
            os.path.join(folder, "ic_launcher_foreground.png"))
    adaptive = os.path.join(res, "mipmap-anydpi-v26")
    os.makedirs(adaptive, exist_ok=True)
    with open(os.path.join(adaptive, "ic_launcher.xml"), "w") as out:
        out.write('<?xml version="1.0" encoding="utf-8"?>\n'
                  '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
                  '    <background android:drawable="@android:color/black" />\n'
                  '    <foreground android:drawable="@mipmap/ic_launcher_foreground" />\n'
                  '</adaptive-icon>\n')


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else "centre")
