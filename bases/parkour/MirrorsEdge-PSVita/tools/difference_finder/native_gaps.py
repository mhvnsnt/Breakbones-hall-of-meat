"""List the native ticks and moves of actors and components that the PC executable has and we do not,
from its virtual tables. It replaces a list kept by hand.

    python native_gaps.py --reports DIR [--source FILE]

Reads hidden.tsv, states.tsv and calls.tsv (when there is one). Prints one row per function: class,
function, address, state, calls per second on the PC, names the function touches and src does not.
With --source it compares with a table in C++ ({"Class", "Function", 0xADDRESS, ...}) and prints
only the differences: + missing there, - not an override of that class, = we name all it touches now.
"""
import argparse, csv, re
from pathlib import Path

SLOTS = ("Tick", "TickSpecial", "performPhysics", "moveToward")


def read(path):
    if not path.exists():
        return []
    with open(path, encoding="utf-8") as f:
        return list(csv.DictReader(f, delimiter="\t"))


def gaps(hidden, states, calls):
    state = {(r["class"], r["name"]): r for r in states}
    rate = {r["address"]: r["per_second"] for r in calls if r["group"] != "grey"}
    for r in hidden:
        s = state.get((r["class"], r["name"]))
        if r["name"] in SLOTS and r["use"] == "play" and r["body"] == "real" and s:
            yield dict(cls=r["class"], function=r["name"], address=r["address"], state=s["state"], rate=rate.get(r["address"], ""), missing=s["missing"])


def compare(rows, source):
    known = {(c, f): int(a, 16) for c, f, a in re.findall(r'\{"(\w+)", "(\w+)", (0x[0-9A-Fa-f]+)', source)}
    ours = {(r["cls"], r["function"]): r for r in rows}
    for key, r in ours.items():
        if key not in known and r["state"] in ("absent", "part"):
            yield "+", r
        elif key in known and r["state"] not in ("absent", "part"):
            yield "=", r
    for (c, f), a in known.items():
        if (c, f) not in ours or int(ours[c, f]["address"], 16) != a:
            yield "-", dict(cls=c, function=f, address=f"{a:08x}", state="", rate="", missing="")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reports", type=Path, required=True)
    ap.add_argument("--source", type=Path)
    a = ap.parse_args()
    rows = sorted(gaps(*(read(a.reports / f"{n}.tsv") for n in ("hidden", "states", "calls"))), key=lambda r: (-float(r["rate"] or 0), r["cls"], r["function"]))
    found = compare(rows, a.source.read_text(encoding="utf-8")) if a.source else ((" ", r) for r in rows if r["state"] in ("absent", "part"))
    for sign, r in found:
        print(f"{sign} {r['cls']}.{r['function']}\t{r['address']}\t{r['state']}\t{r['rate']}\t{r['missing'][:90]}")


if __name__ == "__main__":
    main()
