#!/usr/bin/env python3
"""The att14 session, expressed as JSON, against the att14 driver.

Two independent checks that the new driver is the same driver:

* the plan and the remote paths: every staged file of the att14 pack plus the
  London and NPC trees has the same device path as `att14/driver.py`'s
  `remote()`, in the same plan order, with the same hashes;
* the arms: every arm's run.cfg text and audit line are byte-identical to the
  ones att14 wrote (its `config_text()`), and the bindings carry the same
  ticks, grade mode, scale and still list as att14's `bindings.json`.

The dry run then walks the whole plan against the offline fake server (no
transfers) and shows the upload order.

Read-only: the att14 session directory is never written.
"""

import json
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(REPO / "tools" / "console"))

import driver  # noqa: E402
import session as sessions  # noqa: E402
import support  # noqa: E402

SESSION_FILE = REPO / "tools" / "console" / "sessions" / "att14.json"
ATT14 = Path("/Users/anezium/vita-j0/madness-spike/amr-data/console-att14-17a25d2")


def load_att14_driver():
    """Import the old driver read-only.  Importing it opens no session and
    writes nothing: `bind()` is never called."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("att14_driver", ATT14 / "driver.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


# The staged pack was archived to BLS12 on 2026-11-15 (REPORT-HK1); the driver
# and logs stay local, so the plan comparison needs the pack back to run.
@unittest.skipUnless((ATT14 / "driver.py").exists() and (ATT14 / "pack" / "data" / "amr" / "Chapter1_L1.vsc").exists()
                     and SESSION_FILE.exists(),
                     "the att14 session, its staged pack or the new session file is missing")
class Att14PlanTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.s = sessions.Session.load(SESSION_FILE)
        cls.old = load_att14_driver()

    def test_the_session_pins_match_the_staged_att14_tree(self):
        summary = self.s.verify()
        self.assertEqual(summary["pack_entries"], self.old.PACK_VERIFIED)
        self.assertEqual(summary["files"], self.old.EXPECTED_VERIFIED)
        self.assertEqual(summary["shaders"], 14)
        self.assertEqual(summary["trees"],
                         {"london": self.old.LONDON_FILES, "npc": self.old.NPC_FILES})

    def test_every_arm_config_is_byte_identical(self):
        bindings = self.s.bindings(write=False)
        for name in self.old.ARM_ORDER:
            want = self.old.config_text(name)
            self.assertEqual(bindings[name]["config_text"], want, name)
            self.assertEqual(bindings[name]["audit"]["line"], self.old.audit_line(name),
                             name)
            # att14 recorded the hash of the file it wrote; the new text hashes
            # to the same value, so a bind here would be the same deployment.
            self.assertEqual(bindings[name]["config_sha256"],
                             self.old.sha(ATT14 / (name + "-run.cfg")), name)

    def test_the_bindings_match_att14s_recorded_bindings(self):
        old = json.loads((ATT14 / "bindings.json").read_text())
        new = self.s.bindings(write=False)
        for name in self.old.ARM_ORDER:
            self.assertEqual(new[name]["ticks"], old[name]["ticks"], name)
            self.assertEqual(new[name]["grade_mode"], old[name]["grade_mode"], name)
            self.assertEqual(new[name]["render_scale"], old[name]["render_scale"], name)
            self.assertEqual(new[name]["stills"], old[name]["stills"], name)
            self.assertEqual(new[name]["audit"], old[name]["audit"], name)
            self.assertEqual(new[name]["keys"], old[name]["keys"], name)
            self.assertEqual(new[name]["eboot_sha256"], old[name]["eboot_sha256"])
            self.assertEqual(new[name]["source"], old[name]["source"])

    def test_every_remote_path_matches_the_att14_mapping(self):
        plan = self.s.plan()
        self.assertEqual(plan["files"], self.old.EXPECTED_VERIFIED)
        manifest = json.loads((ATT14 / "pack/manifest.json").read_text())
        pack_entries = [e for e in manifest["entries"] if e["role"] != "config.run"]
        want = [self.old.remote(e) for e in pack_entries]
        for tree, path in (("london", ATT14 / "london/london-manifest.json"),
                           ("npc", ATT14 / "npc/npc-manifest.json")):
            doc = json.loads(path.read_text())
            want += [e["remote"] for e in doc["entries"]]
        got = [e["remote"] for e in plan["entries"]]
        self.assertEqual(got, want)
        # ... and the hashes travel with the paths.
        by_remote = {e["remote"]: e for e in plan["entries"]}
        for e in pack_entries:
            self.assertEqual(by_remote[self.old.remote(e)]["sha256"], e["sha256"])
        self.assertEqual(plan["bytes"], sum(e["size"] for e in plan["entries"]))

    def test_the_pack_directory_totals_match_att14s_prepare_list(self):
        """att14's prepare uploaded every manifest entry except the per-arm
        config, then London, then NPC; the directory totals must be the same."""
        manifest = json.loads((ATT14 / "pack/manifest.json").read_text())
        want = {}
        for e in manifest["entries"]:
            if e["role"] == "config.run":
                continue
            parent = self.old.remote(e).rsplit("/", 1)[0]
            slot = want.setdefault(parent, {"files": 0, "bytes": 0})
            slot["files"] += 1
            slot["bytes"] += e["size"]
        for path in ("london/london-manifest.json", "npc/npc-manifest.json"):
            for e in json.loads((ATT14 / path).read_text())["entries"]:
                parent = e["remote"].rsplit("/", 1)[0]
                slot = want.setdefault(parent, {"files": 0, "bytes": 0})
                slot["files"] += 1
                slot["bytes"] += e["size"]
        new = {d["remote"]: {"files": d["files"], "bytes": d["bytes"]}
               for d in self.s.plan()["directories"]}
        self.assertEqual(new, want)
        # The staged deployment plan is the same list plus the per-arm config,
        # which prepare never uploads from the pack.
        plan = json.loads((ATT14 / "pack/deployment-plan.json").read_text())
        for d in plan["directories"]:
            self.assertIn(d["remote"], new)
            extra = 1 if d["remote"] == "ux0:/data/amr" else 0
            self.assertEqual(new[d["remote"]]["files"], d["files"] - extra, d["remote"])
            self.assertLessEqual(new[d["remote"]]["bytes"], d["bytes"], d["remote"])

    def test_dry_run_walks_the_plan_against_the_fake_server(self):
        """The same session, relocated to a scratch out dir (absolute pack and
        archive roots, no prior receipts), prepared against the fake with the
        transfers recorded instead of made."""
        data = json.loads(SESSION_FILE.read_text())
        scratch = Path(tempfile.mkdtemp(prefix="amr-att14-dryrun."))
        data["out"] = str(scratch)
        data["pack"]["root"] = str(ATT14 / "pack")
        for tree in data["trees"]:
            tree["root"] = str(ATT14 / tree["root"])
        data["candidate"]["archive"] = str(ATT14 / "build")
        data["prior_receipts"] = []
        data.pop("prior_rollover", None)
        s = sessions.Session(sessions.normalise(data), scratch / "session.json")
        scratch.joinpath("slot.json").write_text(json.dumps(
            {"owner": "AMR", "alice_return_verified": True, "deadline_epoch":
             __import__("time").time() + 7200}))
        driver.SESSION = s
        factory = support.Factory()
        driver.SESSION_FACTORY = factory
        try:
            plan = driver.plan(dry_run=True)
        finally:
            driver.SESSION = None
        self.assertEqual(factory.store["files"], {})
        puts = [op["remote"] for op in plan["dry_run_ops"] if op["op"] == "put"]
        self.assertEqual(puts, [e["remote"] for e in plan["entries"]])
        self.assertEqual(plan["dry_run"]["puts"], self.old.EXPECTED_VERIFIED)
        self.assertEqual([e["remote"] for e in plan["entries"]],
                         self._att14_remote_order())


    def _att14_remote_order(self):
        """The order att14's prepare uploaded in: pack manifest order (minus the
        per-arm config), then London, then NPC."""
        manifest = json.loads((ATT14 / "pack/manifest.json").read_text())
        order = [self.old.remote(e) for e in manifest["entries"]
                 if e["role"] != "config.run"]
        for path in ("london/london-manifest.json", "npc/npc-manifest.json"):
            order += [e["remote"] for e in json.loads((ATT14 / path).read_text())["entries"]]
        return order


if __name__ == "__main__":
    unittest.main()
