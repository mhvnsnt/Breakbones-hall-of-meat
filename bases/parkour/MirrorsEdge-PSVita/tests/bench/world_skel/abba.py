"""Run from the scratch directory with the two host binaries as arguments."""

import math
from pathlib import Path
import subprocess
import sys


def sample(exe, level, mode):
    result = subprocess.run([exe, level, "120", mode], check=True, stdout=subprocess.PIPE, text=True)
    rows = [
        line.split()
        for line in result.stdout.splitlines()
        if line.split() and line.split()[0].isdigit()
    ]
    assert len(rows) == 120 and all(len(r) == 4 for r in rows)
    return rows


def summary(rows):
    ns = sorted(int(r[1]) for r in rows)
    return [ns[math.ceil(q * len(ns)) - 1] for q in (0.5, 0.95, 0.99)]


a, b = sys.argv[1:3]
for level in ["SP01a", "Heat", "Mall"]:
    data = {a: [], b: []}
    for block in range(3):
        for i, exe in enumerate([a, b, b, a]):
            rows = sample(exe, level, "time")
            path = Path(f"{level}-block-{block}-{i}.tsv")
            path.write_text("".join("\t".join(r) + "\n" for r in rows), encoding="utf-8")
            data[exe].extend(rows)
    for exe, rows in data.items():
        print(level, exe, len(rows), *summary(rows), sum(int(r[2]) for r in rows), flush=True)
    assert [r[0] for r in data[a]] == [r[0] for r in data[b]]
    print(
        level,
        "higher allocation counts",
        sum(int(y[2]) > int(x[2]) for x, y in zip(data[a], data[b])),
        flush=True,
    )
