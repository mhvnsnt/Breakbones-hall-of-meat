#!/usr/bin/env python3
"""Levels that a skippable film hides, and that the player waits for when he skips it.

    python tools/skipped_film_levels.py CookedPC/Maps/SP02 [...] [--hints FILE] [--tsv OUT]

Reads the Kismet of every map of a chapter (.me1 files) and follows it from each Matinee that may be
skipped, across maps through remote events. Three ways to a load are told apart:

    end    the end of the film asks for the level (the Office of Flight)
    event  an event inside the film asks for it: a skip fires it at once
    start  what starts the film also asks for the level: the film gave it time

`delay` adds the fixed delays on the way. A trailing + means that another Matinee, another level
operation or an unknown wait comes first. --hints names the chapter's stream-ahead file: a level on
its right side is `prepared`.
A listed level can already be loaded at that moment. The graph alone does not say it.
"""
import argparse
import csv
import re
import struct
import sys
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from me_scene import scalar
from me_sp01_graph import Graph, text

LOADS = ("SeqAct_MultiLevelStreaming", "SeqAct_LevelStreaming")
DEPTH = 40


class Tags(dict):
    def __missing__(self, key):
        if key == "StreamingLevels":  # a sublevel lists none
            return bytes(4)
        raise KeyError(key)


class Map(Graph):
    def __init__(self, path):
        super().__init__(path, strict=False)
        self.event = {i: self.name_of(n["EventName"]) for i, n in self.nodes.items()
                      if "EventName" in n and len(n["EventName"]) == 8}

    def tags(self, r):
        return Tags(super().tags(r))

    def links(self, i):
        """Output name, target, input number and delay of each link."""
        for out in self.structs(self.nodes.get(i, {}).get("OutputLinks")):
            wait = struct.unpack("<f", out["ActivateDelay"])[0] if "ActivateDelay" in out else 0.0
            for link in self.structs(out.get("Links")):
                target = scalar(link, "LinkedOp")
                if target:
                    yield text(out["LinkDesc"]), target, scalar(link, "InputLinkIdx") or 0, wait

    def input(self, i, number):
        pins = self.structs(self.nodes.get(i, {}).get("InputLinks"))
        return text(pins[number]["LinkDesc"]) if number < len(pins) else str(number)

    def level_names(self, i):
        node = self.nodes[i]
        if "Levels" in node:
            return [self.name_of(row["LevelName"]) for row in self.structs(node["Levels"]) if "LevelName" in row]
        return [self.name_of(node["LevelName"])] if "LevelName" in node else []


