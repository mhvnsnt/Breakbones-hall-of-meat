#!/usr/bin/env python3
"""Rasterize a static AUI1 movie frame or named state to a PNG."""

import argparse
import subprocess
import sys
from pathlib import Path

from PIL import Image

from aui.image import read
from aui.raster import Rasterizer
from aui.release import LANGUAGES


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("movie")
    parser.add_argument("output", type=Path)
    parser.add_argument("--adapter", type=Path, required=True, help="host amr_ui_source executable")
    parser.add_argument("--language", choices=LANGUAGES, default="INT")
    parser.add_argument("--background", help="optional Pillow color for transparent areas")
    choose = parser.add_mutually_exclusive_group()
    choose.add_argument("--frame", type=int, default=1)
    choose.add_argument("--state")
    args = parser.parse_args()
    try:
        data, pixels = read(args.image)
        name = f"weaponFound_{args.language}" if args.movie == "weaponFound" else args.movie
        rasterizer = Rasterizer(data, pixels, args.adapter.resolve(), args.language)
        image = rasterizer.draw(name, args.frame, args.state)
        if args.background:
            bg = Image.new("RGBA", image.size, args.background)
            bg.alpha_composite(image)
            image = bg
        args.output.parent.mkdir(exist_ok=True, parents=True)
        image.save(args.output)
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        print(f"amr_uipreview: {exc}", file=sys.stderr)
        return 1
    print(f"{args.output} ({image.width}x{image.height})")
    if rasterizer.omitted:
        print("Skipped preview items: " + ", ".join(sorted(rasterizer.omitted)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
