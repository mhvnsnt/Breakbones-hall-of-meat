"""Synthetic checks of the Chapter 1 host replay gates. No game files needed."""
import contextlib
import hashlib
import io
from pathlib import Path
import tempfile
import sys
import unittest
from unittest.mock import patch
from types import SimpleNamespace


sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/console"))
import replay_chapter1 as runner


class ReplayTest(unittest.TestCase):
    def test_w2_cook_never_consumes_the_old_cache(self):
        cfg = self.root / "w2-hub-smoke.cfg"
        cfg.write_bytes(b"level_collision 2\nasync_load 2\n")
        self.args.collision_hash_pipeline = True
        cmd = runner.command(self.args, "w2", self.root, self.root / "cook.csv", cook=True)
        self.assertIn("--cook-level-collision", cmd)
        self.assertIn("--collision-cache-verify", cmd)
        self.assertLess(cmd.index("--cook-level-collision"), cmd.index("--level-collision"))
        for flag in ("--level-collision-cache", "--release-packages", "--async-load2",
                     "--collision-hash-pipeline"):
            self.assertNotIn(flag, cmd)

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.args = SimpleNamespace(kit=self.root, build=self.root, collision_hash_pipeline=False)
        (self.root / "expected").mkdir()
        (self.root / "arm.cfg").write_bytes(b"level_collision 2\n")
        (self.root / "expected/arm.bits").write_bytes(b"bits f1 A\n")
        self.receipt = self.root / "collision/levels/identity.receipt"
        self.receipt.parent.mkdir(parents=True)
        self.receipt.write_bytes(runner.RECEIPT + b"example\n")
        self.events = b"stream f1 L loaded 1 visible 1 actors 2\n"
        self.ticks = b"frame,tick_ms\n1,0.2\n"
        self.log = (f"native retention: {self.root / 'native-retention/L.nrm'}\n"
                    "body blob: 9/9 packages use AMB1 (example), no fallbacks\n"
                    "bits f1 A\npawn bit hash rows 1 digest 1234567890abcdef\n"
                    "script error groups 0\ngameplay package reopens 0\n"
                    "collision: 1 resident level; per-level fallbacks 0\n"
                    "phase collision 5.6 ms\n"
                    f"{self.events.decode()}"
                    "streaming 2 levels, 1 loaded, 0 failed\n"
                    "collision identity detail L package_files=0 package_bytes=0 package_hits=1 "
                    "receipt_hits=1 wall_us=18 pipeline_bytes=0 pipeline_overlap_us=0\n")

    def replay(self, change_receipt=False, mode="warm"):
        def fake(cmd, log, *, dump):
            self.assertTrue(dump)
            self.assertLess(cmd.index("--level-collision-cache"), cmd.index("--level-collision"))
            self.assertEqual(self.args.collision_hash_pipeline, "--collision-hash-pipeline" in cmd)
            log.write_bytes(self.log.encode())
            cmd[cmd.index("--tick-csv") + 1].write_bytes(self.ticks)
            if change_receipt:
                self.receipt.write_bytes(runner.RECEIPT + b"other\n")

        profile = ("arm", "L", 1, "1234567890abcdef", 1)
        events = {"london": hashlib.sha256(self.events).hexdigest()}
        with patch.dict(runner.PROFILES, {"london": profile}), patch.dict(runner.STREAM_SHA256, events), \
                patch.object(runner, "run", fake):
            with contextlib.redirect_stdout(io.StringIO()):
                return runner.replay(self.args, "london", self.root, mode)

    def test_exact_trace_with_receipt(self):
        result = self.replay()
        self.assertEqual(result["tick_p95_ms"], 0.2)
        self.assertEqual(result["identity_wall_us"], 18)
        self.assertEqual(result["package_bytes_hashed"], 0)

    def test_warm_cannot_publish_new_receipt(self):
        with self.assertRaisesRegex(RuntimeError, "not reused"):
            self.replay(change_receipt=True)

    def test_warm_must_avoid_source_reads(self):
        self.log = self.log.replace("package_bytes=0", "package_bytes=4")
        with self.assertRaisesRegex(RuntimeError, "not reused"):
            self.replay()

    def test_pipeline_must_process_data(self):
        self.args.collision_hash_pipeline = True
        self.log = self.log.replace("package_bytes=0", "package_bytes=123")
        with self.assertRaisesRegex(RuntimeError, "pipeline not exercised"):
            self.replay(mode="cold")

    def test_digest_alone_is_not_trace_parity(self):
        self.log = self.log.replace("bits f1 A", "bits f1 B")
        with self.assertRaisesRegex(RuntimeError, "Pawn trace"):
            self.replay()

    def test_multiple_failed_loads(self):
        self.log = self.log.replace("0 failed", "10 failed")
        with self.assertRaisesRegex(RuntimeError, "Streaming failed"):
            self.replay()

    def test_stream_sequence_must_match_even_when_pawn_matches(self):
        self.log = self.log.replace("actors 2", "actors 3")
        with self.assertRaisesRegex(RuntimeError, "Stream sequence"):
            self.replay()

    def test_tick_order_must_match_frame_numbers(self):
        self.ticks = b"frame,tick_ms\n2,0.2\n"
        with self.assertRaisesRegex(RuntimeError, "Unexpected tick order"):
            self.replay()


if __name__ == "__main__":
    unittest.main()
