#!/usr/bin/env python3
"""The produced att17 session, against the offline fake device.

`driver.py make-session` writes `amr-data/console-att17-d740a26/att17.json`;
this test proves that the file it wrote is runnable as it stands: every pin
verifies (including the two caches cooked for this candidate's core revision),
every arm's run.cfg is the text the bind wrote, and prepare walks the whole
deployment plan against the fake server without a byte leaving the host.

Skipped when the session directory is not on this host.  The session is
relocated to a scratch output directory, so the staged tree is only read.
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

ATT17 = Path("/Users/anezium/vita-j0/madness-spike/amr-data/console-att17-d740a26")
SESSION_FILE = ATT17 / "att17.json"


@unittest.skipUnless(SESSION_FILE.exists(), "the att17 session is not on this host")
class Att17SessionTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data = json.loads(SESSION_FILE.read_text())
        cls.s = sessions.Session.load(SESSION_FILE)

    def test_the_pins_verify_including_the_cooked_caches(self):
        summary = self.s.verify()
        self.assertEqual(summary["candidate"],
                         "d740a26e77ed54c8c4b83b6f94729cd446d95648")
        self.assertEqual(summary["trees"],
                         {"london": 13, "npc": 22, "shaders": 9, "probes": 1})
        # The scene is REPORT-CG's corrected-winding file.
        self.assertEqual(self.s.pack["scene"]["sha256"],
                         "a9888f79cf16b4064ac586e2f483f569ecc4d50eccc7de0cff3b3cbc917d1349")
        # Both revision-bound caches are pinned to one core revision, and
        # every startup package has its AMB1 blob.
        core = self.s.pack["core_revision"]
        # CO moved src/core (door-jamb slide), so this is a new core revision;
        # both caches were re-cooked for it in this candidate's build.
        self.assertEqual(core, "e7c6233358baab444a664a8768e6bbe4eb93c38357bc2be6887d03b628846f44")
        self.assertEqual(self.s.data["expected_files"], 1150)
        self.assertEqual(self.s.pack["verified"], 1105)
        self.assertEqual(self.s.pack["collision"]["core_revision"], core)
        self.assertEqual(self.s.pack["bodies"]["core_revision"], core)
        self.assertEqual(self.s.pack["bodies"]["count"], 24)
        self.assertEqual(self.s.pack["bodies"]["bytes"], 7193859)
        for name in ("Core", "Engine", "GameFramework", "IpDrv", "GFxUI",
                     "Kynapse", "AliceGame", "Chapter1_L1_P",
                     "Chapter1_L1_Doctor_Ins"):
            self.assertIn(name, self.s.pack["bodies"]["packages"])

    def test_the_two_arms_are_the_slot_in_order(self):
        self.assertEqual([a["name"] for a in self.data["arms"]],
                         ["fixed", "attended"])
        binding = json.loads((ATT17 / "bindings.json").read_text())
        cfg = self.data["defaults"]["cfg"]
        self.assertEqual(binding["fixed"]["config_text"], cfg)
        self.assertEqual(binding["fixed"]["audit"]["line"],
                         "render: render_audit normal scene_cull 1 scene_cull_flip 0")
        self.assertEqual(binding["fixed"]["expected_shader_sizes"]["tex_lit_f_post"],
                         872)
        self.assertEqual(binding["attended"]["config_text"],
                         "mode game\nautopilot 0\nstart checkpoint\nticks 40000\n"
                         "every 30\nprofile 0\nbitdump 0\npad_record 1\n"
                         "grade_mode post\nrender_scale 0.85\n")
        self.assertEqual(self.data["stills"][2]["max_frame"], 860)
        # The fixed arm is a paced arm with the three stills; the startup phase
        # lines are required on its receipt.
        self.assertEqual(self.data["expect"]["startup_phases"],
                         ["load", "link", "instantiate", "collision", "startup"])

    @unittest.skipUnless((ATT17 / "READY.json").exists(),
                         "make-session writes READY.json after the offline tests")
    def test_ready_names_the_cooked_caches_and_the_retained_restore(self):
        ready = json.loads((ATT17 / "READY.json").read_text())
        checks = ready["checks"]
        cache = checks["cache_identity"]
        self.assertTrue(cache["collision"].endswith("collision/world.acc"))
        self.assertEqual(cache["blob_used"], cache["blob_packages"])
        self.assertEqual(cache["core_revision"], self.s.pack["core_revision"])
        # `ready` itself also covers this very test run, so it is the
        # coordinator's read of READY after make-session returns; here the
        # non-circular gates are checked one by one.
        self.assertEqual(checks["unit_failures"], 0)
        self.assertEqual(checks["ctest_passed"], len(checks["ctest_targets"]))
        self.assertEqual(checks["world_900_script_error_groups"], 0)
        self.assertTrue(str(checks["amr_run"]).startswith("two runs identical"))
        self.assertEqual(checks["bit_frames"], 900)
        self.assertTrue(checks["bind"]["ok"])
        policy = ready["one_slot"]["restore_policy"]
        self.assertIn("install_retained", policy)
        self.assertIn("restore --full", policy)
        sequence = ready["one_slot"]["sequence"]
        self.assertIn("install fixed", " ".join(sequence))
        self.assertIn("install attended", " ".join(sequence))
        self.assertNotIn("nomips", " ".join(sequence))

    def test_prepare_walks_the_plan_without_a_transfer(self):
        scratch = Path(tempfile.mkdtemp(prefix="amr-att17-dryrun."))
        data = json.loads(SESSION_FILE.read_text())
        data["out"] = str(scratch)
        data["pack"]["root"] = str(ATT17 / "pack")
        for tree in data["trees"]:
            tree["root"] = str(ATT17 / tree["root"])
        data["candidate"]["archive"] = str(ATT17 / "build")
        data["prior_receipts"] = []
        s = sessions.Session(sessions.normalise(data), scratch / "session.json")
        (scratch / "slot.json").write_text(json.dumps(
            {"owner": "AMR", "alice_return_verified": True,
             "deadline_epoch": __import__("time").time() + 7200}))
        factory = support.Factory()
        driver.SESSION, driver.SESSION_FACTORY = s, factory
        try:
            plan = driver.plan(dry_run=True)
        finally:
            driver.SESSION = None
        self.assertEqual(factory.store["files"], {})
        puts = [op["remote"] for op in plan["dry_run_ops"] if op["op"] == "put"]
        self.assertEqual(puts, [e.remote for e in s.entries()])
        # The AMB1 blobs, the collision cache and the app shaders are in the
        # plan at the paths the runtime reads them from.
        self.assertIn("ux0:/data/amr/packages/AliceGame.amb", puts)
        self.assertIn("ux0:/data/amr/collision/world.acc", puts)
        self.assertIn("ux0:/app/AMRV00001/shaders/grade_post_f.gxp", puts)


if __name__ == "__main__":
    unittest.main()
