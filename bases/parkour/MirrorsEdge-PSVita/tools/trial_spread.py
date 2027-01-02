#!/usr/bin/env python3
"""Compare the arms of a console trial, and say when the difference is not proven.

    python tools/trial_spread.py REF=RUN.bin,RUN.bin NEW=RUN.bin,RUN.bin [OTHER=...]

Every arm is the same window played at least twice. Beside each difference from the first arm stands the
spread: how far apart the identical runs of one arm are, the larger of the two arms. A difference below
twice the spread is "not proven". Then the single frames of each run: the worst second, the time under
20 FPS, the longest frame and the time held at 30, which a median and a p90 do not show. Last, the late frames alone: their share,
what was the longest in them, and the mean of each own part of the tick there.
"""
import argparse
from pathlib import Path
import statistics
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import frame_probe  # noqa: E402

FIELDS = "interval tick join snapshot skin prepare world anim script collision kismet".split() + frame_probe.OWN
SMALL = 0.05  # ms; a phase below is noise
CAP = 1e6 / 30 + 1000  # us; the game shows 30 frames a second at most
WAIT = 500  # us; below, the game thread did not really wait for the display thread


def load(path):
    path = Path(path)
    if path.is_dir():
        path = path / "frames.bin"
    rows = [r for chunk in frame_probe.read(path) for r in frame_probe.played(chunk["rows"])]
    if not rows:
        raise ValueError(f"{path}: no frame")
    return rows


def middle(rows, field):
    return statistics.median(r[field] for r in rows) / 1000


def high(rows, field):
    return frame_probe.percentile([r[field] for r in rows], 90) / 1000


def compare(reference, other, field, stat):
    """(value of the reference, difference, spread, proven) in ms, below zero is faster."""
    a, b = ([stat(rows, field) for rows in arm] for arm in (reference, other))
    spread = max(max(x) - min(x) for x in (a, b))
    change = statistics.fmean(b) - statistics.fmean(a)
    proven = len(a) > 1 and len(b) > 1 and abs(change) >= 2 * spread and change != 0
    return statistics.fmean(a), change, spread, proven


def singles(rows):
    """FPS of the worst second, percent of the time under 20 FPS, longest frame in ms."""
    times = [r["interval"] for r in rows]
    worst, first, total = None, 0, 0
    for i, t in enumerate(times):
        total += t
        while total - times[first] >= 1e6:
            total -= times[first]
            first += 1
        if total >= 1e6:
            fps = 1e6 * (i + 1 - first) / total
            worst = fps if worst is None else min(worst, fps)
    return worst, 100 * sum(t for t in times if t > 50000) / sum(times), max(times) / 1000


def held(rows):
    """Percent of the play time in seconds of 29 pictures or more. Every picture ends one second of play."""
    times = [r["interval"] for r in rows]
    first = total = all_time = good = 0
    for i, t in enumerate(times):
        total += t
        while total - times[first] >= 1e6:
            total -= times[first]
            first += 1
        if total >= 1e6:
            all_time += t
            good += t * (i + 1 - first >= 29)
    return 100 * good / all_time if all_time else None


def spare(rows):
    """Percent of the frames at the 30 FPS cap whose tick was done early: a shorter tick shows nothing there."""
    return 100 * sum(r["interval"] <= CAP and r["join"] >= WAIT for r in rows) / len(rows)


def late(rows):
    """The frames past the cap: percent of all, percent of them by what was the longest, mean ms of each own part.

    The render job of a frame runs beside the tick of the next one, so a frame is late for its own tick or for
    the job and the GPU work of the frame before it.
    """
    longest, frames = dict.fromkeys(("tick", "render job", "GPU"), 0), []
    for before, r in zip(rows, rows[1:]):
        if r["interval"] <= CAP:
            continue
        took = {"tick": r["tick"] + r["snapshot"], "render job": before["skin"] + before["prepare"] + before["draw"],
                "GPU": max(before["gpu_vertex"], before["gpu_fragment"])}
        longest[max(took, key=took.get)] += 1
        frames.append(r)
    count = len(frames)
    if not count:
        return 0.0, longest, {}
    own = {f: statistics.fmean(r[f] for r in frames) / 1000 for f in frame_probe.OWN if f in frames[0]}
    return 100 * count / max(1, len(rows) - 1), {k: 100 * v / count for k, v in longest.items()}, own


