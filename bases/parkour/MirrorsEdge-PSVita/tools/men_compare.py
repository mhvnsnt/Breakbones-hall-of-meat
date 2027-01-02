#!/usr/bin/env python3
"""Compare the policemen of two sets of runs, from the files of me_auto_player with ME_ROUTE_MEN.

    python tools/men_compare.py --off off-1.tsv off-2.tsv --on on-1.tsv on-2.tsv

Give the files of both sets in the same order of seeds. Men who appear in one tick are a wave. Every wave up to
the first one with several men must be the same in each pair: count, tick and place of appearance. Exit code 1
if not. Later waves depend on the fight, so they are only counted. The table gives, for each man of that wave,
the ticks from his appearance to his first step, shot and hit, over all seeds of a set."""
import argparse
import csv
import statistics
import sys


def read(path):
    """The men of a run in the order of appearance, and the health of the player for each frame.
    A man has the frame and place of his appearance and the ticks to his first step, shot and hit."""
    men, health, last = {}, {}, None
    with open(path, encoding="utf-8", newline="") as file:
        for row in csv.DictReader(file, delimiter="\t"):
            if row["man"] == "-1":
                now = health[int(row["frame"])] = int(row["health"])
                for man in men.values():
                    if last is not None and now < last and man["name"] == row["name"] and man["hit"] is None and man["seen"]:
                        man["hit"] = int(row["frame"]) - man["seen"]
                last = now
                continue
            man = men.setdefault(row["man"], {"name": row["name"], "seen": None, "step": None, "shot": None, "hit": None,
                                              "ammo": None})
            if row["hidden"] == "1":
                continue
            frame, ammo = int(row["frame"]), int(row["ammo"])
            if man["seen"] is None:
                man["seen"], man["at"] = frame, tuple(round(float(row[k]), 1) for k in "xyz")
            if man["step"] is None and float(row["speed"]) > 5:
                man["step"] = frame - man["seen"]
            if man["shot"] is None and man["ammo"] is not None and 0 <= ammo < man["ammo"]:
                man["shot"] = frame - man["seen"]
            man["ammo"] = ammo
    shown = [m for m in men.values() if m["seen"] is not None]
    return sorted(shown, key=lambda m: (m["seen"], m["at"])), len(men) - len(shown), health


def spread(values):
    known = sorted(v for v in values if v is not None)
    if not known:
        return "never"
    text = f"{known[0]} / {statistics.median(known):g} / {known[-1]}"
    return text + (f", never in {len(values) - len(known)}" if len(known) < len(values) else "")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--off", nargs="+", required=True)
    parser.add_argument("--on", nargs="+", required=True)
    parser.add_argument("--health", type=int, default=0, metavar="SECONDS", help="also the health of the player")
    args = parser.parse_args()
    if len(args.off) != len(args.on):
        parser.error("give one file for each seed in both sets")
    wrong, waves, lives = 0, {"off": [], "on": []}, {"off": [], "on": []}
    for off, on in zip(args.off, args.on):
        until = {}
        for name, path in (("off", off), ("on", on)):
            men, hidden, health = read(path)
            lives[name].append(health)
            ticks = [m["seen"] for m in men]
            several = next((t for t in ticks if ticks.count(t) > 1), None)
            if several is None:
                sys.exit(f"{path}: no tick shows several men")
            until[name] = [(m["seen"], m["at"]) for m in men if m["seen"] <= several]
            waves[name].append([m for m in men if m["seen"] == several])
            print(f"{path}: {len(men)} men, {hidden} never seen, {len(waves[name][-1])} at {several}")
        if until["off"] != until["on"]:
            wrong += 1
            print(f"  DIFFERENT\n    off {until['off']}\n    on  {until['on']}")
    print("\nticks from appearance, least / median / most over the seeds")
    for i in range(max(len(w) for w in waves["off"])):
        for what in ("step", "shot", "hit"):
            print(f"  man {i + 1} first {what}: " + "; ".join(
                f"{name} {spread([w[i][what] for w in waves[name] if len(w) > i])}" for name in ("off", "on")))
    # Seconds at 30 ticks after the wave appears, the health of each seed in order. A run that has ended counts as 0.
    print("\nhealth of the player, median and all seeds")
    for after in range(0, args.health * 30 + 1, 60):
        cells = []
        for name in ("off", "on"):
            row = []
            for wave, health in zip(waves[name], lives[name]):
                known = [f for f in health if f <= wave[0]["seen"] + after]
                ended = known and max(known) < wave[0]["seen"] + after
                row.append(0 if ended or not known else health[max(known)])
            cells.append(f"{name} {statistics.median(row):5g} {row}")
        print(f"  {after / 30:4.0f} s  " + "  ".join(cells))
    print(f"\n{len(args.off) - wrong} of {len(args.off)} pairs have the same men, ticks and places")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
