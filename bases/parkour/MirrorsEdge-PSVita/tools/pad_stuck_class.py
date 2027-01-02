#!/usr/bin/env python3
"""Classify the stuck intervals of a host pad replay (amr_world --pad-trace).

`pad_stuck.py` answers "where did the pawn not move while the stick asked".
This answers "who held it there" for every frame of those intervals, using the
pad trace alone:

  blocked   the stick asks for movement and the pawn's Acceleration is
            non-zero, but the frame moved less than half a unit: the script did
            ask for motion and the collision world took it away.
  gate      the stick asks for movement, Acceleration is zero and
            |AngleBetweenInputAndPlayer| is above the pawn's AngleToFastTurn
            (0.1 rad) at zero speed: AliceGame.AlicePlayerController
            .PlayerWalking.UpdateAccel sets bShouldDoInstantTurning and
            bCannotMove, so the script itself zeroes the translation while the
            pawn turns to face the input.
  moving    the stick asks and the pawn moves.
  released  the stick is centred in that frame; not a movement request.

    build/host/amr_world PACKAGES --start checkpoint --pad-script PAD \\
        --pad-trace --every 1 > replay.log
    python3 tools/pad_stuck_class.py PAD replay.log

The pad line's `wall` field is the *last* blocking contact the pawn reported,
not the current one, and it is part of the device pose line, so a replay cannot
drop or refresh it without breaking the device comparison: read the geometry of
a stopped frame from an `AMR_MOVE_TRACE=1` replay, not from this field.
"""
import argparse
import re

POSE = re.compile(r'^pose frame (\d+) t ([\d.]+) loc \(([-\d.]+), ([-\d.]+), ([-\d.]+)\) '
                  r'vel \(([-\d.]+), ([-\d.]+), ([-\d.]+)\) speed ([\d.]+) '
                  r'acc \(([-\d.]+), ([-\d.]+), ([-\d.]+)\) rot \((-?\d+), (-?\d+), (-?\d+)\) '
                  r'physics (\d+) ground ([\d.]+)')
PAD = re.compile(r'^pad f(\d+) [\d.eE+-]+ .*axes forward/strafe/turn/look ([-\d.eE+]+) '
                 r'([-\d.eE+]+) ([-\d.eE+]+) ([-\d.eE+]+) .*'
                 r'AngleBetweenInputAndPlayer=([-0-9.]+)')


def load(path):
    poses, pads = {}, {}
    for line in open(path, encoding='utf-8', errors='replace'):
        m = POSE.match(line)
        if m:
            g = m.groups()
            poses[int(g[0])] = (float(g[1]), tuple(map(float, g[2:5])),
                                tuple(map(float, g[9:12])), float(g[16]))
            continue
        m = PAD.match(line)
        if m:
            pads[int(m.group(1))] = (float(m.group(2)), float(m.group(3)),
                                     float(m.group(5)))
    return poses, pads


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('pad')
    ap.add_argument('log')
    ap.add_argument('--window', type=float, default=.5)
    ap.add_argument('--ratio', type=float, default=.1)
    ap.add_argument('--minhold', type=float, default=.8)
    ap.add_argument('--angle', type=float, default=.1)
    args = ap.parse_args()
    poses, pads = load(args.log)
    if not poses:
        raise SystemExit(f'{args.log}: no pose lines (run with --pad-trace --every 1)')
    n = max(poses) + 1
    times = [poses[i][0] for i in range(n)]
    moved = [0.0] * n
    for i in range(1, n):
        a, b = poses[i - 1][1], poses[i][1]
        moved[i] = ((b[0] - a[0]) ** 2 + (b[1] - a[1]) ** 2) ** .5
    asks = [i in pads and (pads[i][0] != 0.0 or pads[i][1] != 0.0) for i in range(n)]

    def at(t):
        lo, hi = 0, n - 1
        while lo < hi:
            mid = (lo + hi + 1) // 2
            if times[mid] <= t:
                lo = mid
            else:
                hi = mid - 1
        return lo

    windows = []
    for i in range(n):
        if not asks[i]:
            continue
        j = at(times[i] + args.window)
        if j <= i:
            continue
        expected = poses[i][3] * (times[j] - times[i])
        if expected > 1e-3 and sum(moved[i + 1:j + 1]) < args.ratio * expected:
            windows.append((i, j))
    merged = []
    for a, b in windows:
        if merged and a <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], b))
        else:
            merged.append((a, b))
    print(f'{len(merged)} windows, {sum(1 for i in range(n) if asks[i])} frames ask for '
          f'movement, {len(poses)} poses')
    total = {'blocked': 0, 'gate': 0, 'moving': 0, 'released': 0}
    for i0, i1 in merged:
        held = sum(1 for i in range(i0, i1 + 1) if asks[i])
        if held < args.minhold * (i1 - i0 + 1):
            continue
        counts = dict.fromkeys(total, 0)
        for i in range(i0, i1 + 1):
            if not asks[i]:
                counts['released'] += 1
            elif moved[i] > 0.5:
                counts['moving'] += 1
            else:
                a = poses[i][2]
                counts['blocked' if abs(a[0]) + abs(a[1]) > 0.01 else 'gate'] += 1
        for k in total:
            total[k] += counts[k]
        dur = times[i1] - times[i0]
        p = poses[i0]
        print(f'f{i0}..f{i1} t{p[0]:.2f} {dur:.2f}s hold {held}/{i1-i0+1} '
              f'here ({p[1][0]:.2f},{p[1][1]:.2f},{p[1][2]:.2f}) '
              f'blocked {counts["blocked"]} gate {counts["gate"]} '
              f'moving {counts["moving"]} released {counts["released"]}')
    print(f'total blocked {total["blocked"]} gate {total["gate"]} '
          f'moving {total["moving"]} released {total["released"]}')


if __name__ == '__main__':
    main()
