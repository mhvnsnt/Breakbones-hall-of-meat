"""Rank the functions that the PC game calls and that this engine lacks or nobody has read.

    python needs_rank.py --needs DIR --reports DIR --classes CLASSES.json [--first 30] [--out FILE.tsv]

DIR/joined.tsv comes from `gate.py needs`; the calls of each start from the PC recordings of REPORTS/pc; the
classes of each chapter from REPORTS/classes.tsv; the ancestors of a class from CLASSES.json.
Order: called at the starts of chapter 1, then its class is in chapters 2 and 3; then the tenfold step of the
calls per second; then what it changes: view, position, damage, AI, sound, picture. Pure bookkeeping is last.
Only chapter 1 has recorded calls. For 2 and 3 a class counts when a level has it, or when no level of any
chapter has it: then it comes with the player and is there in all of them.
DIR/judged.tsv holds what a reader found (id, state, effect, sees, size): its effect replaces the rule, and a
function found equal leaves the list.
"""
import argparse
import csv
import json
import math
import sys
from collections import Counter, defaultdict
from pathlib import Path

EFFECTS = ["view", "position", "damage", "AI", "sound", "picture", "bookkeeping"]
STATES = ("missing", "different", "unread", "equal")
CHAPTERS = {"2": "SP02", "3": "SP03"}
# What a class changes, by its nearest ancestor in this table.
RULES = {
    "view": "PlayerController Camera CameraActor PlayerInput Input",
    "position": "Actor Pawn Vehicle Volume InterpActor KActor RB_ForceFieldActor RB_RadialForceActor "
                "InterpTrack InterpTrackInst InterpGroup InterpGroupInst SeqAct_Interp MatineeActor",
    "damage": "Weapon Projectile DamageType",
    "AI": "Controller TdAIManager AITeam TdAIAnimationController ReachSpec NavigationPoint GameInfo",
    "sound": "SoundNode SoundCue AudioComponent AudioDevice TdAIVoiceOverManager SeqAct_PlaySound SeqAct_TdPlaySound",
    "picture": "PrimitiveComponent LightComponent PostProcessEffect PostProcessVolume ParticleModule Emitter EmitterPool "
               "DecalManager LightEnvironmentComponent HUD CodecMovie Font SceneCaptureComponent Light CrowdAgent",
    "bookkeeping": "Object Component Field Property MaterialInterface Texture Interaction UIDataStore OnlineProfileSettings "
                   "Client Engine GameViewportClient LineBatchComponent SequenceObject SequenceVariable LevelStreaming "
                   "DrawFrustumComponent DrawCylinderComponent SpriteComponent DistributionVector DistributionFloat",
}
NEAREST = {name: effect for effect, line in RULES.items() for name in line.split()}
BODY = ("AnimNode", "SkelControlBase", "MorphNodeBase", "AnimObject")


def table(path):
    with open(path, encoding="utf-8", newline="") as f:
        return list(csv.DictReader(f, delimiter="\t"))


def ancestors(classes, name):
    """The class and its parents, without the letter that C++ puts in front."""
    prefixed = next((p + name for p in "UA" if p + name in classes), "")
    while prefixed:
        yield prefixed[1:]
        prefixed = classes[prefixed].get("super") or ""
        if prefixed not in classes:
            return


def effect_of(classes, name, everywhere):
    for parent in ancestors(classes, name):
        if parent in BODY:  # the player is the only body that every start has: the eye and the arms
            return "view" if everywhere else "picture"
        if parent in NEAREST:
            return NEAREST[parent]
    return "bookkeeping"


def recorded(folder):
    """{function: {start: calls a second}}, {function: classes of the objects}, the starts"""
    rate, objects, starts = defaultdict(Counter), defaultdict(Counter), []
    for path in sorted(folder.glob("*.callsall.csv.calls.tsv")):
        start = path.name.split(".callsall")[0]
        starts.append(start)
        rows = table(path)
        seconds = max((int(r["ticks"]) for r in rows), default=0) / 30 or 1
        for r in rows:
            if int(r["playing"]):
                rate[r["function"]][start] += int(r["playing"]) / seconds
                objects[r["function"]][r["class"]] += int(r["playing"])
    return rate, objects, starts


