#!/usr/bin/env python3
"""The sets of levels that a game can hold together, for the rows of me_stream_pack.

    ME_ROUTE_LEVELS=1 me_auto_player ... 2> run.log    # the route, its restarts, its detours
    tools/level_sets.py [--keep OLD.level-sets.txt] run.log ... > chapter.level-sets.txt

The player prints "held frame=N ZONE CHECKPOINT +A+B" each time the levels in memory or on their way change. A set that is
part of another needs no row. With the rows as arguments, me_stream_pack gives the levels of a row places that do not meet.
"""
import argparse
import sys


def held(lines):
    for line in lines:
        if line.startswith("held "):
            names = line.rstrip("\n").split(" +", 1)
            if len(names) == 2:
                yield frozenset(names[1].split("+"))


def largest(sets):
    sets = set(sets)
    return sorted((s for s in sets if not any(s < other for other in sets)), key=sorted)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("logs", nargs="+")
    parser.add_argument("--keep", action="append", default=[], help="rows that stay, from an older list")
    args = parser.parse_args()
    sets = set()
    for path in args.keep:
        with open(path, encoding="utf-8") as file:
            sets.update(frozenset(line.strip().split("+")) for line in file if line.strip())
    for path in args.logs:
        with open(path, encoding="utf-8", errors="replace") as file:
            sets.update(held(file))
    if not sets:
        sys.exit("no line 'held' in the logs: run me_auto_player with ME_ROUTE_LEVELS=1")
    for row in largest(sets):
        print("+".join(sorted(row)))


if __name__ == "__main__":
    main()
