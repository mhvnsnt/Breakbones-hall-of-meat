"""Record the body of Faith and of policemen on the PC, and two fights with other draws, in one command.

    python record_pose.py --data DATA/pc-oracle --out DIR [--first] [--list]

--first makes one recording only, sp01b_pose_move.tape: read it with pose_table.py before the rest.
Each recording is made once, so the command may be stopped and started. Each run gives way to a person who wants
to play. The recorder build is DATA/pc-oracle/bin-pose (branch me/pose-recorder: pose.inl, ORACLE_SEED).
"""
import argparse
import hashlib
import json
import os
import sys
import time
from pathlib import Path
from types import SimpleNamespace

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE.parent), str(HERE)]
import launch  # noqa: E402
import manifest  # noqa: E402

TAPES = HERE / "tapes"
FIGHTS, SEEDS, SECONDS = ("Office_AfterCS", "Chase"), range(2, 9), 20


def plan():
    """[(name, map, checkpoint, tape text, seed)]; the first one is the test of the recorder."""
    read = lambda name: (TAPES / name).read_text(encoding="utf-8")  # noqa: E731
    stand = lambda name, extra: f"ready r 900 20\n{extra}census {name} 6 20000\nticks stay {SECONDS * 30} 0 0\n"  # noqa: E731
    out = [("Chase.move", "Escape_p", "Chase", read("sp01b_pose_move.tape"), 1),
           ("Office_AfterCS.arm", "Escape_p", "Office_AfterCS", read("sp01b_pose_rifle.tape"), 1),
           ("Office_AfterCS.stand", "Escape_p", "Office_AfterCS", stand("Office_AfterCS.stand", "pose Office_AfterCS.stand 2\n"), 1)]
    for seed in SEEDS:
        for point in FIGHTS:
            name = f"Escape_p.{point}.seed{seed}"
            out.append((name, "Escape_p", point, stand(name, ""), seed))
    return out


def missing(out, name):
    path = out / f"{name}.manifest.json"
    if not path.is_file():
        return True
    row = json.loads(path.read_text(encoding="utf-8"))
    return "seed" not in row or row.get("exit") not in (0, 82, 83)  # 83: a step of the tape was refused, the log names it


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--bin", default="bin-pose")
    ap.add_argument("--priority", choices=tuple(launch.PRIORITY), default="above")
    ap.add_argument("--first", action="store_true")
    ap.add_argument("--list", action="store_true")
    a = ap.parse_args()
    data, out = a.data.resolve(), a.out.resolve()
    if not (data / a.bin / "recorder.dll").is_file():
        sys.exit(f"missing: {data / a.bin / 'recorder.dll'}")
    items = plan()[:1] if a.first else plan()
    todo = [i for i in items if missing(out, i[0])]
    for item in items:
        print(f"{'to do' if item in todo else 'done '} {item[1]}:{item[2]} -> {item[0]}, seed {item[4]}")
    if a.list:
        return 0
    import census
    census.low_priority()
    out.mkdir(parents=True, exist_ok=True)
    failed = 0
    for name, level, point, text, seed in todo:
        tape = out / f"{name}.tape"
        tape.write_text(text, encoding="utf-8", newline="\n")
        os.environ["ORACLE_SEED"] = str(seed)
        began = time.time()
        r, said = census.play(SimpleNamespace(data=data, bin=a.bin, mode="d3d", out=out, physx="on", priority=a.priority), name, tape, level, point)
        path = manifest.path_of(out / f"{name}.csv")
        good = path.is_file()
        if good:
            row, log = json.loads(path.read_text(encoding="utf-8")), out / f"{name}.log"
            good = f"-> {seed}\n" in log.read_text(encoding="utf-8", errors="replace")  # the recorder says which seed it gave
            if good:
                row["seed"] = seed
            pose = out / f"{name}.pose.tsv"
            if pose.is_file():
                row["files"][pose.name] = hashlib.sha256(pose.read_bytes()).hexdigest()
            path.write_text(json.dumps(row, indent=1), encoding="utf-8")
        good = good and not missing(out, name)
        failed += not good
        print(f"{name}: exit {r.returncode}, {time.time() - began:.0f} s, {'recorded' if good else 'NOT RECORDED'}", flush=True)
        if not good:
            print(said[-800:], flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
