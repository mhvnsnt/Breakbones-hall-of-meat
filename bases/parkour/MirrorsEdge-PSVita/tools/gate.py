#!/usr/bin/env python3
"""One command for every gate of a game. The game file holds the names; this tool holds none.

    gate.py list   --game games/G.json [--src TREE] [--out expected.tsv]
    gate.py commit --game games/G.json --config CONFIG.json [--work DIR] [--src TREE]
    gate.py needs  --game games/G.json --data DATA [--parent REV] [--src TREE]
    gate.py play   --game games/G.json --build DIR --data DIR --stage DIR --cook KEY --out RUN [--src TREE]
    gate.py night  --game games/G.json --run RUN --pc DIR --cook KEY [--src TREE] [--commit SHA] [--recordings DIR...] [--data DATA]
    gate.py proofs --game games/G.json [--data DATA]
    gate.py merge  --game games/G.json --data DATA --parent REV [--src TREE]

`list` writes what a build must prove, before anything runs. `commit` compares the outputs of a built
work folder with that list. `needs` compares the sources with the table of what the game asks of the engine, without a
build: every merge runs it, with the head it goes on top of as --parent. `play` makes the runs of a night and stamps them, `night` judges them. `proofs` replays the kept samples of tests/fixtures and of DATA/gates/fixtures: every check must
go red again on its known fault; `night` does it too. `merge` is what a merge must pass: the needs, no commit that
changes a checker together with what it expects, and the proofs. Exit code 0 is green, 1 is red with the reason codes, 2 is an input error.
Grey means not run, unknown or unproved: it is printed, and it is never green.
"""
import argparse
import json
import subprocess
import sys
from pathlib import Path

from gates import commit, needs, plan, proofs, rules, scenes

ROOT = Path(__file__).resolve().parents[1]


def load(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def head(src):
    done = subprocess.run(["git", "-C", str(src), "rev-parse", "HEAD"], capture_output=True, text=True)
    return done.stdout.strip() or "unknown"


def do_list(a):
    rows = plan.make(a.src, load(a.game))
    plan.write(a.out, rows, head(a.src))
    print(f"{len(rows)} items planned in {a.out}")
    return 0


def do_commit(a):
    config = load(a.config)
    work = a.work or Path(config["work"]).expanduser()
    verdict = commit.check(load(a.game), work, a.src or work / "src", config)
    if "needs" in config:
        verdict.merge(needs.from_config(config, load(a.game), a.src or work / "src"))
    verdict.show()
    other = ROOT / "tools/gate_work.py"
    if load(a.game).get("work_counts") and other.is_file():
        code = subprocess.run([sys.executable, str(other), "commit", "--game", str(a.game), "--work", str(work)]).returncode
        return max(verdict.code, code)
    return verdict.code


def do_needs(a):
    verdict = needs.from_config({"needs": {"data": a.data, "parent": a.parent, "parent_receipt": a.parent_receipt}}, load(a.game), a.src)
    verdict.show(limit=a.limit)
    return verdict.code


def do_play(a):
    for name, code in scenes.run(load(a.game), a.src, a.build, a.data, a.stage, a.cook, a.out, a.jobs):
        print(f"{name}: player exit {code}")
    return 0


def prove(a):
    return proofs.check(load(a.game), [ROOT / "tests/fixtures", *([a.data / "gates/fixtures"] if a.data else [])], a.data)


def do_proofs(a):
    verdict = prove(a)
    verdict.show()
    return verdict.code


def do_merge(a):
    verdict = needs.from_config({"needs": {"data": a.data, "parent": a.parent}}, load(a.game), a.src)
    verdict.merge(rules.check(a.src, a.parent))
    verdict.merge(prove(a))
    verdict.show(limit=a.limit)
    return verdict.code


def do_night(a):
    verdict = scenes.check(load(a.game), a.run_dir, a.pc, a.commit or head(a.src), a.cook, a.src, a.recordings)
    if not a.no_proofs:
        verdict.merge(prove(a))
    verdict.show()
    return verdict.code


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    mode = ap.add_subparsers(dest="mode", required=True)
    p = mode.add_parser("list")
    p.add_argument("--src", type=Path, default=ROOT)
    p.add_argument("--out", type=Path, default=Path("expected.tsv"))
    p.set_defaults(run=do_list)
    p = mode.add_parser("commit")
    p.add_argument("--config", type=Path, required=True)
    p.add_argument("--work", type=Path)
    p.add_argument("--src", type=Path)
    p.set_defaults(run=do_commit)
    p = mode.add_parser("needs")
    p.add_argument("--data", type=Path, required=True, help="the folder that holds needs/ and reports/")
    p.add_argument("--parent", help="the commit that this one goes on top of")
    p.add_argument("--parent-receipt", help="receipt.json of the parent, when it is a release: what it accepted by name is asked again")
    p.add_argument("--src", type=Path, default=ROOT)
    p.add_argument("--limit", type=int, default=5, help="grey items to print of each kind; needs/joined.tsv holds all")
    p.set_defaults(run=do_needs)
    p = mode.add_parser("play")
    p.add_argument("--src", type=Path, default=ROOT)
    for name in ("--build", "--data", "--stage", "--out"):
        p.add_argument(name, type=Path, required=True)
    p.add_argument("--cook", required=True, help="the key of the cook in --stage")
    p.add_argument("--jobs", type=int, default=2)
    p.set_defaults(run=do_play)
    p = mode.add_parser("night")
    p.add_argument("--src", type=Path, default=ROOT)
    p.add_argument("--run", dest="run_dir", type=Path, required=True)
    p.add_argument("--pc", type=Path, required=True, help="tables of the PC game, MAP.CHECKPOINT.census.tsv")
    p.add_argument("--cook", required=True)
    p.add_argument("--commit", help="the candidate; the head of --src when absent")
    p.add_argument("--recordings", type=Path, nargs="*", default=[], help="folders of PC recordings to check for a manifest")
    p.add_argument("--data", type=Path, help="private data; its gates/fixtures are replayed too")
    p.add_argument("--no-proofs", action="store_true", help="judge the run only")
    p.set_defaults(run=do_night)
    p = mode.add_parser("proofs")
    p.add_argument("--data", type=Path)
    p.set_defaults(run=do_proofs)
    p = mode.add_parser("merge")
    p.add_argument("--data", type=Path, required=True)
    p.add_argument("--parent", required=True)
    p.add_argument("--src", type=Path, default=ROOT)
    p.add_argument("--limit", type=int, default=5)
    p.set_defaults(run=do_merge)
    for p in mode.choices.values():
        p.add_argument("--game", type=Path, required=True)
    a = ap.parse_args(argv)
    try:
        return a.run(a)
    except (OSError, ValueError, KeyError) as e:
        print("gate:", repr(e), file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
