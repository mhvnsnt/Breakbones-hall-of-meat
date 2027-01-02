"""Make every PC recording that a gate needs, with films, sound and PhysX, in one command.

    python record_needed.py --data DATA/pc-oracle --out DIR [--list]

1. The view that the PhysX switch changes: one picture at the plastic strip doors by the lift, with PhysX on
   twice and off once. Without a difference it stops, and nothing else runs.
2. Each start of `night.scenes` and `night.pc_starts` of the game file, three times, 20 s with nobody playing.
A recording that `gate.py night` accepts is not made again, so the command may be stopped and started.
The game runs above normal priority: at a low one, beside builds that take every core, it is stopped at 300 s
before its end; --priority changes that. It gives way to a person who wants to play. The game is heard: its
sound is on. --list starts nothing.
"""
import argparse
import json
import sys
import time
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(Path(__file__).resolve().parent)]
import manifest  # noqa: E402
from gates import scenes  # noqa: E402

RUNS, SECONDS = 3, 20
EACH = 45  # seconds for one run without films; the films of the start are not measured yet


def plan(game):
    """[(kind, map, checkpoint, file name, PhysX)]"""
    night = game["night"]
    level, _, point = night["physx_view"]["start"].partition(".")
    out = [("view", level, point, name, physx) for name, physx in (("view-on", "on"), ("view-again", "on"), ("view-off", "off"))]
    starts = list(dict.fromkeys([s["pc"] for s in night["scenes"]] + night["pc_starts"]))
    for run in range(1, RUNS + 1):  # the first run of every start comes before the second of any
        for start in starts:
            level, _, point = start.partition(".")
            out.append(("start", level, point, start + (f".run{run}" if run > 1 else ""), "on"))
    return out


def folder(out, item):
    return out / "physx" / item[3] if item[0] == "view" else out  # each picture in a folder of its own


def missing(out, item):
    if item[0] == "view":
        return not manifest.path_of(folder(out, item) / f"{item[3]}.csv").is_file()
    return bool(scenes.refusal(out / f"{item[3]}.census.tsv"))


def main():
    import launch  # Only running the recorder needs the Windows APIs.
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--bin", default="bin-census", help="recorder build with the actor table, inside --data")
    ap.add_argument("--game", type=Path, default=ROOT / "games/mirrors-edge.json")
    ap.add_argument("--priority", choices=tuple(launch.PRIORITY), default="above")
    ap.add_argument("--list", action="store_true")
    a = ap.parse_args()
    game = json.loads(a.game.read_text(encoding="utf-8"))
    data, out = a.data.resolve(), a.out.resolve()
    for need in (data / a.bin / "inject.exe", data / a.bin / "recorder.dll", data / "docs-template", data / "game/Binaries/MirrorsEdge.exe"):
        if not need.exists():
            sys.exit(f"missing: {need}")
    items, view = plan(game), data / manifest.VIEW
    todo = [i for i in items if (i[0] == "start" or not view.is_file()) and missing(out, i)]
    for item in items:
        print(f"{'to do' if item in todo else 'done '} {item[0]:<5} {item[1]}:{item[2]} -> {item[3]}, PhysX {item[4]}")
    print(f"{len(todo)} runs, about {len(todo) * EACH / 60:.0f} minutes without the films of the start")
    if a.list:
        return 0
    import census
    census.low_priority()
    shot, failed = game["night"]["physx_view"]["shot"], 0
    for item in todo:
        kind, level, point, name, physx = item
        if kind == "start" and not view.is_file():
            on, again, off = (manifest.path_of(folder(out, i) / f"{i[3]}.csv") for i in items if i[0] == "view")
            print("PhysX view:", manifest.prove_view(data, on, again, off), flush=True)
        at = folder(out, item)
        at.mkdir(parents=True, exist_ok=True)
        tape = at / ("view.tape" if kind == "view" else f"{name}.tape")
        tape.write_text(f"ready r 900 20\nshot door {shot}\n" if kind == "view" else
                        f"ready r 900 20\ncensus {name} 6 20000\nticks stay {SECONDS * 30} 0 0\n")
        began = time.time()
        r, said = census.play(SimpleNamespace(data=data, bin=a.bin, mode="d3d", out=at, physx=physx, priority=a.priority), name, tape, level, point)
        bad = missing(out, item)
        failed += bad
        print(f"{name}: exit {r.returncode}, {time.time() - began:.0f} s, {'NOT RECORDED' if bad else 'recorded'}", flush=True)
        if bad:
            print(said[-800:], flush=True)
            if kind == "view":
                return 1
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
