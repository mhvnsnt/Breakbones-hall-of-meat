#!/usr/bin/env python3
"""Summarize successful callback-observed presents; no GPU timestamps implied."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re


def summarize(text, first, last):
    pattern = re.compile(r'^render present frame (\d+) buffer (\d+) vcount (\d+) delta (\d+) valid (\d+) vsync (\d+) set (-?\d+) wait (-?\d+)$', re.M)
    rows = [tuple(map(int, m.groups())) for m in pattern.finditer(text)]
    rows = [r for r in rows if first <= r[0] <= last]
    if [r[0] for r in rows] != list(range(first, last + 1)):
        raise ValueError('missing, duplicate, or out-of-order presentation frames')
    if any(r[6] or r[7] for r in rows):
        raise ValueError('display set/wait failure; reject this arm')
    if re.search(r'^render present dropped [1-9]\d*$', text, re.M):
        raise ValueError('presentation telemetry overflow; reject this arm')
    # Unsigned vcount rollover is valid. Intervals count crossed vblanks, not ms.
    counts = Counter()
    elapsed = 0
    for i, row in enumerate(rows):
        if i:
            elapsed += row[3]
            if row[3] != ((row[2] - rows[i-1][2]) & 0xffffffff):
                raise ValueError('inconsistent vcount delta')
        counts[elapsed] += 1
    hist = Counter(counts.values())
    hist[0] = elapsed + 1 - len(counts)
    return {'frames': len(rows), 'vsync': sorted(set(r[5] for r in rows)),
            'vblank_delta_histogram': dict(sorted(Counter(r[3] for r in rows if r[4]).items())),
            'presents_per_vblank_histogram': dict(sorted(hist.items())),
            'scope': 'callback-observed vcount; first/last vblank bins are partial'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--first', type=int, default=301)
    parser.add_argument('--last', type=int, default=900)
    args = parser.parse_args()
    try:
        print(json.dumps(summarize(args.log.read_text(), args.first, args.last), indent=2))
    except ValueError as error:
        parser.exit(1, str(error) + '\n')
