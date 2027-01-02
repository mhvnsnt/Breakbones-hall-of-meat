#!/usr/bin/env python3
"""`prepare --dry-run` must leave the receipt on disk untouched (REPORT-DD).

A dry run used to save every row it walked: `deployed_sha256` set to the staged
hash for files it never uploaded, and `backup` paths for backups it never wrote.
The next real prepare then read an existing device file, compared it with that
invented hash and refused with "unexpected changed device file", so a session
that had ever been dry-run could not install over any file that differed.

Run:
    AMR_CONSOLE_TESTS=1 python3 -m unittest discover -s tests/console
"""

import json
import sys
import tempfile
import time
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1] / "tools" / "console"))

import driver  # noqa: E402
import support  # noqa: E402


class DryRunReceiptTest(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="amr-dryrun-receipt."))
        self.tree = support.Tree(self.root)
        self.s = self.tree.session
        driver.SESSION = self.s
        driver.CONNECT = support.FakeSocketModule.create_connection
        self.device = support.Factory()
        driver.SESSION_FACTORY = self.device
        self.slot()

    def tearDown(self):
        driver.SESSION = None
        driver.SESSION_FACTORY = None

    # -- helpers ----------------------------------------------------------
    def slot(self, seconds=7200):
        (self.s.out / "slot.json").write_text(json.dumps(
            {"owner": "AMR", "alice_return_verified": True,
             "started_epoch": 0.0, "deadline_epoch": time.time() + seconds,
             "note": "dry-run receipt test"}))

    def out_files(self) -> dict:
        """Every file the session's out directory holds, by name and hash."""
        return {p.name: support.sha(p.read_bytes())
                for p in sorted(self.s.out.iterdir()) if p.is_file()}

    def staged(self) -> dict:
        return {e.remote: e for e in self.s.entries()}

    # -- the receipt on disk ---------------------------------------------
    def test_a_fresh_session_gets_no_receipt_from_a_dry_run(self):
        receipt = driver.state_path()
        self.assertFalse(receipt.exists(), "the fixture starts without a receipt")
        before = self.out_files()
        plan = driver.plan(dry_run=True)
        self.assertFalse(receipt.exists(), "--dry-run wrote the receipt")
        self.assertEqual(self.out_files(), before, "--dry-run wrote another file")
        self.assertEqual(self.device.store["files"], {})  # nothing transferred
        # The transfer record is still produced; it just lives outside the file.
        puts = [op["remote"] for op in plan["dry_run_ops"] if op["op"] == "put"]
        self.assertEqual(puts, [e.remote for e in self.s.entries()])
        self.assertEqual(plan["dry_run"]["puts"], len(self.s.entries()))

    def test_an_existing_receipt_keeps_its_bytes_through_a_dry_run(self):
        driver.prepare()  # a real prepare writes the receipt
        receipt = driver.state_path()
        before = receipt.read_bytes()
        self.assertEqual(json.loads(before)["phase"], "assets-verified")
        # The device has moved on since that prepare; a dry run must still not
        # rewrite the receipt it read.
        self.device.put("ux0:/app/AMRV00001/shaders/tex_lit_f.gxp", b"changed-by-hand")
        driver.prepare(dry_run=True)
        self.assertEqual(receipt.read_bytes(), before)

    # -- the real prepare that used to be refused -------------------------
    def test_real_prepare_after_a_dry_run_backs_up_differing_files(self):
        existing = {
            "ux0:/app/AMRV00001/shaders/tex_lit_f.gxp": b"operator shader",
            "ux0:/data/amr/alice-london/alice.vsk": b"operator london vsk",
            "ux0:/data/amr/Chapter1_L1.vsc": b"older scene",
        }
        for remote, data in existing.items():
            self.device.put(remote, data)
        receipt = driver.state_path()
        # The dry run sees the same device, exactly as tonight's did.
        driver.prepare(dry_run=True)
        self.assertFalse(receipt.exists())
        result = driver.prepare()  # must not refuse with a changed device file
        self.assertEqual(result["phase"], "assets-verified")
        self.assertEqual(result["files"], len(self.s.entries()))
        state = json.loads(receipt.read_text())
        rows = {row["remote"]: row for row in state["changes"]}
        staged = self.staged()
        for remote, old in existing.items():
            row = rows[remote]
            self.assertTrue(row["existed"])
            self.assertEqual(row["before_sha256"], support.sha(old))
            backup = Path(row["backup"])
            self.assertTrue(backup.exists(), "no backup file for " + remote)
            self.assertEqual(backup.read_bytes(), old)
            self.assertEqual(row["deployed_sha256"], staged[remote].sha256)
            self.assertEqual(self.device.store["files"][remote],
                             staged[remote].local.read_bytes())
        self.assertEqual(state["verified"], {e.remote: e.sha256
                                             for e in staged.values()})


if __name__ == "__main__":
    unittest.main()
