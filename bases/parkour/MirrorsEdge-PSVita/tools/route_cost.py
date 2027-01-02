#!/usr/bin/env python3
"""Read the tables that me_auto_player writes with ME_ROUTE_COST=1.

  route_cost.py table RUN.cost.tsv [OTHER.cost.tsv ...]   instructions per tick and per section
  route_cost.py same RUN.cost.tsv OTHER.cost.tsv          same actors, script steps and frames?
  route_cost.py stacks BINARY RUN.stacks TICKS [GROUPS]   collision queries per caller
  route_cost.py samples BINARY RUN.samples [DEPTH]        share of the ticks per function
  route_cost.py cache BINARY RUN.cache [PHASE [LINES]]    data cache misses per phase, then per source line of one phase
  route_cost.py lines BINARY RUN.samples FUNCTION         share per source line, for a build with -gline-tables-only

GROUPS is a file of lines "name<TAB>regex". A stack belongs to the first name
that matches one of its functions, outermost function last.
"""
import re
import subprocess
import sys
from collections import Counter, defaultdict
from pathlib import Path

SECTIONS = {
    "Office": lambda r: r["checkpoint"] == "Office_AfterCS" or r["checkpoint"] == "After_Office" and r["zone"] == "3",
    "Avenue": lambda r: r["checkpoint"] == "Avenue",
    "Tunnels": lambda r: r["checkpoint"] == "01bPlaza_Tunnels",
    "Plaza": lambda r: r["checkpoint"] == "Plaza",
    "all": lambda r: True,
}


def rows(path):
    lines = Path(path).read_text().splitlines()
    head = lines[0].split("\t")
    return [dict(zip(head, line.split("\t"))) for line in lines[1:]]


def rank(values, share):
    values = sorted(values)
    return values[min(len(values) - 1, int(share * len(values)))]


def table(paths):
    print("section\trun\tticks\ttick p50\tp95\tmean\tcollision p50\tp95\tmean\tcalls")
    for name, test in SECTIONS.items():
        for path in paths:
            part = [r for r in rows(path) if test(r)]
            if not part:
                continue
            out = [name, Path(path).name.split(".")[0], str(len(part))]
            for key in ("tick", "collision"):
                v = [int(r[key]) / 1e6 for r in part]
                out += [f"{rank(v, .5):.3f}", f"{rank(v, .95):.3f}", f"{sum(v) / len(v):.3f}"]
            out.append(f"{sum(int(r['collision_calls']) for r in part) / len(part):.1f}")
            print("\t".join(out))


def same(a, b):
    a, b = rows(a), rows(b)
    keys = ("frame", "zone", "checkpoint", "steps", "actors", "hash")
    for x, y in zip(a, b):
        if any(x[k] != y[k] for k in keys):
            print("DIFFERENT at", *[f"{k}={x[k]}/{y[k]}" for k in keys])
            return 1
    if len(a) != len(b):
        print("DIFFERENT length", len(a), len(b))
        return 1
    print("same", len(a), "ticks")
    return 0


def stacks(binary, path):
    """All but the first address of a sample are return addresses: name the call before them."""
    lines = Path(path).read_text().splitlines()
    exact = 1 if path.endswith(".samples") else 0
    slide = lines[0].split("\t")[1]
    data = []
    for line in lines[1:]:
        calls, cost, pcs = line.split("\t")
        pcs = pcs.split()
        data.append((int(calls), int(cost), pcs[:exact] + [f"{int(p, 16) - 4:x}" for p in pcs[exact:]]))
    unique = sorted({pc for _, _, pcs in data for pc in pcs})
    names = subprocess.run(["atos", "-o", binary, "-s", "0x" + slide], input="\n".join("0x" + p for p in unique),
                           capture_output=True, text=True, check=True).stdout.splitlines()
    table = {}
    for pc, name in zip(unique, names):
        name = re.sub(r" \(in .*", "", name)
        table[pc] = re.sub(r"amr::|\(anonymous namespace\)::", "", name)
    return [(calls, cost, [table[pc] for pc in pcs]) for calls, cost, pcs in data]


def grouped(binary, path, ticks, groups):
    patterns = [line.split("\t") for line in Path(groups).read_text().splitlines() if line] if groups else []
    sums, chains = defaultdict(lambda: [0, 0]), defaultdict(Counter)
    for calls, cost, names in stacks(binary, path):
        short = [n.split("(")[0] for n in names]
        key = next((name for name, rx in patterns if any(re.search(rx, n) for n in names)), "other")
        sums[key][0] += calls
        sums[key][1] += cost
        chains[key][" < ".join(short[1:7])] += cost
    total = sum(v[1] for v in sums.values())
    print(f"total {total / ticks / 1e6:.3f} M per tick, {sum(v[0] for v in sums.values()) / ticks:.1f} queries")
    for key, (calls, cost) in sorted(sums.items(), key=lambda kv: -kv[1][1]):
        print(f"{key}\t{cost / ticks / 1e6:.4f} M\t{cost / total:.1%}\t{calls / ticks:.2f} queries")
        for chain, part in chains[key].most_common(6):
            print(f"      {part / ticks / 1e6:.4f}  {chain}")


