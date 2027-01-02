#!/usr/bin/env python3
"""Check an amr_skel Wonderland export and optionally its paired rear views."""

import argparse
import math
from pathlib import Path
import re
import struct
import sys


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_export(folder):
    mesh = (folder / 'alice_hair.vsk').read_bytes()
    # VSK1 uses 16-bit indices. The W1 guide gives 451 paired points and a
    # 118-vertex cap. Both should fit the existing budget in one opaque draw.
    header = struct.unpack_from('<4sHH7I', mesh)
    require(header == (b'VSK1', 1, 112, 1, 4, 1020, 2694, 1, 1, 1),
            f'unexpected Wonderland mesh budget or section count: {header}')
    _, verts, indices, sections, materials, _, strings, _ = struct.unpack_from('<8I', mesh, 60)
    require(struct.unpack_from('<4I', mesh, sections) == (0, 0, 2694, 0),
            'the single section must cover the locks and scalp')
    name, flags = struct.unpack_from('<II', mesh, materials)
    require(flags == 1 and mesh.startswith(b'AliceWHair_DM\0', strings + name),
            'expected a two-sided opaque AliceWHair_DM material')
    triangles = struct.unpack_from('<2694H', mesh, indices)
    require(max(triangles[:2394]) < 902 and min(triangles[2394:]) >= 902 and max(triangles) < 1020,
            'out-of-range or crossed scalp and ribbon indices')

    vertex = struct.Struct('<3f4x2e4B4B')
    chains = 0
    previous = None
    for i in range(0, 902, 2):
        a, b = (vertex.unpack_from(mesh, verts + j * vertex.size) for j in (i, i + 1))
        require(a[3] == 0 and b[3] == 1 and a[4:] == b[4:], f'unpaired edges at {i}')
        require(max(a[5:9]) < 4 and sum(a[9:]) == 255, f'invalid anchor weights at {i}')
        side = tuple(x - y for x, y in zip(a[:3], b[:3]))
        width = math.hypot(*side)
        v = a[4]
        if previous is None:
            require(abs(v - .02) < .001 and 4 < width < 5, f'bad root at {i}')
            root_width = width
            chains += 1
        else:
            require(v > last_v and 0 < width <= last_width + .001, f'bad taper at {i}')
            require(sum(x * y for x, y in zip(side, previous)) >= 0, f'twisted strip at {i}')
        if abs(v - .98) < .001:
            require(.05 < width / root_width < .25, f'bad tip at {i}')
            previous = None
        else:
            previous = side
            last_width, last_v = width, v
    require(previous is None and chains == 52, 'expected 52 complete hair guides')

    tex = (folder / 'textures' / 'AliceWHair_DM.vtex').read_bytes()
    require(struct.unpack_from('<4sHBB4H', tex) == (b'VTX1', 1, 4, 1, 32, 64, 1, 13)
            and tex[24:37] == b'AliceWHair_DM', 'unexpected hair texture format')
    offset, size, w, h = struct.unpack_from('<IIHH', tex, 37)
    require((size, w, h) == (8192, 32, 64) and len(tex) == offset + size
            and tex[offset:offset + size:4] == b'\xff' * 2048,
            'hair texture has alpha holes or missing pixels')
    print(f'{chains} guides, 898 triangles, one opaque section, 32x64 opaque texture')


def check_previews(folder):
    from PIL import Image, ImageChops

    # Hair pixels are the difference between two renders of the same pose.
    # Count bright pixels visible in horizontal slits only 1-3 pixels wide.
    bright = covered = 0
    for pose in ('bind', 'idle_f27', 'idle_f90', 'run_f5', 'run_f14'):
        hair = Image.open(folder / f'{pose}_back.png').convert('RGB')
        bare = Image.open(folder / f'{pose}_back_nohair.png').convert('RGB')
        require(hair.size == bare.size == (540, 680), 'expected 540x680 previews')
        delta = ImageChops.difference(hair, bare)
        bounds = delta.getbbox()
        require(bounds, f'{pose}: no visible hair')
        x0, y0, x1, y1 = bounds
        for y in range(y0, y1):
            mask = ''.join('1' if any(delta.getpixel((x, y))) else '0' for x in range(x0, x1))
            covered += mask.count('1')
            for gap in re.finditer(r'(?<=1)0{1,3}(?=1)', mask):
                bright += sum(min(bare.getpixel((x0 + x, y))) >= 80
                              for x in range(gap.start(), gap.end()))
    print(f'{bright} bright slit pixels across five rear views, {covered} hair pixels')
    # Allow for differences in rasterization while rejecting a disappearing
    # drape or the old masked result (3.73% bright gaps on the PS3 inputs).
    require(25000 <= covered <= 33000 and bright < .02 * covered,
            'unexpected W1 hair coverage or excessive bright gaps')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('assets', type=Path, help='amr_skel --vita output directory')
    parser.add_argument('--preview', type=Path, help='amr_skel --compare-hair previews (needs Pillow)')
    args = parser.parse_args()
    try:
        if args.preview:
            check_previews(args.preview)
        check_export(args.assets)
    except (ImportError, OSError, ValueError, struct.error) as error:
        sys.exit(f'W1 hair check failed: {error}')
