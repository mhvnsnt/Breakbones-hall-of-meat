"""Integration check with a staged Flight cook. Use the first two checkpoints."""
import csv
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


@unittest.skipUnless(all(os.getenv(k) for k in ("ME_PLAYER_EXE", "ME_SP01_DATA", "ME_FLIGHT_STAGE")),
                     "requires the host runner, retail data and cooked stage")
class FlightLimit(unittest.TestCase):
    def test_limit_is_live(self):
        with tempfile.TemporaryDirectory() as root:
            route = Path(root) / "first.route"
            route.write_text("check Start 5\ncheck after_intro_flight 35\n", encoding="utf-8")

            def run(mode):
                output = Path(root) / (mode + ".tsv")
                env = dict(os.environ, ME_ROUTE_LIMIT=mode)
                for key in ("ME_ROUTE_DRAWS", "ME_ROUTE_HEAP"):
                    env.pop(key, None)
                result = subprocess.run([env["ME_PLAYER_EXE"], env["ME_SP01_DATA"],
                                         env["ME_FLIGHT_STAGE"], route, output],
                                        env=env, capture_output=True, timeout=120)
                with Path(str(output) + ".limit.tsv").open(encoding="utf-8") as file:
                    return result.returncode, list(csv.DictReader(file, delimiter="\t"))

            for mode in ("measure", "console"):
                status, rows = run(mode)
                self.assertEqual(status, 0)
                self.assertEqual(rows[0]["phase"], "enter")
                self.assertEqual(rows[-1]["phase"], "end")
                self.assertEqual(rows[-1]["checkpoint"], "after_intro_flight")
                for row in rows:
                    self.assertGreater(int(row["host_used"]), 0)
                    self.assertGreaterEqual(int(row["host_peak"]), int(row["host_used"]))
                    self.assertLessEqual(int(row["vita_used"]), int(row["vita_peak"]))
                    self.assertLessEqual(int(row["vita_peak"]), int(row["limit"]))
            status, rows = run("1")
            self.assertEqual(status, 1)
            self.assertEqual(rows[-1]["phase"], "over")
            self.assertEqual(rows[-1]["frame"], "0")
            self.assertGreater(int(rows[-1]["vita_used"]), int(rows[-1]["limit"]))


if __name__ == "__main__":
    unittest.main()
