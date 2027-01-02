#!/usr/bin/env python3
"""Do the policemen hit the player as often, as soon and as hard as on the PC?

  python3 tools/pc_oracle/hit_share.py --pc PC/of-s*.csv --ours RUN/of.s*.tsv

One file per run on each side. PC: the table of the recorder (X.csv) with the record of the men (X.csv.bots). Ours: the
table of me_auto_player (X.tsv) with X.tsv.ticks.csv (ME_ROUTE_TICKS=1) and X.census.tsv (ME_CENSUS=X.census.tsv).

First life only: the rounds of the rifle and patrol policemen from the first one to her death, and the losses of health
that are not a blow. A comparison has a meaning only when both players walk the same line at the same time, so that is
checked first, up to the first hit. The usual causes when it fails: ME_ROUTE_PC_STICK=1 not set, or another wait before
she starts to run (the first policemen see her at another moment).

Exit code: 0 inside the PC, 1 outside, 2 not comparable."""
import argparse
import csv
import glob
import itertools
import math
import statistics
import sys

BLOW = 25                 # a punch, also inside the loss of a tick with a bullet
START_TICKS = 3           # she has to start to run at the same tick
LINE_UNITS = 100          # the widest distance between the two lines
SHOOTERS = ("Assault", "PatrolCop")


def fisher(a, b, c, d):
    """Two-sided exact test of the table a b / c d."""
    def weight(x):
        return math.exp(sum(math.lgamma(n + 1) for n in (a + b, c + d, a + c, b + d))
                        - sum(math.lgamma(n + 1) for n in (a + b + c + d, x, a + b - x, a + c - x, d - a + x)))
    seen = weight(a)
    return min(1.0, sum(weight(x) for x in range(max(0, a - d), min(a + b, a + c) + 1) if weight(x) <= seen * (1 + 1e-9)))


def rank_test(a, b):
    """Two-sided exact rank test. Many runs: the normal approximation."""
    values = a + b
    order = sorted(values)
    ranks = [order.index(v) + (order.count(v) - 1) / 2 for v in values]
    mean = sum(ranks) * len(a) / len(values)
    far = abs(sum(ranks[:len(a)]) - mean)
    if math.comb(len(values), len(a)) > 200000:
        n = len(values)
        spread = math.sqrt(len(a) * len(b) / (n * (n - 1)) * sum((r - sum(ranks) / n) ** 2 for r in ranks))
        return math.erfc(far / spread / math.sqrt(2)) if spread else 1.0
    picks = [abs(sum(ranks[i] for i in pick) - mean) >= far - 1e-9 for pick in itertools.combinations(range(len(values)), len(a))]
    return sum(picks) / len(picks)


def rows(path):
    with open(path, encoding="utf-8", errors="replace") as file:
        for line in file:
            yield line.rstrip("\n").split("\t")


def pc_men(path):
    rounds, health, held = [], [], {}
    for c in rows(path + ".bots"):
        if c[0] == "P":
            health.append((int(c[1]), int(float(c[5]))))
        elif c[0] == "B" and len(c) > 25 and any(kind in c[2] for kind in SHOOTERS) and c[21].lstrip("-").isdigit():
            before, now = held.get(c[2]), int(c[21])
            if before is not None and 0 < before - now < 6:
                rounds.append((int(c[1]), before - now))
            held[c[2]] = now
    return rounds, health


def our_men(path):
    rounds, health = [], []
    for c in rows(path.removesuffix(".tsv") + ".census.tsv"):
        if c[0] == "S" and any(kind in c[2] for kind in SHOOTERS):
            rounds.append((int(c[1]) - 2, int(c[4])))  # counted every 5 ticks: the middle of the window
        elif c[0] == "H":
            health.append((int(c[1]), int(c[3])))
    return rounds, health


def line_of(path, tick):
    with open(path, encoding="utf-8-sig") as file:
        return {int(r[tick]): tuple(float(r[k]) for k in ("loc_x", "loc_y", "loc_z", "vel_x", "vel_y"))
                for r in csv.DictReader(file) if r["loc_x"]}


