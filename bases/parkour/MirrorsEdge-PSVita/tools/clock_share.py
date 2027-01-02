#!/usr/bin/env python3
"""How much of the game tick waits on memory, from the same window played at two processor clocks.

    python tools/clock_share.py --fast RUN.bin [RUN.bin ...] --slow RUN.bin [RUN.bin ...] [--clocks 444 333]

The bus keeps its clock. Work of the processor takes fast/slow times longer, a wait on memory takes
the same time, so ratio = share + (1 - share) * fast / slow. Every tick is compared with the same tick.
"""
import argparse
from pathlib import Path
import statistics
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import frame_probe  # noqa: E402

# Phases of less than this many ms are noise.
SMALL = 0.05


def runs(paths):
    """Per tick, the mean of the runs: {frame: {field: us}}."""
    each = [{r["frame"]: r for chunk in frame_probe.read(p) for r in frame_probe.played(chunk["rows"])} for p in paths]
    frames = sorted(set.intersection(*(set(run) for run in each)))
    fields = ["tick"] + [name for name in frame_probe.OWN if all(name in run[f] for run in each for f in frames)]
    return {f: {**{n: statistics.fmean(run[f][n] for run in each) for n in fields},
                "at": tuple(each[0][f][a] for a in "xyz")} for f in frames}, fields


def share(ratio, clocks):
    gain = clocks[0] / clocks[1]
    return (gain - ratio) / (gain - 1)


def compare(fast, slow, clocks):
    a, fields = runs(fast)
    b, others = runs(slow)
    frames = sorted(set(a) & set(b))
    away = sum(any(abs(p - q) > 0.01 for p, q in zip(a[f]["at"], b[f]["at"])) for f in frames)
    if not frames or away:
        raise ValueError(f"not the same window: {len(frames)} ticks in common, {away} at another place")
    # The dearest tenth of the ticks, chosen on the fast runs.
    order = sorted(frames, key=lambda f: a[f]["tick"])
    top = order[int(len(order) * 0.9):]
    out = []
    for name in (n for n in fields if n in others):
        rows = []
        for group in (frames, top):
            x, y = (statistics.fmean(run[f][name] for f in group) / 1000 for run in (a, b))
            rows.append((x, y, y / x, share(y / x, clocks)) if x >= SMALL else None)
        if rows[0]:
            out.append((name, *rows))
    pairs = [b[f]["tick"] / a[f]["tick"] for f in frames if a[f]["tick"]]
    return len(frames), statistics.median(pairs), out


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--fast", nargs="+", required=True)
    parser.add_argument("--slow", nargs="+", required=True)
    parser.add_argument("--clocks", nargs=2, type=float, default=(444, 333), metavar=("FAST", "SLOW"))
    args = parser.parse_args()
    count, median, rows = compare(args.fast, args.slow, args.clocks)
    print(f"{count} ticks, median ratio of a tick {median:.3f}, so {100 * share(median, args.clocks):.0f} % waits on memory")
    print(f"{'':14s} {'all ticks: fast':>16s} {'slow':>7s} {'ratio':>6s} {'waits':>6s}   "
          f"{'dearest tenth: fast':>20s} {'slow':>7s} {'ratio':>6s} {'waits':>6s}")
    for name, every, top in rows:
        cells = [f"{r[0]:{w}.2f} {r[1]:7.2f} {r[2]:6.3f} {100 * r[3]:4.0f} %" if r else " " * (w + 22)
                 for r, w in ((every, 16), (top, 20))]
        print(f"{name:14s} {cells[0]}   {cells[1]}")


if __name__ == "__main__":
    main()