class Chapter:
    def __init__(self, folder):
        self.maps, self.sizes, self.unread = {}, {}, []
        for path in sorted(folder.glob("*.me1")):
            self.sizes[path.stem.casefold()] = path.stat().st_size
            if re.search(r"_LOC_|^TT_", path.stem, re.I):
                continue
            try:
                self.maps[path.stem] = Map(path)
            except Exception as error:
                self.unread.append((path.stem, f"{type(error).__name__}: {error}"))
        self.heard, self.said = defaultdict(list), defaultdict(list)
        for name, graph in self.maps.items():
            for i, event in graph.event.items():
                side = {"SeqEvent_RemoteEvent": self.heard, "SeqAct_ActivateRemoteEvent": self.said}.get(graph.kind[i])
                if side is not None:
                    side[event.casefold()].append((name, i))

    def films(self):
        for name, graph in self.maps.items():
            for i, kind in graph.kind.items():
                if kind == "SeqAct_Interp" and i in graph.nodes and scalar(graph.nodes[i], "bIsSkippable"):
                    yield name, i

    def forward(self, todo, stop=()):
        """Load operations reached from (map, node, input, seconds, open) rows, the soonest way first."""
        seen, found = set(stop), {}
        todo = [(*row, 0) for row in todo]
        while todo:
            todo.sort(key=lambda r: (r[4], r[3]))
            name, i, number, wait, unknown, depth = todo.pop(0)
            graph = self.maps[name]
            kind = graph.kind.get(i, "")
            pin = graph.input(i, number)
            if (name, i, pin) in seen or (name, i) in seen or depth > DEPTH:
                continue
            seen.add((name, i, pin))
            if kind in LOADS and pin.casefold() == "load":
                found.setdefault((name, i), (wait, unknown))
            if kind == "SeqAct_ActivateRemoteEvent":
                for other, j in self.heard[graph.event.get(i, "").casefold()]:
                    todo += [(other, t, n, wait + d, unknown, depth + 1) for _, t, n, d in self.maps[other].links(j)]
            if kind == "SeqAct_Delay":  # the class default is one second
                wait += struct.unpack("<f", graph.nodes[i]["Duration"])[0] if "Duration" in graph.nodes[i] else 1.0
            for out, t, n, d in graph.links(i):
                if kind == "SeqAct_Gate" and pin.casefold() != "in":
                    continue
                # Another film, or a wait whose end the graph does not give.
                later = unknown or kind == "SeqAct_Interp" or kind in LOADS or kind.startswith("SeqAct_WaitFor")
                todo.append((name, t, n, wait + d, later, depth + 1))
        return found

    def roots(self, name, i):
        """The events that can start this film."""
        seen, todo, roots = set(), [(name, i, 0)], set()
        while todo:
            at, node, depth = todo.pop()
            if (at, node) in seen or depth > DEPTH:
                continue
            seen.add((at, node))
            graph = self.maps[at]
            if graph.kind.get(node, "").startswith(("SeqEvent_", "SeqEvt_")):
                said = self.said[graph.event[node].casefold()] if graph.kind[node] == "SeqEvent_RemoteEvent" else []
                if not said:
                    roots.add((at, node))
                todo += [(other, j, depth + 1) for other, j in said]
                continue
            for source, _, _ in graph.incoming[node]:
                if graph.kind.get(source) != "SeqAct_Interp":  # what an earlier film ends is that film's row
                    todo.append((at, source, depth + 1))
        return roots

    def rows(self):
        for name, i in self.films():
            graph = self.maps[name]
            ends, events = [], []
            for out, t, n, d in graph.links(i):
                if out.casefold() in ("aborted", "reversed"):
                    continue
                (ends if out.casefold() == "completed" else events).append((name, t, n, d, False))
            starts = [(at, t, n, d, False) for at, root in self.roots(name, i) for _, t, n, d in self.maps[at].links(root)]
            done = set()
            for how, todo, stop in (("end", ends, ()), ("event", events, ()), ("start", starts, {(name, i)})):
                for (at, op), (wait, unknown) in sorted(self.forward(todo, stop).items(), key=lambda r: r[1][::-1]):
                    if (at, op) in done:
                        continue
                    done.add((at, op))
                    for level in self.maps[at].level_names(op):
                        yield dict(film=f"{name} {graph.describe(i)}", how=how,
                                   delay=f"{wait:.1f}{'+' if unknown else ''}", asked_by=f"{at} #{op}", level=level,
                                   kb=self.sizes.get(level.casefold(), 0) // 1024)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("chapters", nargs="+", type=Path)
    parser.add_argument("--hints", type=Path)
    parser.add_argument("--tsv", type=Path)
    a = parser.parse_args()
    ready = {row.split()[1].casefold() for row in a.hints.read_text(encoding="utf-8").splitlines()
             if len(row.split()) > 1 and row[0] != "#"} if a.hints else set()
    rows, unread = [], 0
    for folder in a.chapters:
        chapter = Chapter(folder)
        unread += len(chapter.unread)
        films = sorted({f"{n} {chapter.maps[n].describe(i)}" for n, i in chapter.films()})
        found = [dict(chapter=folder.name, **row) for row in chapter.rows()]
        for row in found:
            row["prepared"] = "yes" if row["level"].casefold() in ready else "no"
        rows += found
        print(f"== {folder.name}: {len(chapter.maps)} maps, {len(films)} films that may be skipped, "
              f"{len({r['film'] for r in found})} with a load")
        for stem, error in chapter.unread:
            print(f"   NOT READ, the list is not complete: {stem}: {error}")
        groups = defaultdict(list)
        for r in found:
            groups[r["film"], r["how"], r["delay"], r["asked_by"]].append(r)
        for (film, how, delay, by), part in groups.items():
            missing = [r for r in part if r["prepared"] == "no"]
            print(f"{how:5} {delay:>6} s  {film}  <- {by}: {len(part)} levels, {sum(r['kb'] for r in part)} KB, "
                  f"{len(missing)} not prepared")
            print("            " + " ".join(r["level"] for r in part))
        for film in films:
            if film not in {r["film"] for r in found}:
                print(f"none           {film}")
    if a.tsv and rows:
        with a.tsv.open("w", encoding="utf-8", newline="") as out:
            table = csv.DictWriter(out, rows[0].keys(), delimiter="\t", lineterminator="\n")
            table.writeheader()
            table.writerows(rows)
    return 1 if unread else 0


if __name__ == "__main__":
    sys.exit(main())
