#!/usr/bin/env python3
"""Count the objects of every class in the levels of each chapter.

    python tools/difference_finder/chapter_classes.py CHAPTERS.tsv PLAIN_DIR OUT.tsv [--jobs N]

CHAPTERS.tsv comes from me_chapter_table.py, PLAIN_DIR holds the expanded levels (NAME.upk).
Rows: chapter, class, objects. A class that a level only names, such as a policeman to create, has 0 objects.
The same table is the input of the host tool me_gaps, which adds the classes that these can create.
"""
import argparse
import sys
from collections import Counter, defaultdict
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from me_campaign_gaps import classes  # noqa: E402


def levels(table):
    chapter = None
    for line in table.read_text(encoding="utf-8").splitlines():
        cells = line.split("\t")
        if cells[0] == "chapter":
            chapter = cells[1]
            yield chapter, cells[3]
        elif cells[0] == "level":
            yield chapter, cells[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("table", type=Path)
    parser.add_argument("plain", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--jobs", type=int, default=2)
    a = parser.parse_args()
    wanted, missing = [], []
    for chapter, name in levels(a.table):
        path = a.plain / (name + ".upk")
        (wanted if path.exists() else missing).append((chapter, path))
    chapters = defaultdict(Counter)
    with ProcessPoolExecutor(a.jobs) as pool:
        for (chapter, _), (_, count) in zip(wanted, pool.map(classes, [p for _, p in wanted], chunksize=4)):
            for name, n in count.items():
                chapters[chapter][name] += n
    a.out.write_text("".join(f"{c}\t{name}\t{n}\n" for c in sorted(chapters)
                             for name, n in sorted(chapters[c].items())), encoding="utf-8", newline="\n")
    print(f"{len(wanted)} levels, {len(chapters)} chapters, not found: {[p.stem for _, p in missing]}")


if __name__ == "__main__":
    main()
