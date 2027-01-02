#!/usr/bin/env python3
"""Describe every story chapter from its retail packages, and compare with src/core/me_campaign.cpp.

    python tools/me_chapter_table.py MAPS_DIR            print a summary per chapter
    python tools/me_chapter_table.py MAPS_DIR --json F   write the descriptions
    python tools/me_chapter_table.py MAPS_DIR --table F  write them for campaign::add_chapters
    python tools/me_chapter_table.py MAPS_DIR --check    compare with the hand-written chapters, and follow the story

MAPS_DIR is TdGame/CookedPC/Maps of the installed game.
"""
import argparse
import json
import re
import struct
import sys
from collections import defaultdict
from pathlib import Path

from me_audit import read_package
from me_scene import scalar
from me_sp01_graph import Graph, objects, text

SOURCE = Path(__file__).resolve().parents[1] / "src/core/me_campaign.cpp"


def persistent_maps(root):
    """The story maps in order. TT_ maps are time trials and TutorialA0x their copies."""
    return [p for d in sorted(root.glob("SP0*")) for p in sorted(d.glob("*_p.me1")) if not p.name.startswith("TT_")]


def ends_of(graph):
    """Where SeqAct_TdLevelCompleted leads. The last chapter names a map and no checkpoint."""
    nodes = [graph.nodes[i] for i in graph.of_type("SeqAct_TdLevelCompleted")]
    return sorted({(text(n["NextLevelName"]), text(n["NextCheckpointName"]) if "NextCheckpointName" in n else "")
                   for n in nodes if "NextLevelName" in n})


def describe(path):
    graph = Graph(path, strict=False)
    disk = {p.stem.lower(): p.stem for p in path.parent.glob("*.me1")}
    levels = {i: disk[name.lower()] for i, name in graph.levels.items()}
    order = {name: n for n, name in enumerate(levels.values())}

    def ordered(names):
        return sorted(names, key=order.get)

    def level_set(node):
        return frozenset(levels[i] for i in objects(node.get("StreamingLevels", bytes(4))) if i in levels)

    points = sorted(graph.of_type("TdCheckpoint"), key=lambda i: scalar(graph.nodes[i], "CheckpointWeight") or 0)
    # A new game opens zone 0. The default checkpoint of Convoy_p is not the one with the lowest weight.
    first = [level_set(graph.nodes[i]) for i in points if scalar(graph.nodes[i], "DefaultCheckpoint")][:1]
    problems = [f"no descriptor or no WorldInfo entry for {name}" for name in graph.unaccounted]
    zones, checkpoints, default = first, [], None
    for i in points:
        node, wanted = graph.nodes[i], level_set(graph.nodes[i])
        if wanted not in zones:
            zones.append(wanted)
        name = text(node["CheckpointName"])
        if not wanted:
            problems.append(f"checkpoint {name} names no level")
        checkpoints.append(dict(name=name, zone=zones.index(wanted), weight=scalar(node, "CheckpointWeight") or 0))
        if scalar(node, "DefaultCheckpoint"):
            default = default or name
    other = []
    for i in graph.of_type("SeqAct_StreamingZone"):
        wanted = level_set(graph.nodes[i])
        if wanted not in zones and wanted not in other:
            other.append(wanted)
    unload, load = [], []
    for i in graph.of_type("SeqAct_MultiLevelStreaming") + graph.of_type("SeqAct_LevelStreaming"):
        node = graph.nodes[i]
        links = graph.structs(node["Levels"]) if "Levels" in node else [node]
        names = [disk[graph.name_of(c["LevelName"]).lower()] for c in links if "LevelName" in c]
        pins = {index for _, _, index in graph.incoming[i]}
        for pin, group in ((0, load), (1, unload)):
            if pin in pins:
                group.append(dict(node=i, levels=ordered(set(names))))
    volumes = [dict(node=i, levels=ordered(level_set(graph.nodes[i])))
               for i in graph.of_type("LevelStreamingVolume")]
    # A wired group can be requested together even when no restore contains
    # it. Retain groups separately from checkpoint membership and order.
    live = []
    for request in load + volumes:
        group = frozenset(request["levels"])
        if group and group not in live and not any(group <= z for z in zones + other):
            live.append(group)
    # Subway_p, Factory_p and Scraper_p leave their end to a sublevel.
    ends = ends_of(graph) or sorted({e for name in levels.values() if name.endswith("_Spt")
                                     for e in ends_of(Graph(path.with_name(name + ".me1"), strict=False))})
    # SP01 holds two chapters: SP01a and SP01b.
    same = [p.stem for p in persistent_maps(path.parents[1]) if p.parent == path.parent]
    chapter = path.parent.name + ("abcdef"[same.index(path.stem)] if len(same) > 1 else "")
    return dict(id=chapter, persistent=path.stem, problems=problems, folder=path.parent.name, sublevels=list(levels.values()),
                default_checkpoint=default, completion=ends, checkpoints=checkpoints,
                zones=[ordered(z) for z in zones], other_zones=[ordered(z) for z in other],
                unload=unload, load=load, volume=volumes, live=[ordered(z) for z in live],
                unrequested=ordered(set(levels.values()) - set().union(*zones, *other, *live)),
                # Levels that no arrival names: only a script or a volume brings them in.
                outside=ordered(set(levels.values()) - set().union(*zones, *other)))