def samples(binary, path, depth):
    data = stacks(binary, path)
    total = sum(d[0] for d in data)
    leaf, inclusive = Counter(), Counter()
    for calls, _, names in data:
        leaf[" < ".join(names[:depth])[:150]] += calls
        for name in set(names):
            inclusive[name[:120]] += calls
    print(total, "samples\n-- self")
    for name, calls in leaf.most_common(45):
        print(f"{calls / total:6.2%}  {name}")
    print("-- inclusive")
    for name, calls in inclusive.most_common(80):
        print(f"{calls / total:6.2%}  {name}")


def lines(binary, path, function):
    rows = Path(path).read_text().splitlines()
    slide, leaf, total = rows[0].split("\t")[1], Counter(), 0
    for row in rows[1:]:
        calls, _, pcs = row.split("\t")
        leaf[pcs.split()[0]] += int(calls)
        total += int(calls)
    pcs = list(leaf)
    text = subprocess.run(["atos", "-i", "-o", binary, "-s", "0x" + slide], input="\n".join("0x" + p for p in pcs) + "\n",
                          capture_output=True, text=True, check=True).stdout
    # Inlined frames come one per line, a blank line ends each address.
    blocks = [b.splitlines() for b in text.strip().split("\n\n")]
    share = Counter()
    for pc, block in zip(pcs, blocks):
        if not any(function in frame for frame in block):
            continue
        outer = next(f for f in reversed(block) if function in f)
        at = re.search(r"\(([^()]*:\d+)\)$", outer)
        inner = re.search(r"\(([^()]*:\d+)\)$", block[0])
        share[(at.group(1) if at else "?", inner.group(1) if inner else "?")] += leaf[pc]
    for (at, inner), calls in share.most_common(60):
        print(f"{calls / total:6.2%}  {at}  {inner}")


def cache(binary, path, phase="collision", count=40):
    """Misses and distinct lines per tick, of every phase and then by function and line of one phase.
    The estimate takes 25 cycles for L1 and 100 more for L2 at 444 MHz."""
    head, *data = [line.split("\t") for line in Path(path).read_text().splitlines()]
    slide, ticks = head[1], int(head[2])
    data = [(row[0], row[1], [int(v) for v in row[2:]]) for row in data]
    ms = lambda v: (v[1] * 25 + v[2] * 100) / 444e3
    phases = defaultdict(lambda: [0, 0, 0, 0])
    for _, name, v in data:
        for i in range(4):
            phases[name][i] += v[i] / ticks
    print("accesses     L1     L2  lines     ms  phase")
    show = lambda v, key: print(f"{v[0]:8.0f} {v[1]:6.0f} {v[2]:6.0f} {v[3]:6.0f} {ms(v):6.3f}  {key}")
    for name, v in sorted(phases.items(), key=lambda x: -x[1][3]):
        show(v, name)
    data = [(pc, v) for pc, name, v in data if name == phase and (v[1] or v[3])]
    text = subprocess.run(["atos", "-i", "-o", binary, "-s", "0x" + slide], input="\n".join("0x" + r[0] for r in data) + "\n",
                          capture_output=True, text=True, check=True).stdout
    where = lambda frame: re.sub(r"\(.*\) \(in .*?\)", "", re.sub(r"amr::|\(anonymous namespace\)::", "", frame))
    lines, functions = defaultdict(lambda: [0, 0, 0, 0]), defaultdict(lambda: [0, 0, 0, 0])
    for (_, v), block in zip(data, (b.splitlines() for b in text.strip().split("\n\n"))):
        inner, outer = where(block[0]), where(block[-1])
        for table, key in ((lines, f"{inner[:90]} < {outer.rsplit('(', 1)[-1][:-1]}"), (functions, outer.rsplit(" (", 1)[0][:90])):
            for i in range(4):
                table[key][i] += v[i] / ticks
    order = (lambda v: -ms(v)) if phase == "collision" else (lambda v: -v[3])
    for title, table, n in (("function", functions, count // 2), ("line", lines, count)):
        print(f"\n{phase} by {title}\naccesses     L1     L2  lines     ms")
        for key, v in sorted(table.items(), key=lambda x: order(x[1]))[:n]:
            show(v, key)


def main(args):
    if args[0] == "table":
        table(args[1:])
    elif args[0] == "cache":
        cache(args[1], args[2], *args[3:4], *map(int, args[4:5]))
    elif args[0] == "same":
        return same(args[1], args[2])
    elif args[0] == "stacks":
        grouped(args[1], args[2], int(args[3]), args[4] if len(args) > 4 else None)
    elif args[0] == "samples":
        samples(args[1], args[2], int(args[3]) if len(args) > 3 else 1)
    elif args[0] == "lines":
        lines(args[1], args[2], args[3])
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]) if len(sys.argv) > 2 else __doc__)
