#!/usr/bin/env python3
"""List the stuck intervals of a host pad replay (amr_world --pad-trace).

A frame asks for movement when the processed forward/strafe axes are non-zero
(the pad line's `axes` fields). An interval is a maximal run of start frames
whose 0.5 s window covers a pawn *path* (sum of per-frame moves, not net
displacement: a player who walks around a corner and back has a large path and a
small net move) under 10 % of the pawn's own GroundSpeed * window. Windows whose
stick is not held for the whole span are dropped: a released stick is not a
movement request.

    build/host/amr_world PACKAGES --start checkpoint --pad-script PAD \
        --pad-trace --every 1 > replay.log
    python3 tools/pad_stuck.py PAD replay.log

The `wall` field of each pad line names the last blocking contact
(source, triangle, time, normal, actor, component) that the tick reported, so
the interval's geometry can be read without a second trace.
"""
import argparse
import re

POSE = re.compile(
    r'^pose frame (\d+) t ([\d.]+) loc \(([-\d.]+), ([-\d.]+), ([-\d.]+)\) '
    r'vel \(([-\d.]+), ([-\d.]+), ([-\d.]+)\) speed ([\d.]+) acc \(([-\d.]+), ([-\d.]+), ([-\d.]+)\) '
    r'rot \((-?\d+), (-?\d+), (-?\d+)\) physics (\d+) ground ([\d.]+)')
PAD = re.compile(r'^pad f(\d+) ([\d.eE+-]+) (\d+) (\d+) (\d+) (\d+) (\d+) '
                 r'axes forward/strafe/turn/look ([-\d.eE+]+) ([-\d.eE+]+) ([-\d.eE+]+) ([-\d.eE+]+)')
WALL = re.compile(r'wall (\S+) tri (-?\d+) at ([\d.]+) normal \(([-\d.]+) ([-\d.]+) ([-\d.]+)\) '
                  r'actor (\S+) comp (\S+)')
CAM = re.compile(r'camera \(([-\d.]+) ([-\d.]+) ([-\d.]+)\) rot \((-?\d+) (-?\d+) (-?\d+)\)')


def parse(path):
    poses, pads = {}, {}
    for line in open(path, encoding='utf-8', errors='replace'):
        m = POSE.match(line)
        if m:
            g = m.groups()
            poses[int(g[0])] = dict(t=float(g[1]), loc=tuple(map(float, g[2:5])),
                                    rot=tuple(map(int, g[12:15])), ground=float(g[16]))
            continue
        m = PAD.match(line)
        if m:
            g = m.groups()
            w, c = WALL.search(line), CAM.search(line)
            pads[int(g[0])] = dict(axes=tuple(map(float, g[7:11])),
                                   wall=w.groups() if w else None,
                                   cam=tuple(map(float, c.groups()[:3])) if c else None,
                                   camyaw=int(c.group(5)) if c else 0)
    return poses, pads


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('pad')
    ap.add_argument('log')
    ap.add_argument('--window', type=float, default=.5)
    ap.add_argument('--ratio', type=float, default=.1)
    ap.add_argument('--minhold', type=float, default=.8)
    args = ap.parse_args()
    poses, pads = parse(args.log)
    if not poses:
        raise SystemExit(f'{args.log}: no pose lines (run with --pad-trace --every 1)')
    n = max(poses) + 1
    times = [poses[i]['t'] for i in range(n)]
    path = [0.0] * n
    for i in range(1, n):
        a, b = poses[i - 1]['loc'], poses[i]['loc']
        path[i] = ((b[0] - a[0]) ** 2 + (b[1] - a[1]) ** 2) ** .5
    active = [bool(pads.get(i)) and (pads[i]['axes'][0] != 0.0 or pads[i]['axes'][1] != 0.0)
              for i in range(n)]

    def at(t):
        lo, hi = 0, n - 1
        while lo < hi:
            mid = (lo + hi + 1) // 2
            if times[mid] <= t:
                lo = mid
            else:
                hi = mid - 1
        return lo

    flags = []
    for i in range(n):
        if not active[i]:
            continue
        j = at(times[i] + args.window)
        if j <= i:
            continue
        expected = poses[i]['ground'] * (times[j] - times[i])
        if expected > 1e-3 and sum(path[i + 1:j + 1]) < args.ratio * expected:
            flags.append((i, j))
    merged = []
    for a, b in flags:
        if merged and a <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], b))
        else:
            merged.append((a, b))
    print(f'{len(merged)} raw windows, {sum(1 for i in range(n) if active[i])} frames ask '
          f'for movement, {len(poses)} poses')
    for i0, i1 in merged:
        held = sum(1 for i in range(i0, i1 + 1) if active[i])
        if held < args.minhold * (i1 - i0 + 1):
            continue
        dur = times[i1] - times[i0]
        expected = poses[i0]['ground'] * dur
        moved = sum(path[i0 + 1:i1 + 1])
        p, pad = poses[i0], pads[i0]
        contacts = {}
        for i in range(i0, i1 + 1):
            w = pads.get(i, {}).get('wall')
            if w and w[0] != 'none':
                key = (w[0].split('.')[-1], w[1], w[3], w[4], w[5])
                contacts[key] = contacts.get(key, 0) + 1
        cam = pad['cam'] or (0, 0, 0)
        print(f'f{i0}..f{i1} t{p["t"]:.2f}..{times[i1]:.2f} {dur:.2f}s hold {held}/{i1-i0+1} '
              f'here ({p["loc"][0]:.2f},{p["loc"][1]:.2f},{p["loc"][2]:.2f}) yaw {p["rot"][1]} '
              f'cam ({cam[0]:.1f},{cam[1]:.1f},{cam[2]:.1f}) camyaw {pad["camyaw"]} '
              f'path {moved:.2f}/{expected:.2f} ({100*moved/max(expected,1e-6):.1f}%)')
        for (actor, tri, nx, ny, nz), cnt in sorted(contacts.items(), key=lambda kv: -kv[1])[:3]:
            print(f'    {actor} tri{tri} n({nx},{ny},{nz}) on {cnt} frames')


if __name__ == '__main__':
    main()
