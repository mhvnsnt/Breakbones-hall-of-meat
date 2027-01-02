"""At which starts the PC game called chosen functions.

    python pc_when.py --reports DIR ADDRESS|Class.Function... [--source FILE]

--source takes every address of a C++ table instead, such as the list of missing ticks. One row per
function: starts with a call, calls per second of play in the busiest start, and the starts.
"""
import argparse, csv, re
from pathlib import Path


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reports", type=Path, required=True)
    ap.add_argument("--source", type=Path)
    ap.add_argument("names", nargs="*")
    a = ap.parse_args()
    with open(a.reports / "hidden.tsv", encoding="utf-8") as f:
        name = {}
        for r in csv.DictReader(f, delimiter="\t"):
            name.setdefault(r["address"], f"{r['class']}.{r['name']}")
    wanted = {n.lower() for n in a.names}
    if a.source:
        for cls, function, address in re.findall(r'\{"(\w+)", "(\w+)", 0x([0-9A-Fa-f]+)', a.source.read_text(encoding="utf-8")):
            wanted.add(address.lower())
            name[address.lower()] = f"{cls}.{function}"
    rows, runs = {}, 0
    for path in sorted((a.reports / "pc").glob("*.callsall.csv.calls.tsv")):
        start, runs = path.name.split(".callsall")[0], runs + 1
        with open(path, encoding="utf-8") as f:
            for r in csv.DictReader(f, delimiter="\t"):
                key = r["function"]
                if key in wanted or name.get(key, "").lower() in wanted:
                    row = rows.setdefault(key, {})
                    calls, ticks = row.get(start, (0, 0))
                    row[start] = calls + int(r["playing"]), max(ticks, int(r["ticks"]))
    print(runs, "starts")
    known = {k for k in name if k in wanted or name[k].lower() in wanted}
    for key in sorted(known, key=lambda k: (-len(rows.get(k, {})), name[k])):
        row = {s: n for s, n in rows.get(key, {}).items() if n[0]}
        busy = max((n / max(t, 1) for n, t in row.values()), default=0)
        print(f"{name[key]}\t{key}\t{len(row)} starts\t{busy:.1f} a tick\t{' '.join(s.replace('Escape_p.', 'F:').replace('Edge_p.', 'P:').replace('Tutorial_p.', 'T:') for s in row)}")


if __name__ == "__main__":
    main()
