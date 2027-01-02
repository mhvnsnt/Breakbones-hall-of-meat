#!/usr/bin/env python3
"""Play a chapter to its end on the host, with its level pack and the reading speed of the console, and judge the play.

    python chapter_play.py GAME.json CHAPTER PLAYER DATA STAGE OUT [--forward-hint keep_ours] [--judge | --menus DIR [--stops 1000,2000]]

GAME.json: "packs" / CHAPTER / "play" holds the route, the reading times of the console, the first checkpoint, the one
that the last step reaches, and the seed. DATA and STAGE (the staged folder of the chapter) are those of the package.
OUT gets the route, play.tsv, play.out and play.log (stderr: in one file the two would cut each other's lines). --judge: read an OUT that is there already. --menus: load the real menus and
write the heap of every tick, for tools/menu_memory/menu_table.py. With --stops the play also opens the pause with each
of its pages at these ticks. A pause can change what follows, such as a shot of a guard, so such a play may stop early:
only its pauses count.

The exit code of the player proves nothing here: a death that the route does not plan gives 1. The end is proven when
the last row stands at the last checkpoint with no step left and no fault, no level was waited for, and the display
drew no frame without one of its levels.
"""
import argparse
import csv
import json
import os
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from flight_stream_route import patient  # noqa: E402

CLEAN = ("order_errors", "scripts", "natives", "actions", "streaming", "missing_draws", "hull_sinks", "hull_held")
POOLS = ("elsewhere", "hidden", "reloaded", "waited", "too_big", "frames that lack a level", "held")


def command(info, src, player, data, stage, out, *, forward_hint=None, table=None):
    """(environment, command line) of the play. The doors open later at the speed of the console: every step has twice its time."""
    play = info["play"]
    if table is None:
        table = stage / "chapter.tsv"
    route = out / "patient.route"
    route.write_text(patient((src / play["route"]).read_text(encoding="utf-8")), encoding="utf-8", newline="\n")
    env = {k: v for k, v in os.environ.items() if not k.startswith(("ME_", "AMR_")) or k in ("ME_GC",)}
    env.update(AMR_STREAM_UNITS="8192", AMR_TRACE_ARRIVALS="1", ME_ROUTE_SEED=str(play["seed"]), ME_LEVEL_PACK=str(stage / "levels.vlp"),
               ME_STREAM_CONSOLE=str(src / play["console"]))
    # A level can finish by opening a scene that returns to the title. The play
    # uses the menus of the base release and keeps the normal hull checks.
    if play.get("menus") and env.get("BASE"):
        env["ME_ROUTE_MENUS"] = str(Path(env["BASE"]) / "stage/out/menus")
    if forward_hint:
        env["ME_FORWARD_HINT"] = forward_hint
    chapters = ["--chapters", table, "--chapter", info["id"]] if table.is_file() else []
    return env, [player, *chapters, data, stage, route, out / "play.tsv", play["from"]]


def faults(out, end, unmeasured=("missing_draws",)):
    table = out / "play.tsv"
    text = "\n".join(f.read_text(encoding="utf-8", errors="replace") for f in (out / "play.out", out / "play.log") if f.is_file())
    rows = []
    if table.is_file():
        with open(table, encoding="utf-8", newline="") as f:
            rows = list(csv.DictReader(f, delimiter="\t"))
    if not rows:
        return ["the play wrote no table: " + (text.strip().splitlines() or ["no log"])[-1][:200]]
    last, found = rows[-1], []
    # With the real menus the menus take the order to open the next chapter, and the last step of the route never hears it.
    ordered = re.search(r"^order\t\d+\tgo \d+ map ", text, re.M)
    if last.get("checkpoint") != end or (last.get("line") != "0" and not ordered):
        found.append(f"the play stopped at {last.get('checkpoint')}, line {last.get('line')} of the route, not at {end} with every step done")
    # -1: this play does not count it. A play without a picture has no missing draws.
    found += [f"{name} = {last.get(name)}" for name in CLEAN if last.get(name) not in (("0", "-1") if name in unmeasured else ("0",))]
    waits = text.count("level wait begins")
    if waits:
        found.append(f"the game waited {waits} times for a level")
    pools = re.findall(r"display pools:.*", text)
    if not pools or not all(re.search(rf"\b{name}=0\b", pools[-1]) for name in POOLS):
        found.append((pools or ["no line of the display pools"])[-1])
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("game", type=Path)
    parser.add_argument("chapter")
    for name in ("player", "data", "stage", "out"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--forward-hint", choices=["keep_ours"], help="Opt in to the alternate stick rule for this play")
    parser.add_argument("--judge", action="store_true")
    parser.add_argument("--menus", type=Path)
    parser.add_argument("--stops", default="")
    a = parser.parse_args()
    info = json.loads(a.game.read_text(encoding="utf-8"))["packs"][a.chapter]
    a.out.mkdir(parents=True, exist_ok=True)
    if not a.judge:
        for name in ("play.tsv", "play.out", "play.log"):
            (a.out / name).unlink(missing_ok=True)
        env, line = command(info, a.game.resolve().parents[1], a.player, a.data, a.stage, a.out, forward_hint=a.forward_hint)
        if a.menus:  # the last stop comes after the end: the route is played whole
            env.update(ME_GC="indexed", ME_ROUTE_HEAP="1", ME_ROUTE_PAUSE_REFUSED="1", ME_ROUTE_PAUSE=(a.stops and a.stops + ",") + "999999", ME_ROUTE_MENUS=str(a.menus))
        with open(a.out / "play.out", "wb") as text, open(a.out / "play.log", "wb") as log:
            code = subprocess.run(line, env=env, stdout=text, stderr=log).returncode
        print(f"the player left with {code}")
    if a.stops:
        ticks = set(re.findall(r"^pause\t(\d+)\t", (a.out / "play.out").read_text(encoding="utf-8", errors="replace"), re.M))
        print(f"{len(ticks)} of {len(a.stops.split(','))} stops reached")
        return 0 if ticks else 1
    # The heap play leaves the watch of the hulls out, because the watch allocates. The other play has it.
    red = faults(a.out, info["play"]["end"], CLEAN[5:] if a.menus else CLEAN[5:6])
    for line in red:
        print("RED:", line)
    if not red:
        with open(a.out / "play.tsv", encoding="utf-8", newline="") as f:
            last = list(csv.DictReader(f, delimiter="\t"))[-1]
        print(f"GREEN: {a.chapter} from {info['play']['from']} to {last['checkpoint']}, {last['frame']} frames, {last.get('deaths', '?')} deaths")
        for name in CLEAN:
            if last[name] == "-1":
                print(f"NOT MEASURED in this play: {name}")
    return 1 if red else 0


if __name__ == "__main__":
    sys.exit(main())