def first_life(rounds, health):
    """First round, rounds fired, hits as (tick, points), tick of death."""
    if not rounds:
        return None
    start, before, hits, dead = rounds[0][0], None, [], None
    for tick, now in health:
        if before is not None and now < before and tick >= start - 3:
            lost = before - now
            if lost != BLOW:
                hits.append((tick, lost - BLOW if lost in (41, 42) else lost))
            if now <= 0:
                dead = tick
                break
        before = now
    return start, sum(n for tick, n in rounds if tick <= (dead or math.inf)), hits, dead


def start_of(line):
    return next((t for t in sorted(line) if math.hypot(line[t][3], line[t][4]) > 50), None)


def same_line(ours, pc, until):
    """Why the two players cannot be compared, or nothing."""
    a, b = start_of(ours), start_of(pc)
    if a is None or b is None or abs(a - b) > START_TICKS:
        return f"she starts to run at tick {a}, on the PC at {b}"
    shared = [t for t in pc if t in ours and t < until]
    if not shared:
        return "the two records share no tick"
    worst = max(shared, key=lambda t: math.dist(ours[t][:3], pc[t][:3]))
    far = math.dist(ours[worst][:3], pc[worst][:3])
    return f"she is {far:.0f} units from the line of the PC at tick {worst}" if far > LINE_UNITS else ""


def summary(name, runs):
    fired, hit = sum(r[1] for r in runs), sum(len(r[2]) for r in runs)
    first = [r[2][0][0] - r[0] for r in runs if r[2]]
    death = [r[3] - r[0] for r in runs if r[3]]
    spread = lambda v: f"{statistics.median(v):g} ({min(v)}-{max(v)})" if v else "never"
    points = [lost for r in runs for _, lost in r[2]]
    print(f"{name}: {len(runs)} runs, {hit} hits of {fired} rounds = {100 * hit / max(fired, 1):.1f} %, points of a hit {spread(points)}, "
          f"{sum(points) / len(runs):.0f} a life; first round at tick "
          f"{spread([r[0] for r in runs])}; from it to the first hit {spread(first)}, to her death {spread(death)}; "
          f"death at tick {spread([r[3] for r in runs if r[3]])}")
    return fired, hit, first, death


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pc", nargs="+", required=True)
    parser.add_argument("--ours", nargs="+", required=True)
    args = parser.parse_args(argv)
    names = lambda given: sorted({f for pattern in given for f in (glob.glob(pattern) or [pattern])
                                  if not f.endswith((".census.tsv", ".ticks.csv"))})
    pc_files, our_files = names(args.pc), names(args.ours)
    pc = [first_life(*pc_men(f)) for f in pc_files]
    ours = [first_life(*our_men(f)) for f in our_files]
    silent = [f for f, run in zip(pc_files + our_files, pc + ours) if run is None]
    if silent:
        print("not comparable: no round fired in " + ", ".join(silent))
        return 2
    until = min((r[2][0][0] for r in pc + ours if r[2]), default=math.inf)
    reference = line_of(pc_files[0], "tick")
    for path in our_files:
        if why := same_line(line_of(path + ".ticks.csv", "frame"), reference, until):
            print(f"not comparable: {path}: {why}")
            return 2
    a, b = summary("PC", pc), summary("ours", ours)
    verdicts = [("share of hits", fisher(b[1], b[0] - b[1], a[1], a[0] - a[1]), True)]
    for name, mine, theirs in (("first hit", b[2], a[2]), ("death", b[3], a[3])):
        if mine and theirs:
            verdicts.append((name, rank_test(mine, theirs), min(theirs) <= statistics.median(mine) <= max(theirs)))
        elif bool(mine) != bool(theirs):
            verdicts.append((name, 0.0, False))
    good = True
    for name, chance, within in verdicts:
        fine = chance > .05 and within
        good &= fine
        print(f"  {name}: p {chance:.2f}{'' if within else ', our median is outside the runs of the PC'}: {'inside' if fine else 'OUTSIDE'}")
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
