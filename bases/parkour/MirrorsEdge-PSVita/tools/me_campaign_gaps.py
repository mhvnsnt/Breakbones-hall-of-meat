#!/usr/bin/env python3
"""What each story chapter needs that the engine does not have yet.

    python tools/me_campaign_gaps.py MAPS_DIR DATA_ROOT ALC3_DIR ME_GAPS [--out DIR]

MAPS_DIR is TdGame/CookedPC/Maps, DATA_ROOT and ALC3_DIR the expanded boot packages and the
tutorial collision (as for me_world), ME_GAPS the host tool of the same name. Two lists come out, for each chapter in story order:

  natives.tsv  native functions without an implementation, called by the classes of the chapter
  actions.tsv  Kismet actions that no runtime source names and that no script runs

A chapter is ready when it has no line that the chapters before it do not have. Both lists are
static: a line means that the code can be reached, not that it is.
"""
import argparse
import re
import subprocess
import sys
import tempfile
from collections import Counter, defaultdict
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

from me_audit import read_package
from me_chapter_table import describe, persistent_maps

SOURCE = Path(__file__).resolve().parents[1] / "src"


def in_prefab(package, export):
    """A prefab is a pattern of the editor. The level holds its own copies, so what lies inside it is not placed."""
    while export.outer > 0:
        export = package.at(export.outer)
        if package.class_name(export) == "Prefab":
            return True
    return False


def classes(path):
    """Classes of the objects in one map, and the classes that it only names, such as bots to spawn."""
    package = read_package(path)
    count = Counter(package.class_name(e) for e in package.exports if not in_prefab(package, e))
    patterns = {package.class_name(e) for e in package.exports} - set(count)
    for name in package.imports:
        if name not in patterns:
            count.setdefault(name, 0)
    return path.parent.name, count


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("maps", type=Path)
    parser.add_argument("data", type=Path)
    parser.add_argument("collision", type=Path)
    parser.add_argument("tool", type=Path)
    parser.add_argument("--out", type=Path)
    a = parser.parse_args()
    # Only the levels that a persistent map streams: the folders also hold cut content.
    maps = [p.parent / (name + ".me1") for p in persistent_maps(a.maps)
            for name in (p.stem, *describe(p)["sublevels"])]
    chapters = defaultdict(Counter)
    with ProcessPoolExecutor(6) as pool:
        for chapter, count in pool.map(classes, maps, chunksize=8):
            for name, n in count.items():
                chapters[chapter][name] += n
    with tempfile.TemporaryDirectory() as tmp:
        table = Path(tmp) / "classes.tsv"
        table.write_text("".join(f"{c}\t{name}\t{n}\n" for c in sorted(chapters) for name, n in
                                 sorted(chapters[c].items())), encoding="utf-8")
        rows = subprocess.run([a.tool, a.data, a.collision, table], check=True, stdout=subprocess.PIPE, text=True).stdout
    source = "\n".join(p.read_text(encoding="utf-8", errors="ignore") for d in ("core", "vita")
                       for p in sorted((SOURCE / d).rglob("*")) if p.suffix in (".cpp", ".h"))
    named = set(re.findall(r'"(?:\w+\.)?(\w+)"', source))
    natives, actions = defaultdict(dict), defaultdict(dict)
    for row in rows.splitlines():
        cells = row.split("\t")
        if cells[0] == "native":
            _, chapter, native, callers, example = cells
            natives[native][chapter] = f"{callers} {example}"
        elif cells[0] == "action":
            _, chapter, path, objects, scripted = cells
            if int(objects) and scripted == "0" and path.rpartition(".")[2] not in named:
                actions[path][chapter] = objects
    seen = {"native": set(), "action": set()}
    for chapter in sorted(chapters):
        line = [chapter]
        for kind, gaps in (("native", natives), ("action", actions)):
            here = {g for g in gaps if chapter in gaps[g]}
            line.append(f"{kind}s {len(here)}, new {len(here - seen[kind])}")
            seen[kind] |= here
        print("  ".join(line))
    for name, gaps in (("natives", natives), ("actions", actions)):
        text = "".join("\t".join((g, sorted(v)[0], " ".join(sorted(v)), v[sorted(v)[0]])) + "\n"
                       for g, v in sorted(gaps.items(), key=lambda x: (sorted(x[1])[0], x[0])))
        if a.out:
            (a.out / (name + ".tsv")).write_text(f"{name[:-1]}\tfirst\tchapters\tin the first\n" + text, encoding="utf-8")
        else:
            print(f"\n{name}\n{text}", end="")


if __name__ == "__main__":
    sys.exit(main())