def table(made, assets={}, volumes={}):
    """The rows that campaign::add_chapters reads. Zone n is the same as in the description."""
    out = []
    for name, c in made.items():
        zones = c["zones"] + c["other_zones"]
        rows = [("chapter", c["id"], name.removesuffix("_p"), name, len(zones))]
        rows += [("level", level, *(z for z, names in enumerate(zones) if level in names)) for level in c["sublevels"]]
        rows += [("checkpoint", p["name"], p["zone"], p["weight"]) for p in c["checkpoints"]]
        rows.append(("default", c["default_checkpoint"] or c["checkpoints"][0]["name"]))
        rows += [("completion", *end) for end in c["completion"][:1]]
        rows += [("unload", *group["levels"]) for group in c["unload"] if group["levels"]]
        for key in ("load", "volume"):
            rows += [(key, group["node"], *group["levels"]) for group in c.get(key, ()) if group["levels"]]
        rows += [("live", i, *members) for i, members in enumerate(c.get("live", ()))]
        rows += [("asset", a) for a in assets.get(name, ())]
        rows += [("volumes", v) for v in volumes.get(name, ())]
        out += ["\t".join(map(str, row)) + "\n" for row in rows]
    return "".join(out)


def written(source):
    """The chapters of me_campaign.cpp, in the same shape."""
    out = {}
    for body in re.findall(r"\nChapterSpec \w+\(\) \{\n(.*?)\n\}\n", source, re.S):
        body = re.sub(r"//[^\n]*", "", body)
        field = dict(re.findall(r's\.(\w+) = "([^"]*)"', body))
        count = int(re.search(r"populate\(s, (\d+)", body)[1])
        zones, sublevels = [[] for _ in range(count)], []
        for name, where in re.findall(r'\{"([^"]+)", \{([\d, ]*)\}\}', body):
            sublevels.append(name)
            for z in re.findall(r"\d+", where):
                zones[int(z)].append(name)
        points = re.search(r"s\.checkpoints = \{(.*?)\n    \};", body, re.S)[1]
        groups = re.search(r"s\.unload_groups = \{(.*?)\n    \};", body, re.S)[1]
        out[field["persistent"]] = dict(
            sublevels=sublevels, zones=zones, default_checkpoint=field["default_checkpoint"],
            completion=re.search(r's\.completion = \{"([^"]*)", "([^"]*)"\}', body).groups(),
            checkpoints=[(n, int(z), int(o)) for n, z, o in re.findall(r'\{"([^"]+)", (\d+), (\d+)\}', points)],
            unload=[re.findall(r'"([^"]+)"', g) for g in re.findall(r"\{([^{}]*)\}", groups)])
    return out