def rank(rows, rate, objects, starts, classes, chapters, judged):
    placed = {n for names in chapters.values() for n in names}
    out = []
    for r in rows:
        if r["kind"] != "called-and-lacking":
            continue
        address = r["id"].removeprefix("pc/")
        said = judged.get(r["id"], {})
        if said.get("state") == "equal":
            continue
        cls = [c for c, _ in objects[address].most_common()] or [r["name"].split(".")[0]]
        in_levels = [c for c in cls if c in placed]
        at = ["1"] if rate[address] else []
        at += [n for n, code in CHAPTERS.items() if len(in_levels) < len(cls) or any(c in chapters[code] for c in cls)]
        most = max(rate[address].values(), default=float(r["per_second"] or 0))
        effect = said.get("effect") or effect_of(classes, r["name"].split(".")[0], len(rate[address]) == len(starts))
        out.append({"id": r["id"], "name": r["name"], "chapters": "".join(at), "starts": len(rate[address]),
                    "per_second": most, "effect": effect, "state": said.get("state") or "unread",
                    "size": said.get("size", ""), "sees": said.get("sees", ""), "table": r["state"]})
    step = lambda n: math.floor(math.log10(n)) if n >= 1 else -1  # noqa: E731
    out.sort(key=lambda r: (r["effect"] == "bookkeeping", -len(r["chapters"]), -step(r["per_second"]),
                            EFFECTS.index(r["effect"]), -r["per_second"], r["id"]))
    return out


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--needs", type=Path, required=True)
    ap.add_argument("--reports", type=Path, required=True)
    ap.add_argument("--classes", type=Path, required=True)
    ap.add_argument("--first", type=int, default=30)
    ap.add_argument("--out", type=Path)
    a = ap.parse_args()
    chapters = defaultdict(set)
    with open(a.reports / "classes.tsv", encoding="utf-8") as f:
        for line in f:
            chapter, name, _ = line.rstrip("\n").split("\t")
            chapters[chapter].add(name)
    path = a.needs / "judged.tsv"
    judged = {r["id"]: r for r in table(path)} if path.is_file() else {}
    for r in judged.values():
        if r["state"] not in STATES or (r["effect"] and r["effect"] not in EFFECTS):
            sys.exit(f"judged.tsv: {r['id']}: state {r['state']!r}, effect {r['effect']!r}")
    rate, objects, starts = recorded(a.reports / "pc")
    classes = json.loads(a.classes.read_text(encoding="utf-8"))["classes"]
    rows = rank(table(a.needs / "joined.tsv"), rate, objects, starts, classes, chapters, judged)
    if a.out:
        with open(a.out, "w", encoding="utf-8", newline="\n") as f:
            f.write("rank\t" + "\t".join(rows[0]) + "\n")
            for n, r in enumerate(rows, 1):
                f.write(f"{n}\t" + "\t".join(f"{v:.1f}" if isinstance(v, float) else str(v) for v in r.values()) + "\n")
    print(f"{len(rows)} functions, {len(starts)} recorded starts of chapter 1, {len(judged)} read:",
          ", ".join(f"{n} {e}" for e, n in Counter(r["effect"] for r in rows).most_common()))
    print("| # | function | PC | chapters | calls a second (starts) | changes | the player sees | work | state |\n|" + "---|" * 9)
    for n, r in enumerate(rows[:a.first], 1):
        print(f"| {n} | {r['name']} | {r['id'][3:]} | {r['chapters']} | {r['per_second']:.0f} ({r['starts']}) | {r['effect']} "
              f"| {r['sees']} | {r['size']} | {r['state']} |")


if __name__ == "__main__":
    main()
