"""Run the real planner and session shell with local stand-ins, never a device."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import cores
import device

HERE = Path(__file__).resolve().parent

STUB = """import os
import runpy
import sys
script, *args = sys.argv[1:]
if script == "device.py" and args == ["plan"]:
    sys.argv.pop(0)
    runpy.run_path(script, run_name="__main__")
else:
    call = " ".join([script, *args])
    with open("calls", "a") as out:
        print(call, file=out)
    failures = {"device.py stage london": 1, "device.py run london-alc3-bits": 2,
                "cores.py after-london-alc3-bits": 3, "summarize.py": 1,
                "summarize.py boot-workers": 1, "summarize.py london-alc3-bits": 1}
    sys.exit(failures[call] if call in os.environ["FAIL"].split(";") else 0)
"""


class SessionTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.kit = Path(temp.name)
        for file in ("device.py", "kit_config.py", "manifest.py",
                     "run-session.sh", "stage-after-backup.sh"):
            shutil.copyfile(HERE / file, self.kit / file)
        (self.kit / "evidence/backup").mkdir(parents=True)
        (self.kit / "evidence/backup/manifest.json").write_text("{}")
        (self.kit / "stub.py").write_text(STUB)
        wrapper = self.kit / "python"
        # Use a standalone executable shim so subprocess signatures match the
        # real runner and the Python planner still runs from the copied kit.
        wrapper.write_text("#!/bin/sh\nexec " + '"' + sys.executable + '" stub.py "$@"\n')
        wrapper.chmod(0o755)
        self.arms = {"boot-workers": (360, 0), "london-alc3-bits": (900, 2),
                     "w1-start": (240, 2), "w1-fight-timing": (3950, 0)}
        for name, (ticks, probe) in self.arms.items():
            (self.kit / f"{name}.cfg").write_text(f"# comment\n\nticks {ticks}\nheap_high_water {probe}\n")

    def exercise(self, *failures):
        env = dict(os.environ, QUAL_PYTHON=str(self.kit / "python"),
                   QUAL_FFPROBE=shutil.which("true"), QUAL_QUIT_DELAY="0",
                   FAIL=";".join(failures), PYTHONDONTWRITEBYTECODE="1")
        proc = subprocess.run(["bash", "run-session.sh"], cwd=self.kit, env=env,
                              capture_output=True, text=True, timeout=30)
        calls = (self.kit / "calls").read_text().splitlines()
        status = (self.kit / "evidence/arm-status.tsv").read_text().splitlines()
        self.assertNotIn("device.py restore", calls)
        return proc, calls, status

    def test_deadlines_match_fit(self):
        with patch.object(device, "session", self.kit), patch.object(
            device, "arms", {name: device.arm_profile(name) for name in self.arms}
        ):
            self.assertEqual([device.arm_deadline(name) for name in self.arms],
                             [154, 392, 646, 1197])

    def test_flag_is_recorded_and_later_arms_run(self):
        proc, calls, status = self.exercise("summarize.py london-alc3-bits", "summarize.py")
        self.assertEqual(proc.returncode, 1, proc)
        self.assertEqual([row.split("\t")[1] for row in status[1:]],
                         ["boot-workers", "london-alc3-bits", "w1-fight-timing", "w1-start"])
        self.assertTrue(status[2].endswith("\tlondon-alc3-bits\t0\t1\t0"))
        self.assertEqual(calls[-1], "summarize.py")

    def test_optional_profiles_can_be_absent(self):
        (self.kit / "w1-fight-timing.cfg").unlink()
        proc, calls, _ = self.exercise()
        self.assertEqual(proc.returncode, 0, proc)
        self.assertNotIn("device.py stage w1fight", calls)
        self.assertIn("device.py run w1-start", calls)

    def test_driver_failure_quits_and_stops(self):
        proc, calls, status = self.exercise("device.py run london-alc3-bits")
        self.assertEqual(proc.returncode, 12, proc)
        self.assertEqual(calls[-4:], ["device.py run london-alc3-bits", "device.py quit",
                                     "summarize.py london-alc3-bits", "cores.py after-london-alc3-bits"])
        self.assertTrue(status[-1].endswith("\tlondon-alc3-bits\t2\t0\t0"))

    def test_core_failure_stops(self):
        proc, calls, status = self.exercise("cores.py after-london-alc3-bits")
        self.assertEqual(proc.returncode, 13, proc)
        self.assertEqual(calls[-1], "cores.py after-london-alc3-bits")
        self.assertTrue(status[-1].endswith("\tlondon-alc3-bits\t0\t0\t3"))

    def test_boot_flag_stops(self):
        proc, calls, _ = self.exercise("summarize.py boot-workers")
        self.assertEqual(proc.returncode, 14, proc)
        self.assertEqual(calls[-1], "cores.py after-boot-workers")

    def test_stage_failure_stops(self):
        proc, calls, status = self.exercise("device.py stage london")
        self.assertEqual(proc.returncode, 11, proc)
        self.assertEqual(calls, ["cores.py before", "device.py stage london"])
        self.assertEqual(len(status), 1)


class CoreCheckTests(unittest.TestCase):
    def test_only_new_coredumps_are_read_back(self):
        class Card:
            files = {"psp2core-1-0xaaaa-eboot.bin.psp2dmp": b"old"}
            calls = []

            def execute(self, verb, *args):
                self.calls.append(verb)
                if verb == "list":
                    return "\n".join(f"-rw-r--r-- 1 user group {len(blob)} Dec 02 12:00 {name}"
                                     for name, blob in self.files.items())
                self.assert_read(verb, *args)

            def assert_read(self, verb, remote, local):
                if verb != "get":
                    raise AssertionError(f"unexpected card operation {verb}")
                Path(local).write_bytes(self.files[remote.removeprefix("ux0:/data/")])

        card = Card()
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp) / "cores"
            self.assertFalse(cores.check(card, out, "before")["new"])
            self.assertFalse(cores.check(card, out, "after-boot-workers")["new"])
            new = "psp2core-2-0xbbbb-eboot.bin.psp2dmp"
            card.files[new] = b"new"
            result = cores.check(card, out, "after-w1-start")
            self.assertEqual(list(result["new"]), [new])
            self.assertEqual((out / new).read_bytes(), b"new")
            self.assertEqual(card.calls, ["list", "list", "list", "get", "get"])


if __name__ == "__main__":
    unittest.main()
