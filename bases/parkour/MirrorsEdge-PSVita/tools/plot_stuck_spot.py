#!/usr/bin/env python3
"""Top-down SVG of the pawn path near one spot of a pad replay.

Draws the path (Unreal uu, y up) and the blocking triangles an
`AMR_MOVE_TRACE=1` replay reported in the same frame window, so a stopped pawn
can be read against the geometry that stopped it.

    build/host/amr_world PACKAGES --start checkpoint --pad-script PAD \\
        --pad-trace --every 1 > replay.log            # pose lines
    AMR_MOVE_TRACE=1 build/host/amr_world ... > trace.log   # contact lines
    python3 tools/plot_stuck_spot.py trace.log replay.log OUT.svg FIRST LAST

The move trace's tick numbers trail the pose frames by a couple of ticks (the
first pose is printed before the first pawn tick), so the window is widened by
`--slack` frames when looking for contacts; the path itself uses the frames.
"""
import argparse
import re

POSE = re.compile(r'^pose frame (\d+) t ([\d.]+) loc \(([-\d.]+), ([-\d.]+), ([-\d.]+)\)')
MOVE = re.compile(r'^move tick (\d+) \S+ i\d+ t[\d.]+ loc \([^)]*\) '
                 r'n \(([-\d.]+), ([-\d.]+), ([-\d.]+)\)')
TRI = re.compile(r'^  tri (-?\d+) corners \(([-\d.]+), ([-\d.]+), ([-\d.]+)\) '
                 r'\(([-\d.]+), ([-\d.]+), ([-\d.]+)\) \(([-\d.]+), ([-\d.]+), ([-\d.]+)\)')


def load(trace_path, replay_path):
    poses, corners = {}, {}
    for line in open(replay_path, errors='replace'):
        m = POSE.match(line)
        if m:
            poses[int(m.group(1))] = (float(m.group(3)), float(m.group(4)))
    for line in open(trace_path, errors='replace'):
        m = MOVE.match(line)
        if m:
            continue
        m = TRI.match(line)
        if m:
            g = m.groups()
            corners[int(g[0])] = ((float(g[1]), float(g[2])), (float(g[4]), float(g[5])),
                                  (float(g[7]), float(g[8])))
    return poses, corners


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('trace')
    ap.add_argument('replay')
    ap.add_argument('out')
    ap.add_argument('first', type=int)
    ap.add_argument('last', type=int)
    ap.add_argument('--slack', type=int, default=4)
    ap.add_argument('--label', default='')
    args = ap.parse_args()
    poses, corners = load(args.trace, args.replay)
    lo, hi = args.first - args.slack, args.last + args.slack
    path = [(f, poses[f]) for f in range(args.first, args.last + 1) if f in poses]
    tris = {t: c for t, c in corners.items()}
    # The contact lines are emitted between the pose lines of the frames they
    # belong to, so take every triangle the trace printed inside the window by
    # position in the log rather than by tick number.
    # Only walls: the trace also prints the floor contact every frame, and a
    # floor triangle would set the plot's scale, not the geometry that stopped
    # the pawn.
    used = set()
    inside = False
    wall = False
    for line in open(args.trace, errors='replace'):
        m = MOVE.match(line)
        if m:
            tick = int(m.group(1))
            inside = lo <= tick <= hi
            wall = abs(float(m.group(4))) < 0.7
            continue
        m = TRI.match(line)
        if m and inside and wall:
            used.add(int(m.group(1)))
    if not path:
        raise SystemExit('no poses in that window')
    W = 720
    pts = [p for _, p in path] + [c for t in used if t in corners for c in corners[t]]
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    x0, x1 = min(xs) - 30, max(xs) + 30
    y0, y1 = min(ys) - 30, max(ys) + 30
    s = (W - 80) / max(x1 - x0, y1 - y0)
    H = int((y1 - y0) * s) + 80

    def tx(x):
        return 40 + (x - x0) * s

    def ty(y):
        return H - 40 - (y - y0) * s

    parts = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" '
             f'viewBox="0 0 {W} {H}"><rect width="100%" height="100%" fill="#fbfbf8"/>']
    for t in sorted(used):
        if t not in corners:
            continue
        poly = ' '.join(f'{tx(x):.1f},{ty(y):.1f}' for x, y in corners[t])
        parts.append(f'<polygon points="{poly}" fill="#1f3a5f" fill-opacity="0.28" '
                     f'stroke="#1f3a5f" stroke-width="1.4"/>')
        cx, cy = corners[t][0]
        parts.append(f'<text x="{tx(cx)+4:.1f}" y="{ty(cy)-4:.1f}" font-size="10" '
                     f'font-family="Helvetica" fill="#1f3a5f">tri {t}</text>')
    d = ' '.join(f'{"M" if i == 0 else "L"}{tx(p[0]):.1f},{ty(p[1]):.1f}'
                 for i, (_, p) in enumerate(path))
    parts.append(f'<path d="{d}" fill="none" stroke="#c0392b" stroke-width="2.2" '
                 f'stroke-opacity="0.9"/>')
    parts.append(f'<circle cx="{tx(path[0][1][0]):.1f}" cy="{ty(path[0][1][1]):.1f}" '
                 f'r="4" fill="#c0392b"/>')
    parts.append(f'<circle cx="{tx(path[-1][1][0]):.1f}" cy="{ty(path[-1][1][1]):.1f}" '
                 f'r="5" fill="none" stroke="#c0392b" stroke-width="2"/>')
    parts.append(f'<text x="40" y="24" font-size="13" font-family="Helvetica">'
                 f'{args.label}pawn path f{args.first}..f{args.last}, top-down, Unreal uu; '
                 f'red = path, dark = blocking triangle</text>')
    parts.append(f'<text x="40" y="{H-12}" font-size="11" font-family="Helvetica">'
                 f'x {x0:.0f}..{x1:.0f}, y {y0:.0f}..{y1:.0f} uu; '
                 f'{len(used)} triangles in the window</text>')
    parts.append('</svg>')
    open(args.out, 'w').write('\n'.join(parts))
    print(args.out, f'{len(path)} points, {len(used)} triangles')


if __name__ == '__main__':
    main()
