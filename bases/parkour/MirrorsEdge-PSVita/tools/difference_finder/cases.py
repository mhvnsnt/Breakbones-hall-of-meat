"""Chapter and place of each case of the topics in group A, from places.tsv.

    python cases.py --reports DIR [--group A]

Writes cases.md in DIR: one table per topic, one row per level and nearest checkpoint.
"""
import argparse
from collections import Counter
from pathlib import Path

import rank


def classes(topic):
    """Classes in the keys; the template of a guard class stands for the factories that make it."""
    for key in topic["keys"].split():
        kind, name = key.split(":", 1)
        if kind in ("class", "action", "kin"):
            yield name
            if name.startswith("TdBotPawn_"):
                yield "AITemplate_" + name.removeprefix("TdBotPawn_")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reports", type=Path, required=True)
    ap.add_argument("--group", default="A")
    a = ap.parse_args()
    places = rank.table(a.reports / "places.tsv")
    ranked = {r["topic"]: r for r in rank.table(a.reports / "ranked.tsv")}
    with open(a.reports / "cases.md", "w", encoding="utf-8", newline="\n") as f:
        for t in sorted(rank.table(rank.HERE / "topics.tsv"), key=lambda t: int(ranked[t["topic"]]["rank"])):
            if t["group"] != a.group:
                continue
            wanted = set(classes(t))
            rows = Counter((r["chapter"], r["level"], r["checkpoint"], r["class"]) for r in places if r["class"] in wanted)
            r = ranked[t["topic"]]
            f.write(f"\n## {t['topic']} ({r['state']}, {r['basis']})\n\n{t['player']}. Chapters: {r['where']}.\n")
            if rows:
                f.write("\n| Chapter | Level | Nearest checkpoint | What | Number |\n|---|---|---|---|---|\n")
                for (chapter, level, point, cls), n in sorted(rows.items()):
                    f.write(f"| {chapter} | {level} | {point or '-'} | {cls} | {n} |\n")
            else:
                f.write("\nNo placed object marks the cases.\n")


if __name__ == "__main__":
    main()
