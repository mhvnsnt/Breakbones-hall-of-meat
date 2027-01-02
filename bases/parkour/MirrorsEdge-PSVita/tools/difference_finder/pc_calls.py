"""Join the counted calls of the PC runs with the state of each hidden function in our engine.

    python pc_calls.py --reports DIR RUN.calls.tsv...

Writes calls.tsv in DIR, one row per hidden function:
  red      the PC calls it, our source names nothing or only a part of what it touches
  compare  the PC calls it and our source names it: only a comparison tells whether both do the same
  unread   the PC calls it and states.tsv does not have it
  grey     no call in these runs. That is "not reached", never "not needed"
Order: red first, then the number of starts with a call, then the calls per second.
"""
import argparse, csv
from collections import Counter, defaultdict
from pathlib import Path

RED = ("absent", "part")


def read(path):
    with open(path, encoding="utf-8") as f:
        return list(csv.DictReader(f, delimiter="\t"))


def join(states, runs, seconds, hidden=None):
    """states: rows of states.tsv; runs: name -> rows of a .calls.tsv."""
    seen = defaultdict(lambda: dict(calls=0, loading=0, starts=set(), objects=Counter(), first=None))
    for name, rows in runs.items():
        for r in rows:
            s = seen[r["function"]]
            s["calls"] += int(r["playing"])
            s["loading"] += int(r["loading"])
            s["objects"][r["class"]] += int(r["playing"]) + int(r["loading"])
            if int(r["playing"]):
                s["starts"].add(name)
            first = int(r["first"])
            s["first"] = first if s["first"] is None else min(s["first"], first)
    out, done = [], set()
    for r in states:
        if r["address"] in done:
            continue
        done.add(r["address"])
        s = seen.get(r["address"])
        group = "grey" if not s else "red" if r["state"] in RED else "compare"
        s = s or dict(calls=0, loading=0, starts=(), objects=Counter(), first="")
        out.append(dict(group=group, state=r["state"], function=f"{r['class']}.{r['name']}", address=r["address"], starts=len(s["starts"]),
                        per_second=round(s["calls"] / seconds, 2) if seconds else 0, loading=s["loading"], first=s["first"],
                        objects=" ".join(c for c, _ in s["objects"].most_common(4)), missing=r["missing"]))
    # Called, and nobody has read it: the class is made by the engine itself, so no level places it.
    for address, s in seen.items():
        if address not in done:
            r = (hidden or {}).get(address, dict(name="?", **{"class": "?"}))
            out.append(dict(group="unread", state="", function=f"{r['class']}.{r['name']}", address=address, starts=len(s["starts"]), per_second=round(s["calls"] / seconds, 2),
                            loading=s["loading"], first=s["first"], objects=" ".join(c for c, _ in s["objects"].most_common(4)), missing=""))
    order = {"unread": .5, "red": 0, "compare": 1, "grey": 2}
    return sorted(out, key=lambda r: (order[r["group"]], -r["starts"], -r["per_second"], r["function"]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reports", type=Path, required=True)
    ap.add_argument("--seconds", type=float, default=20, help="length of each run after the start")
    ap.add_argument("runs", nargs="+", type=Path)
    a = ap.parse_args()
    rows = join(read(a.reports / "states.tsv"), {p.name.split(".calls")[0]: read(p) for p in a.runs}, a.seconds * len(a.runs), {r["address"]: r for r in read(a.reports / "hidden.tsv")})
    with open(a.reports / "calls.tsv", "w", encoding="utf-8", newline="\n") as f:
        w = csv.DictWriter(f, rows[0], delimiter="\t", lineterminator="\n")
        w.writeheader()
        w.writerows(rows)
    print(len(a.runs), "runs:", dict(Counter(r["group"] for r in rows)))


if __name__ == "__main__":
    main()
