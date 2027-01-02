"""A page of ours against a picture of the same page taken on the PC: the place and the look of each text and bar.

    python capture.py NAME.txt NAME.json black.ppm white.ppm capture.png [--all]

NAME.txt and NAME.json are what `amr_me_ui <dir> open|press <w> <h> <scene>` writes, black.ppm and white.ppm the same
page over ME_GROUND=0 and ME_GROUND=1: together they give how much each pixel covers. What is behind the page differs
(the game, the city), so each element is laid over what the capture has around it, moved a few pixels each way, and the
move with the smallest difference is where the PC has it. An element that fits nowhere is not on the PC, or not there.
"""
import json, sys

import numpy as np
from PIL import Image

REACH = 6


def picture(path):
    return np.asarray(Image.open(path).convert('RGB'), dtype=np.float32) / 255


def elements(texts, quads):
    seen = set()  # the lists of the closed columns have letters too, but nobody draws them
    for line in open(quads, encoding='utf-8'):
        if line.startswith('quad\t') and float(line.rsplit('\t', 1)[1].split()[3]) >= .01:
            seen.add(tuple(round(float(v)) for v in line.split('\t')[2].split()))
    for line in open(texts, encoding='utf-8'):
        row = json.loads(line)
        for run in row['runs']:
            boxes = [g for g in run['glyphs'] if g[2] > g[0]]
            if boxes and run['text'].strip() and tuple(round(v) for v in boxes[0]) in seen:
                yield run['text'].strip(), row['widget'], [min(b[0] for b in boxes), min(b[1] for b in boxes), max(b[2] for b in boxes), max(b[3] for b in boxes)]
    for line in open(quads, encoding='utf-8'):
        if line.startswith('quad\t') and 'UI_Fonts' not in line:
            _, name, box, _, colour = line.rstrip('\n').split('\t')
            if float(colour.split()[3]) > .01:
                yield '[' + name.split('.')[-1] + ']', '', [float(v) for v in box.split()]


def main(texts, quads, black, white, capture, every):
    black, white, pc = picture(black), picture(white), picture(capture)
    high, wide = pc.shape[:2]
    if black.shape != pc.shape:
        sys.exit(f'sizes differ: {black.shape} {pc.shape}')
    cover = 1 - (white - black).mean(axis=2)
    count = wrong = 0
    for text, widget, box in elements(texts, quads):
        x0, y0, x1, y1 = max(0, int(box[0])), max(0, int(box[1])), min(wide, int(box[2]) + 2), min(high, int(box[3]) + 2)
        if x1 - x0 < 2 or y1 - y0 < 2:
            continue
        a, b = cover[y0:y1, x0:x1, None], black[y0:y1, x0:x1]
        if a.max() < .1:
            continue
        found = []
        for dy in range(-REACH, REACH + 1):
            for dx in range(-REACH, REACH + 1):
                if x0 + dx < 0 or y0 + dy < 0 or x1 + dx > wide or y1 + dy > high:
                    continue
                there = pc[y0 + dy:y1 + dy, x0 + dx:x1 + dx]
                open_ = a[..., 0] < .05
                behind = np.median(there[open_], axis=0) if open_.sum() > 8 else np.zeros(3, np.float32)
                found.append((float((np.abs(there - b - (1 - a) * behind) * np.maximum(a, .15)).sum() / np.maximum(a, .15).sum() / 3), abs(dx) + abs(dy), dx, dy))
        best = min(found)
        here = next(f for f in found if f[2] == f[3] == 0)
        off = here[0] - best[0] > .004 and best[1] > 0
        count += 1
        note = 'moved %+d %+d' % best[2:] if off else ''
        note += ' looks different' if best[0] > .12 else ''
        wrong += bool(note)
        if note or every:
            print('%-34s %-22s at %4d %4d  difference %5.1f of 255 %s' % (text[:34], widget[:22], x0, y0, 255 * best[0], note))
    print(capture.replace('\\', '/').split('/')[-1], count, 'elements,', wrong, 'moved or different')


if __name__ == '__main__':
    words = [w for w in sys.argv[1:] if w != '--all']
    main(words[1], words[0], *words[2:5], '--all' in sys.argv)
