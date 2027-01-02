"""One untimed warmup pair, then process-isolated ABBA blocks for each UPK."""
import math
from pathlib import Path
import subprocess
import sys


def run(exe, pkg):
    line = subprocess.check_output([exe, pkg], text=True).split()
    values = tuple(map(int, line[1:]))
    assert values[-1] == 0
    return values


def report(rows):
    times = []
    for field in (0, 3):
        elapsed = sorted(row[field] for row in rows)
        times.extend(elapsed[math.ceil(q * len(rows)) - 1] / 1e6 for q in (.50, .95, .99))
    assert len({row[4:] for row in rows}) == 1
    print(*(round(t, 3) for t in times), rows[0][4], rows[0][6], rows[0][7], flush=True)


a, b = sys.argv[1:3]
for pkg in sorted(Path('data').glob('*.upk')):
    for exe in (a, b):
        run(exe, pkg)
    samples = {a: [], b: []}
    with open(str(pkg) + '.tsv', 'w', encoding='utf8') as out:
        for i in range(50):
            for exe in (a, b, b, a):
                row = run(exe, pkg)
                samples[exe].append(row)
                print(i, exe, *row, sep='\t', file=out, flush=True)
    for exe, rows in samples.items():
        print(pkg, exe, end=' ')
        report(rows)
