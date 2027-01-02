#!/usr/bin/env python3
"""Offline tests for tools/console/driver.py.

No socket, no ffmpeg, no console: the FTP server is a dict (support.py), the
1338 launch port is a recorder and the log is the fixture format.  Covered: the
full bind/prepare/install/run/restore sequence, restore after a failed arm, the
time guard, resume after a restore, prepare refusing an open arm, and `record`.

Run:
    python3 -m unittest discover -s tests/console -v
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
import session as sessions  # noqa: E402
import support  # noqa: E402


class Clock:
    """A monotonic fake clock: every read advances one second."""
    t = 1_000_000.0
    real = time

    @classmethod
    def time(cls):
        cls.t += 1.0
        return cls.t

    @classmethod
    def monotonic(cls):
        cls.t += 1.0
        return cls.t

    @staticmethod
    def sleep(seconds):
        return None


class Video:
    pid = 4242
    returncode = 0

    def poll(self):
        return None

    def send_signal(self, *a):
        pass

    def wait(self, timeout=None):
        return 0


class ConsoleTest(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="amr-console-test."))
        self.tree = support.Tree(self.root)
        self.s = self.tree.session
        driver.SESSION = self.s
        driver.SESSION_FACTORY = support.Factory()
        driver.CONNECT = support.FakeSocketModule.create_connection
        driver.time = Clock
        self.captures = []
        driver.capture = self._capture

    def tearDown(self):
        driver.time = time
        driver.SESSION = None
        driver.capture = support.__dict__.get("_unused", driver.capture)

    # -- helpers ----------------------------------------------------------
    def _capture(self, label):
        self.captures.append(label)
        (self.s.out / (label + ".png")).write_bytes(b"png-" + label.encode())

    def slot(self, seconds=7200, owner="AMR", verified=True):
        (self.s.out / "slot.json").write_text(json.dumps(
            {"owner": owner, "alice_return_verified": verified,
             "started_epoch": Clock.t, "deadline_epoch": Clock.t + seconds,
             "note": "test"}))

    def streams(self, arm_name, limits=None, arm_spec=None):
        spec = arm_spec or self.s.arm(arm_name).spec
        text = support.game_log(spec)
        factory = support.StreamingFactory(
            text, limits or [0, 95, 230, 790, 900, 900, 900, 900])
        # The device still holds the previous run's log; install fetches and
        # removes it, then every poll sees the next slice.
        factory.store["files"]["ux0:/data/amr/amr.log"] = b"previous-log"
        driver.SESSION_FACTORY = factory
        return text

    def leave_stills(self, arm):
        for still in support.STILLS:
            (self.s.out / (arm + "-" + still["name"] + ".png")).write_bytes(b"png")

    def install_and_run(self, arm, limits=None, arm_spec=None):
        self.streams(arm, limits, arm_spec)
        driver.install(arm)
        return driver.run(arm)

    # -- the whole sequence ----------------------------------------------
    def test_bind_prepare_install_run_summary_restore(self):
        self.slot()
        summary = driver.bind()
        self.assertEqual(summary["files"], len(self.s.entries()))
        self.assertEqual(summary["shaders"], 14)
        binding = json.loads((self.s.out / "bindings.json").read_text())
        self.assertEqual(binding["normal"]["config_text"], support.DEFAULT_CFG)
        self.assertEqual(binding["nocull"]["keys"], [["scene_cull", "0"]])
        self.assertEqual(binding["white"]["audit"]["line"],
                         "render: render_audit white scene_cull 1 scene_cull_flip 0")
        for name in self.s.arm_names:
            self.assertTrue((self.s.out / (name + "-run.cfg")).exists())

        self.slot()
        result = driver.prepare()
        self.assertEqual(result["files"], len(self.s.entries()))
        store = driver.SESSION_FACTORY.store
        self.assertEqual(len(store["files"]), len(self.s.entries()))
        # Every upload was read back and the read-back is the staged file.
        self.assertEqual(store["files"]["ux0:/app/AMRV00001/shaders/tex_lit_f.gxp"],
                         (self.s.pack_root() / "app/shaders/tex_lit_f.gxp").read_bytes())
        # The London and NPC trees went to their own destinations.
        self.assertIn("ux0:/data/amr/alice-london/alice.vsk", store["files"])
        self.assertIn("ux0:/data/amr/vita-npc/npc.manifest", store["files"])
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["phase"], "assets-verified")
        self.assertEqual(len(st["verified"]), len(self.s.entries()))

        # An installed arm refuses a second prepare; rewind the phase so the
        # rest of the sequence installs normally.
        driver.install("normal")
        with self.assertRaises(AssertionError):
            driver.prepare()
        st = json.loads(driver.state_path().read_text())
        st["phase"] = "assets-verified"
        st["installed"] = None
        driver.save(st)

        row = self.install_and_run("normal")
        self.assertEqual(row["result"], "ok")
        self.assertTrue(row["normal_exit"])
        self.assertEqual(row["bit_match"]["frames"], 900)
        self.assertEqual([st["still"] for st in row["stills"]], ["s1", "s2", "s3"])
        self.assertEqual(row["unknown_lines"], 0)
        self.assertIn("normal-after-exit", self.captures)
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["phase"], "normal-complete")
        self.assertTrue(st["after_exit_observed"] is False)

        driver.summary()  # host only; must not raise

        # The second paced arm needs normal's normal exit, not its result.
        row2 = self.install_and_run("nocull")
        self.assertTrue(row2["bit_match"]["identical"])
        self.assertEqual(row2["bit_match"]["against"], "normal")
        self.assertEqual(row2["render_audit"]["scene_cull"], 0)

        # A full restore puts the original eboot back and reads it back.
        store["files"]["ux0:/app/AMRV00001/eboot.bin"] = b"ORIGINAL-EBOOT"
        store["files"]["ux0:/data/amr/autoexit"] = b"ORIGINAL-MARKER"
        st = json.loads(driver.state_path().read_text())
        st["after_exit_observed"] = True
        driver.save(st)
        driver.restore(full=True)
        self.assertEqual(store["files"]["ux0:/app/AMRV00001/eboot.bin"], b"ORIGINAL-EBOOT")
        self.assertEqual(store["files"]["ux0:/data/amr/autoexit"], b"ORIGINAL-MARKER")
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["phase"], "restored")
        self.assertEqual(st["restore_mode"], "full")
        self.assertNotIn("install_retained", st)
        self.assertEqual(st["restored_rounds"], 1)
        with self.assertRaises(AssertionError):
            driver.restore()  # nothing left to restore

    # -- a failed non-safety check does not strand the slot ---------------
    def test_failure_is_recorded_and_next_arm_installs(self):
        self.slot()
        driver.bind()
        driver.prepare()
        # The device reports grade_mode off while the arm expects post.
        bad = dict(self.s.arm("normal").spec)
        bad["grade_mode"] = "off"
        bad["audit"] = ["normal", 1, 0]
        self.streams("normal", arm_spec=bad)
        driver.install("normal")
        with self.assertRaises(AssertionError) as caught:
            driver.run("normal")
        self.assertIn("grade_mode", str(caught.exception))
        st = json.loads(driver.state_path().read_text())
        row = st["results"]["normal"]
        self.assertEqual(row["result"], "failed")
        self.assertTrue(row["normal_exit"])
        self.assertEqual(st["phase"], "normal-failed")
        # The after-exit image was still taken before the failure was raised.
        self.assertIn("normal-after-exit", self.captures)
        # And the next arm installs, because the run exited normally.
        self.streams("nocull")
        driver.install("nocull")
        self.assertEqual(json.loads(driver.state_path().read_text())["phase"],
                         "nocull-installed")
        # Restore still works after the failure.
        st = json.loads(driver.state_path().read_text())
        st["after_exit_observed"] = True
        driver.save(st)
        driver.restore()
        self.assertEqual(json.loads(driver.state_path().read_text())["phase"], "restored")

    def test_install_refused_after_an_abnormal_exit(self):
        self.slot()
        driver.bind()
        driver.prepare()
        self.streams("normal")
        driver.install("normal")
        st = json.loads(driver.state_path().read_text())
        st["results"]["normal"] = {"result": "failed", "normal_exit": False}
        st["phase"] = "normal-failed"
        driver.save(st)
        with self.assertRaises(AssertionError) as caught:
            driver.install("nocull")
        self.assertIn("must exit normally", str(caught.exception))

    # -- the time guard ---------------------------------------------------
    def test_time_guard_refuses_the_launch_and_allows_restore(self):
        self.slot()
        driver.bind()
        driver.prepare()
        driver.install("normal")
        self.slot(seconds=120)  # less than the session's 240 s guard
        result = driver.run("normal")
        self.assertTrue(result["refused"])
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["phase"], "normal-refused")
        self.assertEqual(st["time_refusals"][0]["arm"], "normal")
        self.assertNotIn("normal-after-exit", self.captures)
        # Restore is allowed from a refused phase without the coordinator flag.
        driver.restore()
        self.assertEqual(json.loads(driver.state_path().read_text())["phase"], "restored")

    def test_run_refuses_past_the_deadline(self):
        self.slot()
        driver.bind()
        driver.prepare()
        driver.install("normal")
        self.slot(seconds=-5)
        with self.assertRaises(AssertionError) as caught:
            driver.run("normal")
        self.assertIn("deadline", str(caught.exception))

    # -- resume -----------------------------------------------------------
    def test_resume_trusts_the_pack_id_and_rehashes_the_small_files(self):
        self.slot()
        driver.bind()
        driver.prepare()
        store = driver.SESSION_FACTORY.store
        # End the slot the way a completed session leaves it.
        st = json.loads(driver.state_path().read_text())
        st["phase"] = "restored"
        for row in st["changes"]:
            row["restored"] = True
        driver.save(st)
        puts_before = len(store["files"])
        result = driver.prepare()
        self.assertEqual(result["puts"], 0)  # the marker matched and every hash did
        self.assertEqual(len(store["files"]), puts_before)
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["resume_marker"], "match")

        # A missing pack-id marker means nothing is trusted: every entry is
        # read back and the marker is re-uploaded.
        del store["files"]["ux0:/data/amr/pack-id"]
        st["phase"] = "restored"
        driver.save(st)
        result = driver.prepare()
        self.assertEqual(result["puts"], 1)
        self.assertIn("ux0:/data/amr/pack-id", store["files"])
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["resume_marker"], "mismatch")

    def test_resume_reuploads_a_changed_small_file(self):
        self.slot()
        driver.bind()
        driver.prepare()
        store = driver.SESSION_FACTORY.store
        staged = (self.s.pack_root() / "app/shaders/tex_lit_f.gxp").read_bytes()
        store["files"]["ux0:/data/amr/alice-london/alice.vsk"] = b"changed"
        st = json.loads(driver.state_path().read_text())
        st["phase"] = "restored"
        for row in st["changes"]:
            row["restored"] = True
        driver.save(st)
        result = driver.prepare()
        # Only the file that differs is uploaded, and it is read back.
        self.assertEqual(result["puts"], 1)
        self.assertEqual(store["files"]["ux0:/data/amr/alice-london/alice.vsk"],
                         (self.tree.london / "data/amr/alice-london/alice.vsk").read_bytes())
        self.assertEqual(store["files"]["ux0:/app/AMRV00001/shaders/tex_lit_f.gxp"], staged)
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["resume_marker"], "match")
        self.assertEqual(st["resume_small_changed"], 1)
        self.assertEqual([r["remote"] for r in st["resume_replaced"]],
                         ["ux0:/data/amr/alice-london/alice.vsk"])

    def test_restore_keeps_the_verified_install_and_returns_the_marker(self):
        self.slot()
        driver.bind()
        driver.prepare()
        store = driver.SESSION_FACTORY.store
        store["files"]["ux0:/data/amr/autoexit"] = b"ORIGINAL-MARKER"
        store["files"]["ux0:/data/amr/run.cfg"] = b"operator cfg\n"
        driver.install("normal")
        pack_id = store["files"]["ux0:/data/amr/pack-id"]
        st = json.loads(driver.state_path().read_text())
        st["after_exit_observed"] = True
        driver.save(st)
        driver.restore()  # the coordinator's default: keep the install
        # The verified install is still on the device, byte for byte.
        self.assertEqual(store["files"]["ux0:/app/AMRV00001/eboot.bin"], self.tree.eboot)
        self.assertEqual(store["files"]["ux0:/data/amr/pack-id"], pack_id)
        self.assertEqual(store["files"]["ux0:/data/amr/collision/world.acc"],
                         self.tree.collision)
        self.assertIn("ux0:/data/amr/alice-london/alice.vsk", store["files"])
        self.assertIn("ux0:/data/amr/vita-npc/npc.manifest", store["files"])
        self.assertIn("ux0:/app/AMRV00001/shaders/tex_lit_f.gxp", store["files"])
        # Only the operator's two small files came back, and were read back.
        self.assertEqual(store["files"]["ux0:/data/amr/autoexit"], b"ORIGINAL-MARKER")
        self.assertEqual(store["files"]["ux0:/data/amr/run.cfg"], b"operator cfg\n")
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["phase"], "restored")
        self.assertEqual(st["restore_mode"], "install-retained")
        retained = st["install_retained"]
        self.assertEqual(retained["pack_id"], self.tree.pack_id)
        self.assertEqual(retained["eboot_sha256"], support.sha(self.tree.eboot))
        self.assertEqual(retained["files"]["ux0:/app/AMRV00001/eboot.bin"],
                         support.sha(self.tree.eboot))
        self.assertEqual(retained["files"]["ux0:/data/amr/collision/world.acc"],
                         support.sha(self.tree.collision))
        self.assertIn("ux0:/data/amr/vita-npc/npc.manifest", retained["files"])
        self.assertNotIn("ux0:/data/amr/autoexit", retained["files"])
        self.assertNotIn("ux0:/data/amr/run.cfg", retained["files"])

    def test_restore_full_puts_the_old_install_back(self):
        self.slot()
        driver.bind()
        driver.prepare()
        store = driver.SESSION_FACTORY.store
        store["files"]["ux0:/app/AMRV00001/eboot.bin"] = b"ORIGINAL-EBOOT"
        store["files"]["ux0:/data/amr/autoexit"] = b"ORIGINAL-MARKER"
        driver.install("normal")
        self.assertEqual(store["files"]["ux0:/app/AMRV00001/eboot.bin"], self.tree.eboot)
        st = json.loads(driver.state_path().read_text())
        st["after_exit_observed"] = True
        driver.save(st)
        driver.restore(full=True)
        self.assertEqual(store["files"]["ux0:/app/AMRV00001/eboot.bin"], b"ORIGINAL-EBOOT")
        self.assertEqual(store["files"]["ux0:/data/amr/autoexit"], b"ORIGINAL-MARKER")
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["restore_mode"], "full")
        self.assertNotIn("install_retained", st)

    def test_the_retained_restore_is_refused_for_another_app(self):
        self.slot()
        driver.bind()
        driver.prepare()
        driver.install("normal")
        st = json.loads(driver.state_path().read_text())
        st["after_exit_observed"] = True
        driver.save(st)
        data = json.loads(json.dumps(self.s.data))
        data["device"]["app"] = "ALICELG01"
        driver.SESSION = sessions.Session(sessions.normalise(data), self.s.path)
        try:
            with self.assertRaises(AssertionError) as caught:
                driver.restore()
        finally:
            driver.SESSION = self.s
        self.assertIn("AMRV00001", str(caught.exception))
        # The full revert still covers that app.
        driver.SESSION = sessions.Session(sessions.normalise(data), self.s.path)
        try:
            driver.restore(full=True)
        finally:
            driver.SESSION = self.s
        self.assertEqual(json.loads(driver.state_path().read_text())["restore_mode"],
                         "full")

    def test_prepare_resumes_on_a_retained_install(self):
        self.slot()
        driver.bind()
        driver.prepare()
        driver.install("normal")
        st = json.loads(driver.state_path().read_text())
        st["after_exit_observed"] = True
        st["results"]["normal"] = {"result": "ok", "normal_exit": True}
        st["phase"] = "normal-complete"
        driver.save(st)
        driver.restore()  # retained: the pack id and every install file stay
        result = driver.prepare()
        small = [e for e in self.s.entries() if e.role == "shader.app" or e.tree]
        # No pack body is uploaded or read: the marker plus one read per small
        # file, seconds instead of the quarter-hour att16 spent.
        self.assertEqual(result["puts"], 0)
        self.assertEqual(result["gets"], len(small) + 1)
        self.assertEqual(result["resume"], "install_retained")
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["resume_marker"], "match")
        self.assertEqual(st["resume_small_changed"], 0)
        self.assertEqual(st["resume_stats"]["puts"], 0)
        self.assertGreater(len(self.s.entries()) - len(small), 0)

    # -- record -----------------------------------------------------------
    def test_record_reapplies_the_checks_without_the_device(self):
        self.slot()
        driver.bind()
        driver.prepare()
        self.streams("normal")
        driver.install("normal")
        # The run finished but the live check rejected it: fetch the valid log
        # is what the coordinator does, then records it.
        text = support.game_log(self.s.arm("normal").spec)
        (self.s.out / "normal.log").write_text(text)
        self.leave_stills("normal")
        st = json.loads(driver.state_path().read_text())
        st["results"]["normal"] = {"result": "failed", "failure": "parser",
                                   "normal_exit": True}
        st["phase"] = "normal-failed"
        driver.save(st)
        row = driver.record("normal")
        self.assertEqual(row["result"], "ok")
        self.assertIsNotNone(row["recorded_by"])
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["phase"], "normal-complete")

    def test_the_startup_phase_lines_are_required_when_the_session_names_them(self):
        self.slot()
        driver.bind()
        driver.prepare()
        self.s.expect["startup_phases"] = ["load", "link", "instantiate",
                                          "collision", "startup"]
        row = self.install_and_run("normal")
        for phase in ("load", "link", "instantiate", "collision", "startup"):
            self.assertIn(phase, row["startup_phases_ms"])
        # A phase the log lacks fails that arm by name, not silently.
        self.s.expect["startup_phases"] = ["load", "warmup"]
        self.streams("nocull")
        driver.install("nocull")
        with self.assertRaises(AssertionError) as caught:
            driver.run("nocull")
        self.assertIn("warmup", str(caught.exception))

    def test_an_unknown_log_line_is_recorded_not_fatal(self):
        self.slot()
        driver.bind()
        driver.prepare()
        text = support.game_log(self.s.arm("normal").spec)
        text = text.replace("game class AliceGame.AliceGameInfo",
                            "render: brand new diagnostic 1 2 3\n"
                            "game class AliceGame.AliceGameInfo")
        factory = support.StreamingFactory(text, [0, 95, 230, 790, 900, 900])
        factory.store["files"]["ux0:/data/amr/amr.log"] = b"previous"
        driver.SESSION_FACTORY = factory
        driver.install("normal")
        row = driver.run("normal")
        self.assertEqual(row["result"], "ok")
        self.assertEqual(row["unknown_lines"], 1)
        self.assertIn("brand new diagnostic", row["unknown_samples"][0])

    def test_attended_session_acquires_the_marker_and_restores_it(self):
        self.slot()
        driver.bind()
        driver.prepare()
        store = driver.SESSION_FACTORY.store
        store["files"]["ux0:/data/amr/autoexit"] = b"ORIGINAL-MARKER"
        text = support.game_log(self.s.arm("attended").spec)
        factory = support.StreamingFactory(text, [900, 900])
        factory.store["files"].update(store["files"])
        factory.store["files"]["ux0:/data/amr/amr.log"] = b"previous"
        # pad_record wrote the live transcript on the device.
        factory.store["files"]["ux0:/data/amr/pad.txt"] = support.PAD.encode()
        driver.SESSION_FACTORY = factory
        original_popen = driver.subprocess.Popen
        driver.subprocess.Popen = lambda *a, **k: Video()
        try:
            driver.install("attended")
            self.assertNotIn("ux0:/data/amr/autoexit", factory.store["files"])
            row = driver.run("attended")
        finally:
            driver.subprocess.Popen = original_popen
        self.assertEqual(row["result"], "ok")
        self.assertIsNone(row.get("bit_match"))  # no bit dump on the attended arm
        self.assertIn("attended-after-exit", self.captures)
        # The pad transcript was fetched GET only and validated before it was
        # recorded: three samples, the first and last row kept.
        self.assertEqual(row["pad"]["samples"], 3)
        self.assertEqual(row["pad"]["sha256"], support.sha(support.PAD.encode()))
        self.assertEqual(row["pad"]["first"], support.PAD.splitlines()[0])
        self.assertEqual(row["pad"]["last"], support.PAD.splitlines()[-1])
        self.assertTrue(factory.store["files"]["ux0:/data/amr/pad.txt"])
        self.assertTrue(row["stopped_by_start"])
        st = json.loads(driver.state_path().read_text())
        st["after_exit_observed"] = True
        driver.save(st)
        driver.restore()
        self.assertEqual(factory.store["files"]["ux0:/data/amr/autoexit"],
                         b"ORIGINAL-MARKER")

    def test_a_failed_attended_run_still_restores_the_operators_marker(self):
        self.slot()
        driver.bind()
        driver.prepare()
        store = driver.SESSION_FACTORY.store
        store["files"]["ux0:/data/amr/autoexit"] = b"OPERATOR-MARKER"
        # A live-pad log that reports pad errors: the attended arm fails after the
        # app exited normally (a non-safety failure), like a parser finding.
        spec = self.s.arm("attended").spec
        text = support.game_log(spec).replace("pad errors 0", "pad errors 3")
        factory = support.StreamingFactory(text, [900, 900])
        factory.store["files"].update(store["files"])
        factory.store["files"]["ux0:/data/amr/amr.log"] = b"previous"
        factory.store["files"]["ux0:/data/amr/pad.txt"] = support.PAD.encode()
        driver.SESSION_FACTORY = factory
        original_popen = driver.subprocess.Popen
        driver.subprocess.Popen = lambda *a, **k: Video()
        try:
            driver.install("attended")
            with self.assertRaises(AssertionError) as caught:
                driver.run("attended")
        finally:
            driver.subprocess.Popen = original_popen
        self.assertIn("input errors", str(caught.exception))
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["phase"], "attended-failed")
        self.assertIs(st["results"]["attended"]["normal_exit"], True)
        # The marker the install acquired is still off the device, and restore
        # puts the operator's own file back and reads it back.
        self.assertNotIn("ux0:/data/amr/autoexit", factory.store["files"])
        st["after_exit_observed"] = True
        driver.save(st)
        driver.restore()
        self.assertEqual(factory.store["files"]["ux0:/data/amr/autoexit"],
                         b"OPERATOR-MARKER")
        self.assertEqual(json.loads(driver.state_path().read_text())["phase"],
                         "restored")

    def test_a_bad_pad_transcript_fails_the_attended_arm(self):
        self.slot()
        driver.bind()
        driver.prepare()
        store = driver.SESSION_FACTORY.store
        text = support.game_log(self.s.arm("attended").spec)
        factory = support.StreamingFactory(text, [900, 900])
        factory.store["files"].update(store["files"])
        factory.store["files"]["ux0:/data/amr/amr.log"] = b"previous"
        # Five columns instead of six, and a pad byte past 255.
        factory.store["files"]["ux0:/data/amr/pad.txt"] = (
            b"0.0333333 0 128 128 128\n0.0333333 12 300 128 127 0\n")
        driver.SESSION_FACTORY = factory
        original_popen = driver.subprocess.Popen
        driver.subprocess.Popen = lambda *a, **k: Video()
        try:
            driver.install("attended")
            with self.assertRaises(AssertionError) as caught:
                driver.run("attended")
        finally:
            driver.subprocess.Popen = original_popen
        self.assertIn("pad row is not", str(caught.exception))

    def test_the_attended_arm_installs_after_a_paced_arm_that_exited(self):
        self.slot()
        driver.bind()
        driver.prepare()
        row = self.install_and_run("normal")
        self.assertTrue(row["normal_exit"])
        # Same slot, right after the paced arm: no fresh prepare needed, and the
        # next arm would still be refused if the paced arm had not exited.
        spec = self.s.arm("attended").spec
        factory = support.StreamingFactory(support.game_log(spec), [900])
        factory.store["files"].update(driver.SESSION_FACTORY.store["files"])
        factory.store["files"]["ux0:/data/amr/amr.log"] = b"previous-log"
        factory.store["files"]["ux0:/data/amr/pad.txt"] = support.PAD.encode()
        driver.SESSION_FACTORY = factory
        driver.install("attended")
        self.assertEqual(json.loads(driver.state_path().read_text())["phase"],
                         "attended-installed")
        self.assertNotIn("ux0:/data/amr/autoexit", factory.store["files"])

    def test_the_attended_arm_is_refused_after_an_abnormal_paced_exit(self):
        self.slot()
        driver.bind()
        driver.prepare()
        self.streams("normal")
        driver.install("normal")
        st = json.loads(driver.state_path().read_text())
        st["results"]["normal"] = {"result": "failed", "normal_exit": False}
        st["phase"] = "normal-failed"
        driver.save(st)
        with self.assertRaises(AssertionError) as caught:
            driver.install("attended")
        self.assertIn("normal exit", str(caught.exception))

    # -- the attended arm's own session rules ----------------------------
    def test_an_attended_arm_needs_the_pad_transcript_and_the_900_s_window(self):
        path = self.s.out / "session.json"
        data = json.loads(path.read_text())
        for arm in data["arms"]:
            if arm["name"] == "attended":
                arm["run_window"] = 240
        path.write_text(json.dumps(data, indent=1))
        driver.SESSION = sessions.Session.load(path)
        self.slot()
        with self.assertRaises(AssertionError) as caught:
            driver.bind()
        self.assertIn("900", str(caught.exception))
        for arm in data["arms"]:
            if arm["name"] == "attended":
                arm["run_window"] = 900
                arm["pad_record"] = 0
        path.write_text(json.dumps(data, indent=1))
        driver.SESSION = sessions.Session.load(path)
        with self.assertRaises(AssertionError) as caught:
            driver.bind()
        self.assertIn("pad_record", str(caught.exception))

    # -- the still windows and their fast poll ---------------------------
    def paced_session_with(self, **changes):
        """Reload the fixture session with per-arm changes.  Only keys that do
        not reach run.cfg can change here (bind has already written it)."""
        path = self.s.out / "session.json"
        data = json.loads(path.read_text())
        for arm in data["arms"]:
            if arm["name"] in changes:
                arm.update(changes[arm["name"]])
        path.write_text(json.dumps(data, indent=1))
        self.s = sessions.Session.load(path)
        driver.SESSION = self.s
        return self.s

    def test_poll_target_drops_to_the_fast_cadence_inside_a_still_window(self):
        spec = dict(self.s.arm("normal").spec, poll_interval=5.0)
        # Nothing taken yet: f0 is already inside s1's window (its witness is
        # f89 and the fast lead is 200 frames), so the very first polls are fast.
        self.assertEqual(driver.poll_target(spec, set(), 0), 0.5)
        self.assertEqual(driver.poll_target(spec, set(), 88), 0.5)
        # s1 and s2 taken: f500 is past s2's window (218+150) and before s3's
        # lead (780-200), so the base 5 s cadence is back.
        self.assertEqual(driver.poll_target(spec, {"s1", "s2"}, 500), 5.0)
        # ... and f580 opens s3's window.
        self.assertEqual(driver.poll_target(spec, {"s1", "s2"}, 580), 0.5)
        # A taken s3 stops the fast poll entirely.
        self.assertEqual(driver.poll_target(spec, {"s1", "s2", "s3"}, 780), 5.0)
        # The base cadence stands on its own for an arm with no stills.
        self.assertEqual(driver.poll_target(spec, set(), None), 5.0)

    def test_a_per_still_window_overrides_the_session_default(self):
        data = json.loads((self.s.out / "session.json").read_text())
        data["stills"][2].update({"fast_from": 700, "fast_poll": 1.0})
        self.s = sessions.Session(sessions.normalise(data),
                                  self.s.out / "session.json")
        driver.SESSION = self.s
        spec = dict(self.s.arm("normal").spec, poll_interval=5.0)
        self.assertEqual(driver.poll_target(spec, {"s1", "s2"}, 690), 5.0)
        self.assertEqual(driver.poll_target(spec, {"s1", "s2"}, 700), 1.0)

    def test_the_loop_polls_fast_just_before_each_window(self):
        self.slot()
        driver.bind()
        driver.prepare()
        self.paced_session_with(normal={"poll_interval": 5.0})
        targets = []
        real = driver.poll_target

        def spy(spec, taken, frame):
            target = real(spec, taken, frame)
            targets.append(round(target, 3))
            return target

        # install() consumes the first slice; the loop then sees 95 (s1), 230
        # (s2), 500 (a gap), 620 (s3's window), 790 (s3) and 900 (the exit).
        self.streams("normal", [0, 95, 230, 500, 620, 790, 900])
        driver.poll_target = spy
        try:
            driver.install("normal")
            row = driver.run("normal")
        finally:
            driver.poll_target = real
        self.assertEqual(row["result"], "ok")
        # The first poll is inside s1/s2's windows (0.5 s), the gap between the
        # grabs is back at the 5 s base cadence, and s3's window opens at f580.
        self.assertEqual(targets, [0.5, 5.0, 5.0, 0.5, 5.0])
        self.assertEqual([st["frame"] for st in row["stills"]], [95, 230, 790])
        self.assertTrue(all(st["while_running"] for st in row["stills"]))
        # Every grab landed inside its witness window even though the arm's base
        # cadence is 5 s (att15's s1 landed at f253 that way).
        for still, got in zip(self.s.stills, row["stills"]):
            self.assertLessEqual(still["frame"], got["frame"])
            self.assertLessEqual(got["frame"], still["frame"] + 150)

    def test_s3_is_guarded_by_its_upper_frame(self):
        self.slot()
        driver.bind()
        driver.prepare()
        # The witness is in the log at f870 but the app has ~1 s left: too late.
        self.streams("normal", [0, 95, 230, 870, 900])
        driver.install("normal")
        with self.assertRaises(AssertionError) as caught:
            driver.run("normal")
        self.assertIn("too late", str(caught.exception))
        # The landed frame is still recorded in the row.
        row = json.loads(driver.state_path().read_text())["results"]["normal"]
        self.assertEqual([s["still"] for s in row["stills"]], ["s1", "s2", "s3"])
        self.assertEqual(row["stills"][2]["frame"], 870)
        self.assertEqual(row["stills"][2]["overlay"], "F870")

    def test_s3_grabbed_after_the_exit_is_refused(self):
        self.slot()
        driver.bind()
        driver.prepare()
        # The end marker is in the log on the poll that sees the s3 witness.
        self.streams("normal", [0, 95, 230, 900, 900])
        driver.install("normal")
        with self.assertRaises(AssertionError) as caught:
            driver.run("normal")
        self.assertIn("after the app exited", str(caught.exception))

    def test_a_still_that_trails_its_witness_keeps_its_frame(self):
        self.slot()
        driver.bind()
        driver.prepare()
        # 500 for the first witness only: s1 lands 411 frames late.
        self.streams("normal", [0, 500, 500, 790, 900])
        driver.install("normal")
        with self.assertRaises(AssertionError) as caught:
            driver.run("normal")
        self.assertIn("outside 89..239", str(caught.exception))
        row = json.loads(driver.state_path().read_text())["results"]["normal"]
        self.assertEqual(row["stills"][0]["frame"], 500)
        self.assertTrue(row["stills"][0]["while_running"])

    # -- dry run ----------------------------------------------------------
    def test_dry_run_walks_the_plan_without_transferring(self):
        self.slot()
        driver.bind()
        factory = support.Factory()
        driver.SESSION_FACTORY = factory
        plan = driver.plan(dry_run=True)
        self.assertEqual(plan["dry_run"]["puts"], len(self.s.entries()))
        self.assertEqual(factory.store["files"], {})  # nothing was written
        puts = [o["remote"] for o in plan["dry_run_ops"] if o["op"] == "put"]
        self.assertEqual(puts, [e["remote"] for e in plan["entries"]])


if __name__ == "__main__":
    unittest.main()
