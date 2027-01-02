#!/usr/bin/env python3
"""The produced att16 session, against the offline fake device.

`driver.py make-session` writes `amr-data/console-att16-<cand>/att16.json`; this
test proves that the file it wrote is runnable as it stands: every pin verifies,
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

ATT16 = Path("/Users/anezium/vita-j0/madness-spike/amr-data/console-att16-d505ea1")
SESSION_FILE = ATT16 / "att16.json"


@unittest.skipUnless(SESSION_FILE.exists() and
                     (ATT16 / "pack/app/shaders/tex_f.gxp").is_file(),
                     "the att16 session payload is not staged on this host")
class Att16SessionTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data = json.loads(SESSION_FILE.read_text())
        cls.s = sessions.Session.load(SESSION_FILE)

    def test_the_pins_verify_and_the_files_add_up(self):
        summary = self.s.verify()
        self.assertEqual(summary["candidate"], "d505ea1b47f6a2728c08375142d18c41c47a4715")
        self.assertEqual(summary["files"], 1126)
        self.assertEqual(summary["trees"],
                         {"london": 13, "npc": 22, "shaders": 9, "probes": 1})
        # The scene is REPORT-CG's corrected-winding file, not a scene the tool
        # guessed.
        self.assertEqual(self.s.pack["scene"]["sha256"],
                         "a9888f79cf16b4064ac586e2f483f569ecc4d50eccc7de0cff3b3cbc917d1349")
        # The probe grid is pinned where it was actually staged.
        self.assertEqual(self.s.pack["probes"]["tree"], "probes")

    def test_the_three_arms_are_the_slot_in_order(self):
        self.assertEqual([a["name"] for a in self.data["arms"]],
                         ["fixed", "nomips", "attended"])
        binding = json.loads((ATT16 / "bindings.json").read_text())
        cfg = self.data["defaults"]["cfg"]
        self.assertEqual(binding["fixed"]["config_text"], cfg)
        self.assertEqual(binding["nomips"]["config_text"], cfg + "scene_mips 0\n")
        self.assertEqual(binding["fixed"]["audit"]["line"],
                         "render: render_audit normal scene_cull 1 scene_cull_flip 0")
        self.assertEqual(binding["nomips"]["expected_shader_sizes"]["tex_lit_f_post"],
                         872)
        self.assertEqual(binding["attended"]["config_text"],
                         "mode game\nautopilot 0\nstart checkpoint\nticks 40000\n"
                         "every 30\nprofile 0\nbitdump 0\npad_record 1\n"
                         "grade_mode post\nrender_scale 0.85\n")
        # fixed and nomips A/B CK's level chains on the same paced arm.
        self.assertEqual(self.data["arms"][1]["keys"], [["scene_mips", "0"]])
        self.assertEqual(self.data["arms"][1]["bit_match"], "fixed")
        self.assertEqual(self.data["stills"][2]["max_frame"], 860)

    def test_prepare_walks_the_plan_without_a_transfer(self):
        scratch = Path(tempfile.mkdtemp(prefix="amr-att16-dryrun."))
        data = json.loads(SESSION_FILE.read_text())
        data["out"] = str(scratch)
        data["pack"]["root"] = str(ATT16 / "pack")
        for tree in data["trees"]:
            tree["root"] = str(ATT16 / tree["root"])
        data["candidate"]["archive"] = str(ATT16 / "build")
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
        self.assertEqual(len(puts), 1126)
        # The application shaders and the probe grid are in the plan, at the
        # paths the runtime reads them from.
        self.assertIn("ux0:/app/AMRV00001/shaders/grade_post_f.gxp", puts)
        self.assertIn("ux0:/data/amr/vita-textures/irradiance.probes", puts)


if __name__ == "__main__":
    unittest.main()
