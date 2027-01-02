"""The order of tools/difference_finder/needs_rank.py on a made-up game."""
import sys
import unittest
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/difference_finder"))
import needs_rank  # noqa: E402

CLASSES = {"AActor": {"super": "UObject"}, "UObject": {"super": None}, "AVehicle": {"super": "AActor"},
           "USkelControlBase": {"super": "UObject"}, "UArm": {"super": "USkelControlBase"},
           "USoundCue": {"super": "UObject"}, "UProperty": {"super": "UObject"}}
CHAPTERS = {"SP02": {"Actor"}, "SP03": {"Actor", "Vehicle"}}
STARTS = ["a", "b"]


def row(ident, name):
    return {"id": f"pc/{ident}", "kind": "called-and-lacking", "name": name, "state": "absent", "per_second": "0"}


def order(calls, judged=None):
    """[ids] for {id: (name, class, {start: rate})}"""
    rows = [row(i, name) for i, (name, _, _) in calls.items()]
    rate = {i: Counter(r) for i, (_, _, r) in calls.items()}
    objects = {i: Counter([cls]) for i, (_, cls, _) in calls.items()}
    out = needs_rank.rank(rows, rate, objects, STARTS, CLASSES, CHAPTERS, judged or {})
    return [r["id"][3:] for r in out], {r["id"][3:]: r for r in out}


class Rank(unittest.TestCase):
    def test_chapters_come_before_the_rate(self):
        ids, rows = order({"few": ("Vehicle.Tick", "Vehicle", {"a": 9000}), "all": ("Actor.Tick", "Actor", {"a": 3})})
        self.assertEqual(ids, ["all", "few"])
        self.assertEqual((rows["few"]["chapters"], rows["all"]["chapters"]), ("13", "123"))

    def test_effect_decides_inside_a_tenfold_step(self):
        ids, _ = order({"noise": ("SoundCue.Play", "SoundCue", {"a": 90, "b": 90}), "arm": ("Arm.Tick", "Arm", {"a": 20, "b": 20}),
                        "often": ("SoundCue.Mix", "SoundCue", {"a": 200, "b": 200})})
        self.assertEqual(ids, ["often", "arm", "noise"])

    def test_bookkeeping_is_last_however_often(self):
        ids, _ = order({"copy": ("Property.Copy", "Property", {"a": 90000}), "arm": ("Arm.Tick", "Arm", {"a": 2})})
        self.assertEqual(ids, ["arm", "copy"])

    def test_only_a_body_of_every_start_is_the_player(self):
        _, rows = order({"mine": ("Arm.Tick", "Arm", {"a": 2, "b": 2}), "theirs": ("Arm.Aim", "Arm", {"a": 2})})
        self.assertEqual((rows["mine"]["effect"], rows["theirs"]["effect"]), ("view", "picture"))

    def test_a_reader_removes_equals_and_moves_the_rest(self):
        calls = {"same": ("Actor.Tick", "Actor", {"a": 50}), "kept": ("Actor.Move", "Actor", {"a": 50}), "arm": ("Arm.Tick", "Arm", {"a": 50})}
        ids, _ = order(calls, {"pc/same": {"state": "equal"}, "pc/arm": {"state": "unread", "effect": "bookkeeping"}})
        self.assertEqual(ids, ["kept", "arm"])


if __name__ == "__main__":
    unittest.main()
