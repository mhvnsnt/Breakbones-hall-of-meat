#!/usr/bin/env python3
"""Choose the surfaces whose pattern stands apart, for one chapter: docs/engine/rule-pattern-apart.md.

usage: me_pattern_choice.py [--budget 1572864] [--least 0.01] [--size 256] --out LIST ZONE=GAIN,PATTERNS ...

GAIN is what `me_texture_need --against` wrote for the zone, PATTERNS the patterns.tsv of the zone cooked with
--pattern-size. A surface ranks by the error that it removes from the screen along the
route, over the bytes that it costs. A chapter has one list: its zones share levels, and a level must be the same in all.
"""
import argparse
import collections
import sys


def read(zones):
    """error and cost by surface and zone, and the images by surface: {key: {zone: (off, pixels)}}, ..."""
    off, light, image = collections.defaultdict(dict), collections.defaultdict(dict), {}
    for zone, files in zones:
        with open(files[0], encoding='utf-8') as rows:
            next(rows)
            for row in rows:
                _, key, _, pixels, error = row.rstrip('\n').split('\t')
                a, b = off[key].get(zone, (0, 0))
                off[key][zone] = a + float(error), b + int(pixels)
        with open(files[1], encoding='utf-8') as rows:
            for row in rows:
                _, key, _, charts, name, size = row.rstrip('\n').split('\t')
                light[key][zone] = light[key].get(zone, 0) + int(charts)
                image[key] = name, int(size)
    return off, light, image


def choose(off, light, image, budget, least):
    """The surfaces in the order of their choice, with the bytes that each zone then holds."""
    held, bytes_of, chosen = collections.defaultdict(set), collections.Counter(), []
    gain = {key: sum(o for o, _ in zones.values()) for key, zones in off.items()}
    pixels = {key: sum(p for _, p in zones.values()) for key, zones in off.items()}
    left = [key for key in off if key in image and pixels[key] and gain[key] / pixels[key] >= least]

    def cost(key):
        name, size = image[key]
        return {zone: charts + (0 if name in held[zone] else size) for zone, charts in light[key].items()}

    while left:
        # An image that is held already costs nothing more, so the order changes as the list grows.
        left.sort(key=lambda key: (-gain[key] / max(max(cost(key).values()), 1), key))
        for i, key in enumerate(left):
            asked = cost(key)
            if all(bytes_of[zone] + n <= budget for zone, n in asked.items()):
                break
        else:
            break
        del left[i]
        for zone, n in asked.items():
            bytes_of[zone] += n
            held[zone].add(image[key][0])
        chosen.append((key, gain[key], pixels[key], max(asked.values())))
    # The other meshes with a picture that is held already: free, and a wall then looks the same on all its pieces.
    known = {key for key, *_ in chosen}
    for key in sorted(image):
        if key not in known and not any(cost(key).values()):
            chosen.append((key, gain.get(key, 0), pixels.get(key, 0), 0))
    return chosen, bytes_of


def main():
    ask = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ask.add_argument('--budget', type=int, default=3 * 512 * 1024, help='bytes of video memory for each zone')
    ask.add_argument('--least', type=float, default=.01, help='mean difference on its own pixels, 1 is black to white')
    ask.add_argument('--size', type=int, default=256, choices=(128, 256, 512), help='largest side of a pattern')
    ask.add_argument('--out', required=True)
    ask.add_argument('zones', nargs='+')
    arg = ask.parse_args()
    zones = [(name, files.split(',')) for name, files in (z.split('=', 1) for z in arg.zones)]
    off, light, image = read(zones)
    chosen, held = choose(off, light, image, arg.budget, arg.least)
    with open(arg.out, 'w', encoding='utf-8', newline='\n') as out:
        out.write('# surface\tsize\tshare of the error removed\tmean difference\tbytes\n')
        whole = sum(o for zones_ in off.values() for o, _ in zones_.values()) or 1
        for key, gain, pixels, cost in chosen:
            out.write(f'{key}\t{arg.size}\t{gain / whole:.4f}\t{gain / max(pixels, 1):.3f}\t{cost}\n')
    print(f'{len(chosen)} of {len(image)} surfaces, {sum(c[1] for c in chosen) / whole:.0%} of the error; '
          + ', '.join(f'{zone} {held[zone] / 1024:.0f} KB' for zone, _ in zones))


if __name__ == '__main__':
    sys.exit(main())
