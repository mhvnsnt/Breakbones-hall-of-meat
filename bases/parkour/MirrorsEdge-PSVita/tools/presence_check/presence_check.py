"""Compare what the PC game drew with what a cooked scene can draw.

    python presence_check.py --pc office.drawn.tsv --scene <chapter>/E2/scene <chapter>/E3/scene \
        --characters <chapter>/characters [--reports <dir with *report.txt> ...] \
        [--exceptions known.tsv]

The PC list comes from the `watch` op of tools/pc_oracle. Exit code 1 means an
object the PC shows is missing here, or has a material without its texture.
Exit code 2 is an input error. See README.md.
"""
import argparse
import collections
import csv
import re
import sys
from pathlib import Path

MOVABLE = {"InterpActor", "KActor"}


def table(path):
    with open(path, encoding="utf-8", newline="") as f:
        return list(csv.DictReader(f, delimiter="\t"))


def transparent(row):
    names = row["overrides"].split(",") if row["overrides"] else []
    return bool(names) and all(n.endswith(".M_Transparent") for n in names)


def compare(pc, assets, components, cast, reports):
    """Yields (kind, level, mesh, detail) for every difference."""
    meshes = {r["path"].lower() for r in assets if r["kind"] == "mesh"}
    movers = {r["actor"] for r in components}
    listed = collections.Counter((level, mesh.lower()) for level, mesh in cast)
    cooked = {m.lower() for text in reports for m in re.findall(r"source=(\S+)", text)}
    untextured = {m.lower() for text in reports for m in re.findall(r"^\s*(\S+) -> untextured", text, re.M)}
    shown = collections.defaultdict(set)
    for row in pc:
        # The body only a mirror or another player would see.
        if row["owner_no_see"] == "1" or not row["mesh"] or row["mesh"] == "None" or transparent(row):
            continue
        level, mesh = row["actor"].split(".")[0], row["mesh"]
        if row["actor_class"] in MOVABLE:
            if row["actor"] not in movers:
                yield "missing", level, mesh, row["actor"]
        elif row["component_class"] == "StaticMeshComponent":
            if mesh.lower() not in meshes:
                yield "missing", level, mesh, row["actor"]
        elif row["actor_class"].startswith(("SkeletalMeshActor", "KAsset")):
            shown[level, mesh].add(row["actor"])
        elif mesh.lower() not in cooked:
            yield "missing", level, mesh, row["actor"]
        for material in (row["overrides"] + "," + row["mesh_materials"]).split(","):
            if material.lower() in untextured:
                yield "untextured", level, mesh, material
    for (level, mesh), actors in sorted(shown.items()):
        have = listed[level, mesh.lower()]
        if have < len(actors):
            yield "missing", level, mesh, f"{len(actors)} drawn on PC, {have} listed here"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pc", type=Path, required=True)
    ap.add_argument("--scene", type=Path, nargs="+", required=True, help="the zone, and the next one if the capture streams it in")
    ap.add_argument("--characters", type=Path, required=True)
    ap.add_argument("--reports", type=Path, nargs="*", default=[])
    ap.add_argument("--exceptions", type=Path)
    a = ap.parse_args()
    try:
        pc = table(a.pc)
        assets = [r for s in a.scene for r in table(s / "assets.tsv")]
        components = [r for s in a.scene for r in table(s / "components.tsv")]
        path = a.characters / "cast.list"
        lines = path.read_text(encoding="utf-8").splitlines() if path.exists() else []
        cast = [(c[0], c[3]) for c in (line.split("\t") for line in lines)]
        files = [f for d in [a.characters, *a.reports] for f in sorted(d.glob("*report.txt"))]
        reports = [f.read_text(encoding="utf-8") for f in files]
        known = {(r["kind"], r["level"], r["mesh"]) for r in table(a.exceptions)} if a.exceptions else set()
        if not pc or not assets or not reports:
            raise ValueError("an input is empty")
        found = sorted(set(compare(pc, assets, components, cast, reports)))
    except (OSError, KeyError, IndexError, ValueError) as e:
        print("presence check:", repr(e), file=sys.stderr)
        return 2
    red = [f for f in found if f[:3] not in known]
    for f in found:
        print("known  " if f[:3] in known else "RED    ", *f)
    for k in sorted(known - {f[:3] for f in found}):
        print("fixed, remove from the exceptions:", *k)
    print(f"{len(pc)} components drawn on PC, {len(found)} differences, {len(red)} red")
    return 1 if red else 0


if __name__ == "__main__":
    sys.exit(main())
