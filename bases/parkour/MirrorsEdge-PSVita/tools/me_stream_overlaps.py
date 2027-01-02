#!/usr/bin/env python3
"""List the level sets that a story chapter can hold at the same time, from its retail packages.

    python tools/me_stream_overlaps.py MAPS_DIR                      one line per chapter
    python tools/me_stream_overlaps.py MAPS_DIR Escape_p             every set of one chapter
    python tools/me_stream_overlaps.py MAPS_DIR Escape_p --pairs 0+2 2+3 ...
                                                                     also name the levels that no pair covers

MAPS_DIR is TdGame/CookedPC/Maps of the installed game. Each checkpoint starts from its own set. An
exchange is one trigger with the chain of SeqAct_MultiLevelStreaming nodes behind it. It can fire in any
order, as long as half of the levels that it removes are loaded: the player has to stand near it, so an
exchange of a part already left or not yet reached does not count. The walk keeps the set after every node of the chain. A pair is two zone numbers whose
levels the pack may hold together. Streaming volumes are not walked: the tool prints them.
"""
import argparse
from collections import defaultdict, deque
from pathlib import Path

from me_chapter_table import describe, persistent_maps
from me_scene import scalar
from me_sp01_graph import Graph, objects


def exchanges(graph, disk):
    """Root node -> ordered list of (node, is_load, levels)."""
    nodes = graph.of_type("SeqAct_MultiLevelStreaming")
    moves = defaultdict(list)
    for i in nodes:
        names = frozenset(disk[graph.name_of(c["LevelName"]).lower()] for c in graph.structs(graph.nodes[i]["Levels"]))
        for pin in {index for _, _, index in graph.incoming[i]} & {0, 1}:
            moves[i].append((i, pin == 0, names))

    def parents(i):
        seen, queue, found = {i}, deque([i]), set()
        while queue:
            for source, output, _ in graph.incoming[queue.popleft()]:
                if source in seen:
                    continue
                seen.add(source)
                if source in moves:
                    found.add(source)
                else:
                    queue.append(source)
        return found

    above = {i: parents(i) for i in moves}
    chains = {}
    for root in sorted(i for i in moves if not above[i]):
        order, ready = [], deque([root])
        while ready:
            i = ready.popleft()
            order += moves[i]
            ready += sorted(j for j in moves if i in above[j] and all(m[0] != j for m in order))
        chains[root] = order
    return chains


def walk(starts, chains):
    """Every reachable set, with the shortest list of exchanges that leads to it."""
    reached, queue = {}, deque()
    for zone, names in enumerate(starts):
        if names not in reached:
            reached[names] = f"E{zone}"
            queue.append(names)
    while queue:
        names = queue.popleft()
        for root, chain in chains.items():
            removed = frozenset().union(*(levels for _, load, levels in chain if not load))
            if removed and 2 * len(removed & names) < len(removed):
                continue
            now = names
            for node, load, levels in chain:
                now = now | levels if load else now - levels
                if now not in reached:
                    reached[now] = f"{reached[names]} #{root}" + ("" if node == chain[-1][0] else f"..{node}")
                    queue.append(now)
    return reached


def uncovered(names, zones, pairs):
    """Level pairs of one set that no pack pair keeps apart."""
    masks = {n: {i for i, pair in enumerate(pairs) if any(n in zones[z] for z in pair)} for n in names}
    ordered = sorted(names)
    return [(a, b) for i, a in enumerate(ordered) for b in ordered[i + 1:] if not masks[a] & masks[b]]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("maps", type=Path)
    parser.add_argument("chapter", nargs="?")
    parser.add_argument("--pairs", nargs="*", default=[])
    parser.add_argument("--zones", type=Path, help="zone numbers of the runtime: one line per zone, levels by space")
    args = parser.parse_args()
    for path in persistent_maps(args.maps):
        if args.chapter and path.stem != args.chapter:
            continue
        graph = Graph(path, strict=False)
        disk = {p.stem.lower(): p.stem for p in path.parent.glob("*.me1")}
        made = describe(path)
        zones = [frozenset(line.split()) for line in args.zones.read_text().splitlines()] if args.zones else \
            [frozenset(z) for z in made["zones"] + made["other_zones"]]
        chains = exchanges(graph, disk)
        reached = walk(zones, chains)
        late = [r for r, c in chains.items() if [load for _, load, _ in c] != sorted(load for _, load, _ in c)]
        volumes = [i for i in graph.of_type("LevelStreamingVolume") if not scalar(graph.nodes[i], "bDisabled")]
        print(f"{path.stem}: {len(zones)} zones, {len(chains)} exchanges, {len(reached)} sets, "
              f"{len(set(reached) - set(zones))} outside the zones, {len(volumes)} live volumes, "
              f"load before unload: {late}")
        for i in volumes:
            print("  volume", i, *(graph.levels.get(j, "?") for j in objects(graph.nodes[i]["StreamingLevels"])))
        if not args.chapter:
            continue
        for root, chain in chains.items():
            for node, load, levels in chain:
                print(f"  #{root} {'+' if load else '-'}{node}", *sorted(levels))
        pairs = [tuple(map(int, p.split("+"))) for p in args.pairs]
        for names, how in reached.items():
            near = max(range(len(zones)), key=lambda z: (len(zones[z] & names) - len(zones[z] ^ names)))
            print(f"set {how}: {len(names)} levels, near E{near} plus {sorted(names - zones[near])} "
                  f"without {sorted(zones[near] - names)}")
            if pairs:
                missing = uncovered(names, zones, pairs)
                if missing:
                    print("  NOT COVERED", len(missing), *(f"{a}/{b}" for a, b in missing[:6]))


if __name__ == "__main__":
    main()
