#!/usr/bin/env python3
"""Console loading times and stream-ahead list of a story chapter, both computed.

    python tools/stream_ahead.py figures TABLE CHAPTER PACKAGES FLIGHT_PACKAGES > CHAPTER.console-stream.txt
    python tools/stream_ahead.py plan TABLE CHAPTER FIGURES LOG [LOG ...] > CHAPTER.stream-ahead.txt

TABLE is the output of me_chapter_table.py --table. PACKAGES holds the .upk of the chapter, FLIGHT_PACKAGES
those of Flight, whose reading times are measured (tools/routes/flight.console-stream.txt).
"""
import argparse
import os
import re
import sys
from pathlib import Path

FLIGHT = Path(__file__).parent / "routes/flight.console-stream.txt"
COVER = 0.9  # share of the measured levels that the estimate must not underrate


def packages(directory):
    found = {}
    for folder, _, names in os.walk(directory, followlinks=True):
        for name in names:
            if name.lower().endswith(".upk"):
                found[name[:-4].lower()] = os.path.getsize(os.path.join(folder, name)) / 1e6
    return found


def cover(points):
    """The line ticks = a + b * MB with the least sum over the points that covers COVER of them."""
    best = None
    for step in range(0, 201):
        slope = step / 10
        rest = sorted(ticks - slope * size for size, ticks in points)
        start = max(0.0, rest[min(len(rest) - 1, int(COVER * len(rest)))])
        total = sum(start + slope * size for size, _ in points)
        if best is None or total < best[0]:
            best = total, start, slope
    return best[1:]


def quantile(values, share):
    values = sorted(values)
    return values[min(len(values) - 1, int(share * len(values)))]


def chapter_rows(table, chapter):
    rows, inside = [], False
    for line in Path(table).read_text(encoding="utf-8").splitlines():
        cells = line.split("\t")
        if cells[0] == "chapter":
            inside = cells[1] == chapter
        if inside:
            rows.append(cells)
    if not rows:
        raise SystemExit("no chapter " + chapter)
    return rows


def figures(args):
    records, bodies, meshes, free = [], [], [], []
    sizes = packages(args.flight_packages)
    for line in FLIGHT.read_text(encoding="utf-8").splitlines():
        kind, *cells = line.split()
        if kind == "record":
            records.append(line)
        elif kind == "reader" and cells[0].lower() in sizes:
            bodies.append((sizes[cells[0].lower()], int(cells[1])))
            meshes.append(int(cells[2]))
        elif kind == "free":
            free.append(int(cells[1]))
    if len(bodies) < 30:
        raise SystemExit("too few packages of Flight: %d" % len(bodies))
    start, slope = cover(bodies)
    extra = quantile(meshes, COVER)
    rows = chapter_rows(args.table, args.chapter)
    own = packages(args.packages)
    print("# Computed by tools/stream_ahead.py for %s from the console's times in Flight: a level takes" % args.chapter)
    print("# %.0f ticks and %.1f per megabyte, which covers %d %% of the %d measured levels." %
          (start, slope, 100 * COVER, len(bodies)))
    print("\n".join(records))
    for cells in rows:
        if cells[0] == "level":
            if cells[1].lower() not in own:
                raise SystemExit("no package " + cells[1])
            print("reader %s %d %d" % (cells[1], round(start + slope * own[cells[1].lower()]), extra))
    # The model gives a checkpoint without a mark all the time of an idle console.
    for cells in rows:
        if cells[0] == "checkpoint":
            print("mark %s 0" % cells[1])
    # A quarter of the ticks of Flight leave less than this.
    print("free 0 %d 0" % quantile(free, 0.25))


PRIVATE = {"names": "read_names", "transfer": "ready"}  # the log and the figures name these differently
TOTALS = {"integration", "publication", "clear"}


def trace(path):
    """What the game asked for, from a run without delays and hints (AMR_STREAM_UNITS, AMR_TRACE_ARRIVALS=1)."""
    asked, shown, left, units, turn, reached = {}, {}, {}, {}, {}, {}
    for line in Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        found = re.match(r"(\d+) E\d+ (\S+) L\d+ ", line)
        if found:
            reached.setdefault(found[2], int(found[1]))
            continue
        found = re.match(r"stream (ahead|slice|owner|worker) f(\d+) (\S+) (.*)", line)
        if not found:
            continue
        kind, tick, level, rest = found[1], int(found[2]), found[3], found[4]
        if kind == "owner":
            (left if rest.startswith("departure") else shown).setdefault(level, tick)
            continue
        if kind == "slice":
            step, count = re.match(r"(\S+) units=(\d+)", rest).groups()
            if step == "clear":
                continue
            if step not in TOTALS and level not in shown:
                cost = units.setdefault(level, {})
                cost[PRIVATE.get(step, step)] = cost.get(PRIVATE.get(step, step), 0) + int(count)
        asked.setdefault(level, tick)
        if kind == "ahead" and not rest.startswith("admitted"):
            continue
        turn.setdefault(level, tick)
    return asked, shown, left, units, turn, reached