def room_fault(path):
    """What is wrong with the room that the streaming saw in its first frames, or nothing.

    A program that streams in the room of the frame writes it for 100 frames. The room follows the tick, so a
    value that never changes means that it is not measured: once two clocks were compared, and it was always 0.
    """
    log = Path(path)
    log = (log if log.is_dir() else log.parent) / "boot.log"
    if not log.is_file():
        return None
    rooms = [int(v) for line in log.read_text(encoding="utf-8", errors="replace").splitlines()
             if line.startswith("stream_room ") for v in line.partition("us=")[2].split()]
    if rooms and len(set(rooms)) == 1:
        return f"the streaming saw a room of {rooms[0]} us in each of {len(rooms)} frames: it is not measured"
    return None


def same_route(arms):
    """Refuse runs that did not play the same ticks."""
    first = None
    for name, runs in arms:
        for rows in runs:
            at = {r["frame"]: (r["x"], r["y"], r["z"]) for r in rows}
            first = first or at
            common = first.keys() & at.keys()
            away = sum(any(abs(p - q) > 0.01 for p, q in zip(first[f], at[f])) for f in common)
            if away or len(common) < 0.98 * max(len(first), len(at)):
                raise ValueError(f"{name}: not the same route, {away} of {len(common)} ticks at another place")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("arms", nargs="+", metavar="NAME=RUN,RUN")
    parser.add_argument("--any-route", action="store_true", help="do not ask for the same ticks")
    args = parser.parse_args()
    arms = []
    for text in args.arms:
        name, _, paths = text.partition("=")
        arms.append((name, [load(p) for p in paths.split(",")]))
        for p in paths.split(","):
            if fault := room_fault(p):
                raise ValueError(f"{name}: {fault}")
    if not args.any_route:
        same_route(arms)
    reference = arms[0][1]
    for name, runs in arms[1:]:
        print(f"{name} against {arms[0][0]}, ms, {len(runs)} and {len(reference)} runs")
        print(f"  {'':14s}{'median':>8s}{'change':>8s}{'spread':>8s} {'':12s}{'p90':>8s}{'change':>8s}{'spread':>8s}")
        for field in FIELDS:
            if not all(field in rows[0] for arm in (reference, runs) for rows in arm):
                continue
            cells = [compare(reference, runs, field, stat) for stat in (middle, high)]
            if max(cells[1][0], cells[1][0] + cells[1][1]) < SMALL:
                continue
            print(f"  {field:14s}" + " ".join(
                f"{v:8.2f}{c:+8.2f}{s:8.2f} {'' if ok else 'not proven':12s}" for v, c, s, ok in cells).rstrip())
    print(f"{'single frames':16s}{'worst second':>14s}{'under 20 FPS':>14s}{'longest':>10s}{'mean FPS':>10s}"
          f"{'held at 30':>12s}{'time to spare':>15s}")
    for name, runs in arms:
        for i, rows in enumerate(runs, 1):
            worst, slow, longest = singles(rows)
            fps = 1e6 * len(rows) / sum(r["interval"] for r in rows)
            shown = "-" if worst is None else f"{worst:.1f} FPS"
            hold = held(rows)
            hold = "-" if hold is None else f"{hold:.1f} %"
            print(f"{name + ' ' + str(i):16s}{shown:>14s}{slow:12.1f} %{longest:7.0f} ms{fps:10.2f}{hold:>12s}{spare(rows):13.1f} %")
    print("held at 30: share of play time in seconds with 29 pictures or more. time to spare: share of pictures at the"
          " cap whose tick was done early")
    print(f"{'late frames':16s}{'share':>8s}{'tick':>9s}{'render':>9s}{'GPU':>9s}  longest, then the own parts in ms")
    for name, runs in arms:
        for i, rows in enumerate(runs, 1):
            share, longest, own = late(rows)
            parts = sorted(((v, k[4:]) for k, v in own.items() if v >= 0.3), reverse=True)
            print(f"{name + ' ' + str(i):16s}{share:6.1f} %" + "".join(f"{v:7.1f} %" for v in longest.values())
                  + "  " + " ".join(f"{k} {v:.1f}" for v, k in parts))


if __name__ == "__main__":
    main()
