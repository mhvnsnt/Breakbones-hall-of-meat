"""Exercise packed replay selection without a console, C++ tools or game data."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

DEPLOY = Path(__file__).resolve().parents[2] / "tools/deploy"
sys.path.insert(0, str(DEPLOY))
import mepak_play as gate
import release


class PackedRoutes(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)
        self.root = self.work / "mepak"
        self.root.mkdir()
        self.base = self.work / "parent/mepak/base.mepak"
        self.base.parent.mkdir(parents=True)
        self.base.write_bytes(b"common")
        self.env = dict(WORK=str(self.work), OUT=str(self.work / "out"), ME_PACK_GAME="games/mirrors-edge-sp02.json")
        self.enterContext(patch.dict(os.environ, self.env))
        for key in ("BASE", "ME_PACK_BASE", "ME_PACK_CONFIG"):
            os.environ.pop(key, None)

    def test_base_replays_training_and_both_edge_zones(self):
        (self.root / "base.mepak").write_bytes(b"common")
        os.environ["ME_PACK_CONFIG"] = json.dumps(dict(chapters=["sp00", "sp01_z0", "sp01_z2"]))
        os.environ["ME_LEVEL_PACK"] = "stale"
        seen = []

        def play(line, *, env, **options):
            data, stage, route, table = map(Path, line[-4:])
            self.assertEqual(data, self.root)
            self.assertNotIn("ME_LEVEL_PACK", env)
            self.assertTrue(route.is_file())
            if route.name == "tutorial.route":
                self.assertEqual(stage, data / "sp00/collision")
                self.assertEqual(Path(env["ME_CHARACTER_DIR"]), data / "sp00/characters")
                self.assertEqual(Path(env["ME_AUDIO_BANKS"]), data / "audio")
            else:
                self.assertEqual(stage, data / "sp01_z0")
            seen.append(route.name)
            fields = "checkpoint frame hz line result order_errors scripts natives actions streaming actors enemies stalled_ms memory_bytes deaths planned"
            points = gate.flight_check.expected(route.read_text(encoding="utf-8").splitlines())
            table.write_text(fields.replace(" ", "\t") + "\n" + "".join(
                f"{cp}\t{i}\t30\t0\tpass\t0\t0\t0\t0\t0\t1\t0\t0\t100\t0\t0\n" for i, cp in enumerate(points)))
            return subprocess.CompletedProcess(line, 0)

        with patch.object(subprocess, "run", side_effect=play):
            gate.main()
        self.assertEqual(seen, ["tutorial.route", "edge.route"])

    def test_incomplete_training_rejects_base(self):
        (self.root / "base.mepak").write_bytes(b"common")
        os.environ["ME_PACK_CONFIG"] = json.dumps(dict(chapters=["sp00"]))

        def stop(line, **kwargs):
            Path(line[-1]).write_text("checkpoint\tresult\n")
            return subprocess.CompletedProcess(line, 0)

        with patch.object(subprocess, "run", side_effect=stop), self.assertRaisesRegex(SystemExit, "empty run"):
            gate.main()

    def play_chapter(self, packed):
        (self.root / "sp02.mepak").write_bytes(b"chapter")
        for folder in (self.base.parent, self.root, self.work / "out", self.work / "stage/data"):
            (folder / "sp02").mkdir(parents=True)
            (folder / "sp02/chapter.tsv").write_text("table")
            (folder / "sp02/levels.vlp").write_bytes(b"shadow")
        (self.base.parent / "loose_files.flag").touch()
        seen = []

        def play(line, *, env, stdout, stderr):
            self.assertEqual(line[1:5], ["--chapters", self.work / "out/sp02/chapter.tsv", "--chapter", "SP02"])
            data, stage = map(Path, line[5:7])
            self.assertEqual(env["ME_LEVEL_PACK"], str(stage / "levels.vlp"))
            if packed:
                self.assertEqual(stage, data / "sp02")
                self.assertEqual(sorted(p.name for p in data.iterdir()), ["base.mepak", "sp02.mepak"])
                self.assertEqual((data / "base.mepak").read_bytes(), b"common")
                self.assertEqual((data / "sp02.mepak").read_bytes(), b"chapter")
                self.assertFalse(stage.exists())
            else:
                self.assertEqual(data, self.work / "stage/data")
            seen.append(data)
            Path(line[-2]).write_text("checkpoint\tline\t" + "\t".join(gate.chapter_play.CLEAN) +
                                      "\njk_lastjump\t0" + "\t0" * len(gate.chapter_play.CLEAN) + "\n")
            stdout.write(("display pools: " + " ".join(k + "=0" for k in gate.chapter_play.POOLS)).encode())
            return subprocess.CompletedProcess(line, 0)

        with patch.object(subprocess, "run", side_effect=play):
            gate.main()
        self.assertEqual(len(seen), 1)
        if packed:
            self.assertFalse(seen[0].exists())
        self.assertFalse((self.root / "base.mepak").exists())

    def test_pair_uses_two_archives_without_loose_overrides(self):
        os.environ["ME_PACK_BASE"] = str(self.base)
        self.play_chapter(True)

    def test_pair_discovers_base_work_directory(self):
        os.environ["BASE"] = str(self.base.parent.parent)
        self.play_chapter(True)

    def test_loose_base_fallback(self):
        self.play_chapter(False)

    def test_explicit_missing_base_does_not_fall_back_to_loose(self):
        os.environ["ME_PACK_BASE"] = str(self.base)
        self.base.unlink()
        with self.assertRaises(FileNotFoundError):
            self.play_chapter(True)

    def test_loose_receipt_ignores_stale_packed_output(self):
        work = self.base.parent.parent
        receipt = dict(version=2)
        receipt["id"] = release.identity(receipt)
        (work / "receipt.json").write_text(json.dumps(receipt))
        self.assertIsNone(release.replay_base(work, receipt["id"]))
        with self.assertRaises(release.Refused):
            release.replay_base(work, "different")

    def test_standalone_base_uses_the_archive_directory(self):
        (self.root / "base.mepak").write_bytes(b"common")
        members = {"sp00/characters/cast.list", "sp01_z0/plain/Edge.upk", "sp01_z2/scene/Edge.vsc"}
        with (patch.object(gate, "SRC", self.work), patch.object(gate.mepak, "members", return_value=members),
              patch.object(gate, "base_route", return_value=[]) as play):
            (self.work / "base.json").write_text("{}")
            os.environ["ME_PACK_GAME"] = "base.json"
            gate.main()
        self.assertEqual([call.args[-1] for call in play.call_args_list], ["tutorial", "edge"])

    def test_base_receipt_binds_archive(self):
        work = self.base.parent.parent
        manifest = self.base.parent / release.MANIFEST
        manifest.write_bytes(release.manifest_text({"base.mepak": release.digest(self.base)}).encode())
        receipt = dict(mepak=dict(format="MPK1"), manifest_sha256=release.digest(manifest))
        receipt["id"] = release.identity(receipt)
        (work / "receipt.json").write_text(json.dumps(receipt))
        self.assertEqual(release.replay_base(work, receipt["id"]), self.base)
        self.base.write_bytes(b"wrong")
        with self.assertRaises(release.Refused):
            release.replay_base(work, receipt["id"])
        self.base.unlink()
        with self.assertRaises(release.Refused):
            release.replay_base(work, receipt["id"])


if __name__ == "__main__":
    unittest.main()
