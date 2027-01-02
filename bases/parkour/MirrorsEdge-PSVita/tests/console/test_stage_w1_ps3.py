"""Synthetic gates for the W1 fixture. No private inputs or hardware."""
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/console"))
import stage_w1_ps3 as staging


class W1Staging(unittest.TestCase):
    def test_combat_audio_and_particles_are_independent_gates(self):
        frame = b"combat frame f0 example\n"
        pose = b"combat pose f0 example\n"
        expected = {b"frame": (1, hashlib.sha256(frame).hexdigest()),
                    b"pose": (1, hashlib.sha256(pose).hexdigest())}
        meeting = b"".join(
            f"meeting {who} f{i} time=0 bones={count} hash={i:016x}\n".encode("ascii")
            for who, count, frames in (("Alice", 104, range(42, 781)), ("Cat", 63, range(88, 730)))
            for i in frames)
        dialogue = b"".join(
            f"audio f{i} start cue=Chapter1_W1_Cin_121b.example wave={name} spatial=0\n".encode("ascii")
            for i, name in ((118, "VO_Cat.1_2_1_K_Cat"), (462, "VO_Alice.1_2_1_L_Alice"),
                            (538, "VO_Cat.1_2_1_M_Cat")))
        data = (frame + pose + meeting + dialogue + b"audio f2 start cue=example\n" * 369 +
                b"audio cues 1 nodes 1 assets 3265; requests 1 errors 0;\n"
                b"particle visual: workers 1 commands 4 peak_live 1 quads 1\n")
        with patch.object(staging, "COMBAT", expected):
            events = staging.check_render_inputs(data, "first")
            with self.assertRaisesRegex(ValueError, "dialogue"):
                staging.check_render_inputs(data.replace(b"audio f462 ", b"audio f460 "), "mistimed")
            self.assertEqual(staging.check_render_inputs(data, "second", events), events)
            shared = (data.replace(b"assets 3265", b"assets 3286") +
                      b"audio f2 start cue=AliceGame.foo\n" * 83 + b"audio f3 stop cue=foo\n" * 87)
            self.assertEqual(len(staging.check_render_inputs(shared, "plus", shared=True)), 542)
            for bad in (data, shared.replace(b"3286;", b"3265;"),
                        shared.replace(b"start cue=AliceGame.", b"empty cue=AliceGame.", 1),
                        shared.replace(b"stop cue=foo", b"empty cue=AliceGame.foo", 1)):
                with self.assertRaises(ValueError):
                    staging.check_render_inputs(bad, "incomplete", shared=True)
            for before, after in ((frame, b""), (pose, pose + pose), (b"audio f2", b"audio f3"),
                                  (b"Cat f88 ", b"Cat f89 "), (b"bones=104", b"bones=100"),
                                  (b"errors 0", b"errors 1"), (b"quads 1", b"quads 0")):
                with self.subTest(before=before), self.assertRaises(ValueError):
                    staging.check_render_inputs(data.replace(before, after), "bad", events)
            with self.assertRaisesRegex(ValueError, "frozen"):
                frozen = b"\n".join(line.partition(b"hash=")[0] + b"hash=0"
                                    for line in meeting.splitlines()) + b"\n"
                staging.check_render_inputs(data.replace(meeting, frozen), "frozen", events)

    def test_payloads_must_match_manifest_and_stay_under_files(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "audio-manifest.txt").write_text("test", encoding="ascii")
            (root / "files").mkdir()
            (root / "files/test.ima").write_bytes(b"wave")
            info = {"waves": 3265, "rows": [{"file": "files/test.ima", "bytes": 4}]}
            with patch.object(staging, "parse_audio_manifest", return_value=info):
                staging.copy_audio(root, root / "ok")
                self.assertEqual((root / "ok/files/test.ima").read_bytes(), b"wave")
                info["rows"][0]["bytes"] = 5
                with self.assertRaises(ValueError):
                    staging.copy_audio(root, root / "truncated")
                info["rows"][0]["file"] = "audio-manifest.txt"
                with self.assertRaises(ValueError):
                    staging.copy_audio(root, root / "wrong")
                info["waves"] -= 1
                with self.assertRaises(ValueError):
                    staging.copy_audio(root, root / "partial")

    def test_grouped_audio_preserves_wave_fields_payloads_and_prefetch(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "pack-id").write_bytes(b"c" * 64 + b"\n")
            directory = root / "vita-audio"
            (directory / "files").mkdir(parents=True)
            lines = [b"# conversion\r\n"]
            for i in range(67):
                name = f"files/w{i}.ima"
                (directory / name).write_bytes(bytes([i]))
                lines.append(f"wave\tP\tw{i}\tima\t22050\t1\t1\t1\t{name}\tsfx\t0\t0\t0.75\t1\r\n".encode())
            manifest = directory / "audio-manifest.txt"
            manifest.write_bytes(b"".join(lines))
            trace = b"ima startup f2 files/w66.ima\nima startup f2 files/w1.ima\n"
            with self.assertRaises(ValueError):
                staging.group_audio(directory, ["files/missing.ima"])
            plan = directory / "w1-prefetch.txt"
            staging.write_prefetch_plan(directory, trace)
            original = plan.read_bytes()
            staging.group_audio(directory, staging.startup_files(trace))
            self.assertEqual(len(list((directory / "files/00").iterdir())), 64)
            self.assertEqual((directory / "files/01/w65.ima").read_bytes(), bytes([65]))
            rows = staging.parse_audio_manifest(manifest)["rows"]
            self.assertEqual([(directory / r["file"]).read_bytes() for r in rows],
                             [bytes([i]) for i in range(67)])
            self.assertEqual(manifest.read_bytes().replace(b"files/00/", b"files/").replace(
                b"files/01/", b"files/"), b"".join(lines))
            staging.write_prefetch_plan(directory, trace)
            self.assertEqual(plan.read_bytes(), original)
            with self.assertRaises(ValueError):
                staging.group_audio(directory, staging.startup_files(trace))

    def test_startup_paths_must_be_unique_flat_ima_requests(self):
        for invalid in [b"", b"ima startup f3 files/w1.ima", b"ima startup f2 files/01/w1.ima",
                        b"ima startup f1 files/../w.ima", b"ima startup f0 files/w1.ima\n" * 2,
                        b"".join(f"ima startup f0 files/w{i}.ima\n".encode() for i in range(33))]:
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                staging.startup_files(invalid)

    def test_inventory_changes_when_contents_change_at_the_same_length(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "data").write_bytes(b"one")
            original = staging._set_id(staging.inventory(root))
            (root / "data").write_bytes(b"two")
            self.assertNotEqual(staging._set_id(staging.inventory(root)), original)
