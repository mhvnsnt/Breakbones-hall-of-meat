#!/usr/bin/env python3
"""Cook chapters in survey mode and list every problem of every zone.

    python tools/me_campaign_survey.py DATA WORK COOKER [CHAPTER...] [--jobs N] [--out DIR]

DATA is the data root (it holds game/), WORK a scratch directory outside the repository, COOKER
the host me_sp01_cook built with LZO. CHAPTER is the name of a persistent map; all by default.
The descriptions are made from the packages, so a chapter needs no line of C++.

Loose packages: the linker names each import that no loaded package has. This tool adds the
package and links again until nothing is missing, and reports the list as the chapter's assets.

DIR gets survey.tsv (zone, level, kind, object, reason), summary.txt and chapters.tsv, the table for
me_sp01_cook --chapters with the assets and the levels that have volumes filled in.
"""
import argparse
import re
import subprocess
import sys
import time
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from me_chapter_table import describe, persistent_maps, table
from me_sp01_graph import prepare_chapter

# The second form is a loose package that a chapter written in C++ asks for.
MISSING = re.compile(r"unresolved import (\w+)\.|^(\w+): expected v536/43")


def rows(path):
    if not path.exists():
        return []
    return [line.split("\t") for line in path.read_text(encoding="utf-8", errors="replace").splitlines()]


class Chapter:
    def __init__(self, args, path):
        self.args, self.name = args, path.stem
        self.dir = args.work / self.name
        self.made = {self.name: describe(path)}
        self.assets, self.sizes = [], {}
        chapter = self.made[self.name]
        self.providers = [f"E{i}" for i in range(len(chapter["zones"]) + len(chapter["other_zones"]))]
        self.providers.extend(f"L{i}" for i in range(len(chapter["live"])))
        self.id = self.made[self.name]["id"]

    def prepare(self):
        prepare_chapter(self.args.data, self.dir, self.name, self.assets)
        (self.dir / "chapter.tsv").write_text(table(self.made, {self.name: self.assets}), encoding="utf-8")

    def cook(self, zone, tasks):
        out = self.dir / f"{zone}.{tasks.partition(',')[0]}.tsv"
        log = out.with_suffix(".log")
        begin = time.monotonic()
        with log.open("wb") as stream:
            code = subprocess.run([self.args.cooker, self.args.data, self.dir, "--chapters", self.dir / "chapter.tsv",
                                   "--chapter", self.id, "--set", zone, "--only", tasks, "--survey", out],
                                  stdout=stream, stderr=subprocess.STDOUT).returncode
        found = rows(out)
        if code:
            last = log.read_text(encoding="utf-8", errors="replace").splitlines()[-1:]
            found.append([f"{self.id} {zone}", self.name, "stopped", str(code), " ".join(last)])
        size = re.search(r"VSC1 vertices=(\d+) triangles=(\d+) draws=(\d+).* arena=(\d+)", log.read_text(errors="replace"))
        if size:
            self.sizes[zone] = tuple(map(int, size.groups()))
        print(f"{self.name} {zone} {tasks}: {len(found)} rows, {time.monotonic() - begin:.0f} s", flush=True)
        return found

    def link(self):
        """Find the loose packages. Linking alone takes a few seconds per zone."""
        self.prepare()
        while True:
            found = [r for zone in self.providers for r in self.cook(zone, "link")]
            new = sorted({name for r in found for m in MISSING.findall(r[-1]) for name in m if name} - set(self.assets))
            stopped = [r for r in found if r[2] == "stopped"]
            if stopped:
                raise SystemExit(f"{self.name}: {stopped[0]}")
            if not new:
                return
            print(f"{self.name}: needs {' '.join(new)}", flush=True)
            self.assets += new
            self.prepare()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("data", type=Path)
    parser.add_argument("work", type=Path)
    parser.add_argument("cooker", type=Path)
    parser.add_argument("chapters", nargs="*")
    parser.add_argument("--jobs", type=int, default=4, help="zones at the same time, about 1 GiB each")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--tasks", default="scene,collision", help="what to cook; collision alone is enough for chapters.tsv")
    a = parser.parse_args()
    maps = [p for p in persistent_maps(a.data / "game/TdGame/CookedPC/Maps") if not a.chapters or p.stem in a.chapters]
    if a.chapters and len(maps) != len(set(a.chapters)):
        parser.error("unknown chapter; expected " + " ".join(p.stem for p in persistent_maps(a.data / "game/TdGame/CookedPC/Maps")))
    out = a.out or a.work
    with ThreadPoolExecutor(a.jobs) as pool:
        chapters = list(pool.map(lambda p: Chapter(a, p), maps))
        list(pool.map(Chapter.link, chapters))
        jobs = [(c, pool.submit(c.cook, zone, a.tasks)) for c in chapters for zone in c.providers]
        found = [(c, r) for c, job in jobs for r in job.result()]
    volumes, problems = defaultdict(set), []
    for c, r in found:
        if r[2] == "volumes":
            volumes[c.name].add(r[1])
        else:
            problems.append(r)
    made = {c.name: c.made[c.name] for c in chapters}
    (out / "chapters.tsv").write_text(
        table(made, {c.name: c.assets for c in chapters},
              {n: [level for level in made[n]["sublevels"] if level in volumes[n]] for n in made}), encoding="utf-8")
    (out / "survey.tsv").write_text("zone\tlevel\tkind\tobject\treason\n" +
                                    "".join("\t".join(r) + "\n" for r in problems), encoding="utf-8")
    with (out / "summary.txt").open("w", encoding="utf-8") as text:
        for c in chapters:
            mine = [r for d, r in found if d is c and r[2] != "volumes"]
            clean = len(c.providers) - len({r[0] for r in mine if r[2] != "material"})
            print(f"{c.id} {c.name}: {clean} of {len(c.providers)} provider sets cook without a problem, "
                  f"assets {' '.join(c.assets) or '-'}", file=text)
            for zone, (vertices, triangles, draws, arena) in sorted(c.sizes.items()):
                print(f"  {zone}: {vertices} vertices, {triangles} triangles, {draws} draws, "
                      f"textures {arena / 2**20:.1f} MiB", file=text)
            # The same object is in several zones. Count it once, and group by reason.
            reasons, example = Counter(), {}
            for zone, level, kind, name, why in {tuple(["", *r[1:]]) for r in mine}:
                key = kind, re.sub(r"[\w./#-]*\d[\w./#-]*|\S+\.\S+", "*", why)
                reasons[key] += 1
                example.setdefault(key, f"{level} {name} {why}")
            for (kind, why), n in reasons.most_common():
                print(f"  {n:5} {kind}: {why[:140]}\n          {example[kind, why][:260]}", file=text)
    print((out / "summary.txt").read_text(encoding="utf-8"))


if __name__ == "__main__":
    sys.exit(main())
