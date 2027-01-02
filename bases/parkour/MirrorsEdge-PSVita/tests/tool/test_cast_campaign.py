"""Run on the output of streamed_cast, with ME_CAST_ROOT/spNN/characters.
ME_CAST_BASELINE names the same tree cooked before the change.
"""
import csv
import os
from pathlib import Path
import unittest


def tables(folder):
    for path in sorted(folder.glob("cast-*.tsv")):
        with path.open(encoding="utf-8", newline="") as stream:
            yield path.name, list(csv.DictReader(stream, delimiter="\t"))


@unittest.skipUnless(os.getenv("ME_CAST_ROOT"), "needs the cooked campaign")
class CampaignCast(unittest.TestCase):
    def folder(self, chapter):
        return Path(os.environ["ME_CAST_ROOT"]) / chapter / "characters"

    def test_hidden_convoy_cars_have_drawable_meshes(self):
        folder = self.folder("sp08")
        level = "Convoy_Chase-Mall_Slc"
        police = "VH_NYC_PoliceVehicles.SK_NYC_PoliceCar_01"
        expected = {"5766": "VH_Sedan_01.SK_Sedan_01", "5768": police, "5769": police}
        lines = (folder / "cast.list").read_text(encoding="utf-8").splitlines()
        cars = {row[1]: row for row in (line.split("\t") for line in lines)
                if row[0] == level and row[1] in expected}
        self.assertEqual({key: row[3] for key, row in cars.items()}, expected)
        for row in cars.values():
            self.assertEqual(row[4], "placed")
            mesh = (folder / row[2]).read_bytes()
            self.assertEqual(mesh[:4], b"VSK1")
            self.assertGreater(int.from_bytes(mesh[16:20], "little"), 1200)

    @unittest.skipUnless(os.getenv("ME_CAST_BASELINE"), "needs previous zone tables")
    def test_no_actor_lost_or_changed_in_any_zone(self):
        for chapter in ["sp01b"] + [f"sp{i:02}" for i in range(2, 10)]:
            folder = self.folder(chapter)
            base = Path(os.environ["ME_CAST_BASELINE"]) / chapter / "characters"
            old, new = dict(tables(base)), dict(tables(folder))
            self.assertTrue(old, chapter)
            self.assertEqual(old.keys(), new.keys(), chapter)
            listed = {tuple(line.split("\t")[:2]) for line in
                      (folder / "cast.list").read_text(encoding="utf-8").splitlines()}
            for name, rows in old.items():
                with self.subTest(chapter=chapter, table=name):
                    self.assertEqual(len(rows), len(new[name]))
                    for before, after in zip(rows, new[name]):
                        if before["role"] == "too-large":
                            self.assertEqual(after["role"], "mesh")
                            for key in before.keys() - {"role", "file", "clip", "rate"}:
                                self.assertEqual(before[key], after[key])
                        else:
                            self.assertEqual(before, after)
                        if after["role"] == "mesh":
                            self.assertIn((after["level"], after["actor"]), listed)
                            self.assertTrue((folder / after["file"]).is_file())


if __name__ == "__main__":
    unittest.main()