def compare(made, hand):
    """Differences, as text. Zone numbers may differ: a checkpoint is compared by its set of levels."""
    red = []
    if made["sublevels"] != hand["sublevels"]:
        red.append(f"sublevels: {sorted(set(made['sublevels']) ^ set(hand['sublevels'])) or 'order'}")
    if made["default_checkpoint"] != hand["default_checkpoint"]:
        red.append(f"default checkpoint {made['default_checkpoint']}, written {hand['default_checkpoint']}")
    if hand["completion"] not in made["completion"]:
        red.append(f"completion {made['completion']}, written {hand['completion']}")
    ours = {c["name"]: c for c in made["checkpoints"]}
    theirs = {name: (zone, weight) for name, zone, weight in hand["checkpoints"]}
    for name in sorted(ours.keys() ^ theirs.keys()):
        red.append(f"checkpoint {name} only {'generated' if name in ours else 'written'}")
    for name in ours.keys() & theirs.keys():
        a, b = set(made["zones"][ours[name]["zone"]]), set(hand["zones"][theirs[name][0]])
        if a != b:
            red.append(f"checkpoint {name}: levels {sorted(a ^ b)}")
        if ours[name]["weight"] != theirs[name][1]:
            red.append(f"checkpoint {name}: weight {ours[name]['weight']}, written {theirs[name][1]}")
    a = {frozenset(g["levels"]) for g in made["unload"]}
    b = {frozenset(g) for g in hand["unload"]}
    red += [f"unload group only generated: {sorted(g)}" for g in a - b]
    red += [f"unload group only written: {sorted(g)}" for g in b - a]
    return red


def chain(made):
    """What is wrong with the way from one chapter to the next. The actions do not keep the letters of the maps."""
    red, maps = [], {name.lower(): c for name, c in made.items()}
    story = [name for name, c in made.items() if c["folder"] != "SP00"]  # the training has no end of its own
    for name, following in zip(story, story[1:] + ["tdmainmenu"]):
        ends = made[name]["completion"]
        if len(ends) != 1:
            red.append(f"{name}: {len(ends)} ends in the chapter, expected one")
            continue
        (target, point), = ends
        if target.lower() != following.lower():
            red.append(f"{name}: leads to {target}, expected {following}")
        elif following in made and point.lower() not in {p["name"].lower() for p in maps[target.lower()]["checkpoints"]}:
            red.append(f"{name}: {target} has no checkpoint {point}")
    if len(story) != 10:
        red.append(f"{len(story)} chapters after the training, expected 10")
    return red


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("maps", type=Path)
    parser.add_argument("--json", type=Path)
    parser.add_argument("--table", type=Path)
    parser.add_argument("--check", action="store_true")
    a = parser.parse_args()
    made = {}
    for path in persistent_maps(a.maps):
        try:
            made[path.stem] = describe(path)
        except Exception as e:  # a survey names every chapter it cannot read
            print(f"{path.parent.name} {path.stem}: cannot describe, {type(e).__name__} {e}")
    for name, c in made.items():
        print(f"{c['folder']} {name}: {len(c['sublevels'])} levels, {len(c['checkpoints'])} checkpoints in "
              f"{len(c['zones'])} zones + {len(c['other_zones'])}, unload {len(c['unload'])}, load {len(c['load'])}, "
              f"outside {len(c['outside'])}, ends {c['completion']}"
              + "".join(f"\n  problem: {p}" for p in c["problems"]))
    if a.json:
        a.json.write_text(json.dumps(made, indent=1), encoding="utf-8")
    if a.table:
        a.table.write_text(table({n: c for n, c in made.items() if c["checkpoints"]}), encoding="utf-8", newline="\n")
    if a.check:
        bad = 0
        for name, hand in written(SOURCE.read_text(encoding="utf-8")).items():
            red = compare(made[name], hand) if name in made else ["not described"]
            bad += len(red)
            print(name, "same" if not red else "")
            print("".join(f"  {r}\n" for r in red), end="")
        red = chain(made)
        print("the story goes from chapter to chapter" if not red else "\n".join(red))
        return bool(bad or red)


if __name__ == "__main__":
    sys.exit(main())
