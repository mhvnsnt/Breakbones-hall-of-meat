"""Synthetic coverage for the raw console comparison. No game files needed."""
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch


sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/console"))
import compare_console_cooks as runner


LOG = b"""bits f1 example
ui-bits f1 1 1234567890abcdef
stream f1 Map loaded 1 visible 1 actors 2
collision identity detail Map package_files=1 package_bytes=12 package_hits=0
collision corner hash Map stored=0123456789abcdef computed=0123456789abcdef
collision level Map: cooked and verified triangles 3 resident 256
collision: 1 resident level; per-level fallbacks 0
pawn bit hash rows 1 digest 1234567890abcdef
script error groups 0
gameplay package reopens 0
streaming 2 levels, 1 loaded, 0 failed; 1 requests, 1 events, 2 actors added
kismet trace (2 lines, frame 0 = level start):
  f1 register A
  f1 register B
kismet: 1 sequence
"""


class ConsoleComparison(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        arm = ("test", "Map", 1, "1234567890abcdef", 1)
        profiles = patch.dict(runner.PROFILES, {"test": arm}, clear=True)
        profiles.start()
        self.addCleanup(profiles.stop)

    def simulate(self, name, data):
        directory = self.root / name
        (directory / "alc").mkdir(parents=True)
        (directory / "alc/Map-key.alc").write_bytes(b"fixture")
        log = directory / "run.log"
        log.write_bytes(data)
        return runner.inspect(log, "test")

    def test_packed_log_requires_expected_loader_and_sidecars(self):
        _, traces = self.simulate("raw", LOG)
        extra = (b"native retention: Map.nrm\n"
                 b"body blob: 9/9 packages use AMB1 (example), no fallbacks\n")
        data = LOG + extra
        runner.check_packed_log(data, "Map.nrm", traces, False)
        runner.check_packed_log(data + b"async loader core 2\n", "Map.nrm", traces, True)
        for bad in (data.replace(b"9/9", b"8/9"), data.replace(b"bits f1", b"bits f2"),
                    data.replace(b"Map.nrm", b"wrong.nrm"), data + b"async loader core 2\n",
                    data.replace(b"per-level fallbacks 0", b"per-level fallbacks 1")):
            with self.assertRaises(RuntimeError):
                runner.check_packed_log(bad, "Map.nrm", traces, False)

    def test_isolated_stages_and_shared_steering(self):
        (self.root / "amr_world").write_bytes(b"mock")
        (self.root / "test.cfg").write_text("level Map\nticks 1\ninput forward:1-1\nasync_load 2\n", encoding="utf-8")
        argv = ["compare_console_cooks.py", "--build", self.root, "--kit", self.root, "--out", self.root / "out"]
        for edition in ("ps3", "xbox"):
            src = self.root / edition
            src.mkdir()
            for filename in ("Map.upk", "config.bin", "pack-id", "Map.amb", "Map.alc", "identity.receipt"):
                (src / filename).write_bytes(edition.encode())
            argv += [f"--{edition}-packages", src, f"--{edition}-coalesced", src / "config.bin"]

        def fake(cmd, log, *, dump):
            self.assertTrue(dump)
            edition = cmd[1].parent.name
            self.assertEqual(list(cmd[1].iterdir()), [cmd[1] / "Map.upk"])
            self.assertEqual((cmd[1] / "Map.upk").read_bytes(), edition.encode())
            self.assertEqual(cmd[cmd.index("--coalesced") + 1].read_bytes(), edition.encode())
            self.assertNotIn("--async-load2", cmd)
            self.assertIn("--collision-cache-verify", cmd)
            self.assertEqual(cmd[cmd.index("--input") + 1], "forward:1-1")
            dest = cmd[cmd.index("--cook-level-collision") + 1]
            self.assertEqual(dest, log.parent / "alc")
            (dest / "Map-key.alc").write_bytes(edition.encode())
            log.write_bytes(LOG)

        with patch.object(sys, "argv", list(map(str, argv))), patch.object(runner, "run", fake), \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(runner.main(), 0)
            with self.assertRaises(FileExistsError):
                runner.main()
        report = json.loads((self.root / "out/summary.json").read_text(encoding="utf-8"))
        self.assertTrue(report["profiles"]["test"]["exact_traces"])
        self.assertEqual(report["profiles"]["test"]["ps3"]["package_bytes_hashed"], 12)

    def test_detects_collision_difference_with_identical_pawn(self):
        a = self.simulate("a", LOG)
        b = self.simulate("b", LOG.replace(b"0123456789abcdef", b"0123456789abcdee"))
        result = runner.compare("test", a, b)
        self.assertEqual(result["collision_differences"], ["Map"])
        self.assertEqual(result["failures"], ["collision"])

    def test_reactivated_level_must_keep_its_first_hash(self):
        first = LOG[LOG.index(b"collision identity"):LOG.index(b"collision:")]
        second = first.replace(b"package_bytes=12", b"package_bytes=0")
        repeated = (*runner.PROFILES["test"][:-1], 2)
        with patch.dict(runner.PROFILES, {"test": repeated}):
            summary, _ = self.simulate("a", LOG.replace(first, first + second))
            self.assertEqual(summary["activations"], 2)
            self.assertEqual(len(summary["levels"]), 1)
            changed = second.replace(b"0123456789abcdef", b"1123456789abcdef")
            with self.assertRaisesRegex(RuntimeError, "repeated activation"):
                self.simulate("b", LOG.replace(first, first + changed))

    def test_reports_shift_and_callback_order_separately(self):
        changed = LOG.replace(b"stream f1", b"stream f3").replace(
            b"  f1 register A\n  f1 register B", b"  f2 register B\n  f2 register A")
        result = runner.compare("test", self.simulate("a", LOG), self.simulate("b", changed))
        self.assertFalse(result["exact_traces"])
        self.assertEqual(result["failures"], [])
        self.assertEqual(result["traces"]["stream"]["mismatches"], 1)
        self.assertEqual(result["traces"]["stream"]["mismatches_without_frame"], 0)
        self.assertEqual(result["traces"]["kismet"]["mismatches_without_frame"], 2)

    def test_does_not_hide_changes_in_trace_content_or_multiplicity(self):
        changed = LOG.replace(b"example", b"other").replace(b"actors 2", b"actors 3").replace(
            b"register B", b"register A").replace(b"ui-bits f1 1", b"ui-bits f1 2")
        result = runner.compare("test", self.simulate("a", LOG), self.simulate("b", changed))
        self.assertEqual(result["failures"], ["pawn", "ui", "stream order or content", "Kismet content"])
        self.assertEqual(result["traces"]["kismet"]["ps3_only"], 1)

    def test_incomplete_or_unverified_trace_raises(self):
        for i, (old, new) in enumerate(((b"computed=0", b"computed=f"), (b"0 failed", b"10 failed"),
                                        (b"bits f1", b"bits f2"), (b"2 lines", b"3 lines"),
                                        (b"1 events", b"2 events"), (b"package_bytes=12", b"package_bytes=0"))):
            with self.subTest(old=old), self.assertRaises(RuntimeError):
                self.simulate(str(i), LOG.replace(old, new))


if __name__ == "__main__":
    unittest.main()
