"""Stop on a new material the cook could not translate.

    python cook_check.py <cooked files> --known known.tsv            check
    python cook_check.py <cooked files> --known known.tsv --freeze   rewrite the list

Reads every materials.tsv under the given directory. Exit code 1 means a new
diagnostic, or more draws with a known one. Exit code 2 is an input error.
See README.md.
"""
import argparse
import collections
import re
import sys
import subprocess
from pathlib import Path

HEADER = "# scene\tmaterial\treason\tdraws\n"


def read_cook(root):
    """Returns the scenes found and {(scene, material, reason): draws}."""
    scenes, found = set(), collections.Counter()
    for path in sorted(Path(root).rglob("materials.tsv")):
        scene = path.parent.relative_to(root).as_posix()
        lines = path.read_text(encoding="utf-8").splitlines()
        if not lines or lines[0].split("\t") != ["material", "flags", "texture", "rule"]:
            raise ValueError(f"{path}: not a material report")
        if len(lines) == 1:
            raise ValueError(f"{path}: no material")
        scenes.add(scene)
        for line in lines[1:]:
            fields = line.split("\t")
            if len(fields) != 4:
                raise ValueError(f"{path}: bad row {line!r}")
            for reason in re.split(r"\s*diagnostic=", fields[3])[1:]:
                found[scene, fields[0], reason.strip()] += 1
    if not scenes:
        raise ValueError(f"{root}: no materials.tsv")
    return scenes, found


def read_known(path):
    known = {}
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        if line and not line.startswith("#"):
            scene, material, reason, draws = line.split("\t")
            known[scene, material, reason] = int(draws)
    return known


def compare(scenes, found, known):
    """Returns (red, better), two lists of lines."""
    red = [f"{scene}: no report, but {sum(k[0] == scene for k in known)} known entries"
           for scene in sorted({k[0] for k in known} - scenes)]
    better = []
    for key in sorted(found.keys() | known.keys()):
        if key[0] not in scenes:
            continue
        now, before = found.get(key, 0), known.get(key, 0)
        text = f"{key[0]}: {key[1]}: {key[2]}: {before} -> {now} draws"
        if now > before:
            red.append(text)
        elif now < before:
            better.append(text)
    return red, better


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("cooked", type=Path)
    p.add_argument("--known", type=Path, required=True)
    p.add_argument("--freeze", action="store_true")
    p.add_argument("--sp00", nargs=3, metavar=("DATA", "BASE_SCENE", "REPORT"),
                   help="also check every tutorial slot in COOKED against retail and the old scene")
    a = p.parse_args(argv)
    if a.sp00 and a.freeze:
        p.error("the retail comparison cannot freeze diagnostics")
    regression = False
    if a.sp00:
        data, base, report = a.sp00
        verifier = Path(__file__).parent / "sp00" / "compare.py"
        regression = subprocess.run([sys.executable, verifier, data, base, a.cooked, report]).returncode != 0
    try:
        scenes, found = read_cook(a.cooked)
        if a.freeze:
            rows = ("\t".join(map(str, (*key, n))) + "\n" for key, n in sorted(found.items()))
            a.known.write_text(HEADER + "".join(rows), encoding="utf-8", newline="\n")
            print(f"{len(found)} entries written, {len(scenes)} scenes")
            return 0
        red, better = compare(scenes, found, read_known(a.known))
    except (OSError, ValueError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    for line in better:
        print("better ", line)
    for line in red:
        print("RED    ", line)
    print(f"{len(scenes)} scenes, {len(found)} known or new entries, {len(red)} red, {len(better)} better")
    return 1 if red or regression else 0


if __name__ == "__main__":
    sys.exit(main())