def plan(args):
    rows = chapter_rows(args.table, args.chapter)
    # A restore may contain the persistent map alone, without any level rows.
    zones = {i: set() for i in range(int(rows[0][4]))}
    names = {}
    for cells in rows:
        if cells[0] == "level":
            names[cells[1]] = len(names)
            for zone in cells[2:]:
                zones[int(zone)].add(cells[1])
    records, reader, free = {}, {}, None
    for line in Path(args.figures).read_text(encoding="utf-8").splitlines():
        kind, *cells = line.split()
        if kind == "record":
            records[cells[0]] = float(cells[1])
        elif kind == "reader":
            reader[cells[0]] = int(cells[1]) + int(cells[2])
        elif kind == "free":
            free = min(free or 1 << 30, int(cells[1]))
    runs = [trace(path) for path in args.logs]
    checkpoints = {cells[1]: zones[int(cells[2])] for cells in rows if cells[0] == "checkpoint"}

    def survives(run, trigger, target, on):
        """A respawn between the two brings back the trigger, or the target itself."""
        return all(trigger in checkpoints[name] or target in checkpoints[name] for name, tick in run[5].items()
                   if name in checkpoints and on < tick < run[0][target])

    def build(run, level):
        return sum(records.get(step, 0) * count for step, count in run[3].get(level, {}).items()) / free

    # Backwards: each level must be ready when the game asks for it, one at a time.
    targets = [level for level in names if all(level in run[0] for run in runs)]
    for level in names:
        if level not in targets and any(level in run[0] for run in runs):
            print("only one route loads " + level, file=sys.stderr)
    targets.sort(key=lambda level: (runs[0][0][level], names[level]))
    # A level is needed at the first checkpoint after its request whose restore set has it, or at its request
    # if the player waits at that checkpoint behind a shut door (--door). The visits of
    # the game take their time as well: its own and those of the levels after it.
    first = checkpoints[next(cells[1] for cells in rows if cells[0] == "default")]
    start = {}
    for n, run in enumerate(runs):
        asked, shown, _, _, turn, reached = run
        need = {}
        for level in targets:
            later = [reached[c[1]] for c in rows if c[0] == "checkpoint" and reached.get(c[1], 0) > asked[level] and
                     level in zones[int(c[2])]]
            passed = [(tick, name) for name, tick in reached.items() if name in checkpoints and tick <= asked[level]]
            shut = bool(passed) and max(passed)[1] in args.door and level in checkpoints[max(passed)[1]]
            need[level] = min(later) if later and not shut else asked[level]
        reading = building = 1 << 30  # when the next level takes the reader, and the free time
        for level in sorted(targets, key=lambda level: (asked[level], names[level]), reverse=True):
            visits = max(shown.get(other, 0) for other in targets if need[other] == need[level]) - turn.get(level, asked[level])
            ready = max(asked[level], need[level] - visits * args.spare - args.reserve)
            building = min(building, ready) - build(run, level) * args.spare
            reading = min(reading, building) - reader[level] * args.spare
            start[n, level] = reading
    print("# Computed by tools/stream_ahead.py for %s%s." % (args.chapter, "".join(", door at " + name for name in args.door)))
    for target in targets:
        choices = []
        for level in names:
            if level == target:
                continue
            slack, since = [], []
            for n, run in enumerate(runs):
                asked, shown, left = run[:3]
                on = shown.get(level, 0 if level in first else None)
                if (on is None or on >= asked[target] or left.get(level, 1 << 30) < asked[target] or
                        not survives(run, level, target, on)):
                    break
                slack.append(start[n, target] - on)
                since.append(on)
            else:
                choices.append((min(slack), -names[level], level))
        if not choices:
            print("no trigger for " + target, file=sys.stderr)
            continue
        early = [choice for choice in choices if choice[0] >= 0]
        slack, _, trigger = min(early, key=lambda c: (c[0], -c[1])) if early else max(choices)
        if not early:
            print("%s starts %d ticks late from %s" % (target, -slack, trigger), file=sys.stderr)
        print("%s %s paced" % (trigger, target))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(required=True)
    one = commands.add_parser("figures")
    for name in ("table", "chapter", "packages", "flight_packages"):
        one.add_argument(name)
    one.set_defaults(run=figures)
    two = commands.add_parser("plan")
    for name in ("table", "chapter", "figures"):
        two.add_argument(name)
    two.add_argument("logs", nargs="+")
    two.add_argument("--spare", type=float, default=1.3, help="how much slower than the figures a level may be")
    two.add_argument("--door", action="append", default=[], metavar="CHECKPOINT",
                     help="a checkpoint that comes before a door opens on the levels asked for there")
    two.add_argument("--reserve", type=int, default=150, help="ticks to be ready before the need")
    two.set_defaults(run=plan)
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
