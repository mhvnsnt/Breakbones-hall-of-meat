"""Reconcile cumulative game-thread samples with the scene loop's swap clock."""
import argparse
import csv
from decimal import Decimal
from pathlib import Path
import re
import sys


PHASES = "read decompress link instantiate collision beginplay kismet unload detach gc other".split()
SWAP = re.compile(r"zone swap triggered at frame=(\d+) arrival_tick_ms=([\d.]+)")
OWNER = re.compile(r"arrival owner f(\d+) (.+)")


def arrivals(lines):
    # The scene loop prints the *whole session* at every swap. Only the
    # last owner event of that report belongs to this swap. Drop earlier
    # events, including collections that ran before the arrival tick.
    swap = row = previous = None
    for line in lines:
        match = SWAP.search(line)
        if match:
            if swap:
                yield reconcile(swap, row, previous)
                previous = row
            swap = int(match[1]), int(Decimal(match[2]) * 1000)
            row = None
        match = OWNER.search(line)
        if match and swap:
            fields = dict(re.findall(r"(\w+)_us=(\d+)", match[2]))
            row = int(match[1]), [int(fields.get(p, 0)) for p in PHASES], int(fields["total"])
    if swap:
        yield reconcile(swap, row, previous)


def reconcile(swap, row, previous):
    local, elapsed = swap
    if row is None or row == previous:
        raise ValueError(f"swap at frame {local} lacks a new owner sample")
    frame, parts, total = row
    if sum(parts) != total or total > elapsed:
        raise ValueError(f"invalid arrival accounting at world frame {frame}")
    # Input polling, HUD, audio, swap detection and instrumentation outside
    # Session::tick are included in the existing scene clock.
    return [local, frame, *parts[:-1], parts[-1] + elapsed - total, elapsed]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("session_log", type=Path)
    args = parser.parse_args()
    try:
        with args.session_log.open(encoding="utf-8", errors="replace") as log:
            rows = list(arrivals(log))
    except (ValueError, KeyError) as error:
        parser.error(str(error))
    if not rows:
        parser.error("no swap markers")
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(["scene_frame", "world_frame", *(p + "_us" for p in PHASES), "total_us"])
    writer.writerows(rows)


if __name__ == "__main__":
    main()
