#!/usr/bin/env python3
"""Start every checkpoint of the story on the PC, let it live, and list what the engine lacks.

    python tools/me_campaign_lives.py DATA WORK TABLE PLAYER [CHAPTER...] [--seconds N] [--jobs N] [--out DIR]

WORK and TABLE come from me_campaign_survey.py (WORK, and chapters.tsv), PLAYER is the host tool
me_campaign_play. The player stands still, so this finds what starts by itself: scripts of the
checkpoint, enemies, sounds, opening cutscenes. What the player must trigger is not covered.

DIR gets lives.tsv (chapter, checkpoint, kind, text, times) and lives.txt, a summary with the most
frequent problems first and the first checkpoint of each.
"""
import argparse
import subprocess
import sys
import time
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def points(table):
    chapter = None
    for line in table.read_text(encoding="utf-8").splitlines():
        cells = line.split("\t")
        if cells[0] == "chapter":
            chapter = cells
        elif cells[0] == "checkpoint":
            yield chapter[1], chapter[3], cells[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("data", type=Path)
    parser.add_argument("work", type=Path)
    parser.add_argument("table", type=Path)
    parser.add_argument("player", type=Path)
    parser.add_argument("chapters", nargs="*", help="names of persistent maps, all by default")
    parser.add_argument("--seconds", type=int, default=60)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--out", type=Path)
    a = parser.parse_args()

    def play(at):
        chapter, name, point = at
        begin = time.monotonic()
        log = a.work / name / f"play-{point.replace('/', '_')}.log"
        with log.open("wb") as err:
            try:
                run = subprocess.run([a.player, a.data, a.work / name, a.table, chapter, point, str(a.seconds)],
                                     stdout=subprocess.PIPE, stderr=err, timeout=900)
                code, out = run.returncode, run.stdout.decode("utf-8", "replace")
            except subprocess.TimeoutExpired as e:
                code, out = -1, (e.stdout or b"").decode("utf-8", "replace") + "stopped\tno end after 15 minutes\t1\n"
        rows = [cells for cells in (line.split("\t") for line in out.splitlines()) if len(cells) == 3]
        if code and not any(r[0] == "stopped" for r in rows):
            rows.append(["stopped", f"exit code {code}", "1"])
        print(f"{chapter} {point}: {'stopped' if code else 'alive'}, {len(rows)} rows, {time.monotonic() - begin:.0f} s", flush=True)
        return at, rows

    todo = [p for p in points(a.table) if not a.chapters or p[1] in a.chapters]
    with ThreadPoolExecutor(a.jobs) as pool:
        results = list(pool.map(play, todo))
    out = a.out or a.work
    with (out / "lives.tsv").open("w", encoding="utf-8", newline="\n") as f:
        f.write("chapter\tcheckpoint\tkind\ttext\ttimes\n")
        f.writelines("\t".join((chapter, point, *row)) + "\n" for (chapter, _, point), rows in results for row in rows)
    where, chapters = defaultdict(list), defaultdict(lambda: [0, 0])
    for (chapter, _, point), rows in results:
        chapters[chapter][0] += not any(r[0] == "stopped" for r in rows)
        chapters[chapter][1] += 1
        for kind, text, _ in rows:
            where[kind, text].append(f"{chapter} {point}")
    with (out / "lives.txt").open("w", encoding="utf-8", newline="\n") as f:
        for chapter, (alive, count) in chapters.items():
            print(f"{chapter}: {alive} of {count} checkpoints live {a.seconds} s", file=f)
        for kind in ("stopped", "native", "script", "streaming", "kismet"):
            found = sorted(((len(v), k[1], v[0]) for k, v in where.items() if k[0] == kind), key=lambda x: (-x[0], x[1]))
            print(f"\n{kind}: {len(found)}", file=f)
            for n, text, first in found:
                print(f"  {n:4} checkpoints, first {first}: {text[:220]}", file=f)
    print((out / "lives.txt").read_text(encoding="utf-8")[:12000])


if __name__ == "__main__":
    sys.exit(main())
