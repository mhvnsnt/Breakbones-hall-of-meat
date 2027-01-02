#!/usr/bin/env python3
"""Sample native controller ticks using the same display lists as GXM."""

import argparse
import json
from pathlib import Path
import subprocess

from PIL import Image

from aui.atlas import decode_page
from aui.image import read
from aui.raster import color_transform, inverse

FORMATS = {1: "BC1", 3: "BC3", 4: "A8"}


def draw(frame, pixels, adapter, pages):
    output = Image.new("RGBA", (960, 544))
    used = {}
    for page, offset, size, w, h, form, x, y, ux, uy, vx, vy, u0, v0, u1, v1, r, g, b, a, alpha in frame["draws"]:
        if page not in pages:
            image = decode_page(FORMATS[form], pixels[offset:offset+size], w, h, adapter)
            if form == 4:
                mask = image
                image = Image.new("RGBA", (w, h), "white")
                image.putalpha(mask)
            pages[page] = image
        used[page] = size
        tile = pages[page].crop((round(u0*w), round(v0*h), round(u1*w), round(v1*h)))
        if min(tile.size) <= 0:
            continue
        if not (r == g == b == a == 255 and alpha == 1):
            tile = color_transform(tile, ((r*256/255, g*256/255, b*256/255,
                                           a*alpha*256/255), (0, 0, 0, 0)))
        transform = inverse((ux/tile.width, uy/tile.width, vx/tile.height, vy/tile.height, x, y))
        if transform:
            output.alpha_composite(tile.transform(output.size, Image.Transform.AFFINE,
                                                   transform, Image.Resampling.BILINEAR))
    return output, sum(used.values())


def witness(binary, image, adapter, output):
    _, pixels = read(image)
    output.mkdir(parents=True, exist_ok=True)
    for asset, script in {
        "weaponFound": """open 1 weaponFound weaponFound 1 1
invoke 1 found 1
tick 7
frame
tick 15
frame
tick 17
key up 27
tick 24
frame
tick 32
frame""",
        "Vents": """open 1 Vents Vents 1 1
tick 7
frame
tick 15
frame
tick 17
key up 13
tick 27
frame
tick 39
frame
key up 13
tick 61
frame
key up 27
tick 69
frame
tick 76
frame""",
        "inGameMenu": """open 1 HUD hud 0 0
open 2 inGameMenu menu 1 1
invoke 2 openMenu
invoke 1 hideHUD
tick 20
frame
key up 27
tick 23
frame""",
        "weapons": """weapon-fixture 1 175 150
open 1 HUD hud 0 0
tick 1
invoke 1 weaponUpgrade
frame
key down 13
tick 40
frame
key down 13
tick 62
frame
tick 80
key up 13
tick 120
frame""",
        "titlePlayerMenu": """open 1 titlePlayerMenu title 1 1
invoke 1 showRoot
tick 30
frame
key up 13
tick 60
frame""",
        "HUD": """open 1 HUD HUD 0 0
tick 1
frame
tick 2
invoke-int 1 changeWeapon 1
frame
tick 3
invoke-int 1 changeWeapon 2
frame
tick 4
invoke-int 1 changeWeapon 3
frame
tick 5
invoke-int 1 changeWeapon 4
frame""",
    }.items():
        result = subprocess.run([binary, image], input=script, text=True, capture_output=True, check=True)
        (output / (asset + ".jsonl")).write_text(result.stdout, encoding="utf-8")
        pages = {}
        for record in map(json.loads, result.stdout.splitlines()):
            if "frame" not in record:
                continue
            frame, used = draw(record, pixels, adapter, pages)
            frame.save(output / f"{asset}-{record['frame']:02}.png")
            print(f"{asset} tick {record['frame']}: {len(record['draws'])} quads, "
                  f"{used} active atlas bytes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--replay", type=Path, required=True)
    parser.add_argument("--adapter", type=Path, required=True)
    args = parser.parse_args()
    witness(args.replay.resolve(), args.image.resolve(), args.adapter.resolve(), args.output)


if __name__ == "__main__":
    main()
