"""Private 30 Hz Flight replay. Use the same character cook and boot revision in all runs."""
import csv
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]


@unittest.skipUnless(all(os.environ.get(k) for k in ("ME_SP01_DATA", "ME_FLIGHT_STAGE", "ME_ROUTE_BINARY")),
                     "needs ME_SP01_DATA, ME_FLIGHT_STAGE and ME_ROUTE_BINARY (me_auto_player)")
class Avenue(unittest.TestCase):
    def replay(self, seconds, *flags):
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder)
            route = out / "avenue.route"
            steps = (ROOT / "tools/routes/flight.route").read_text(encoding="utf-8")
            route.write_text(f"window Avenue {seconds}\n" + steps, encoding="utf-8")
            env = {k: v for k, v in os.environ.items() if not k.startswith("ME_")}
            env.update(dict.fromkeys(flags, "1"))
            env.update(ME_ROUTE_TICKS="1", ME_ROUTE_STATE_HASH="9999:264:265",
                       ME_LIGHT_TABLE=str(out / "light.tsv"), ME_LIGHT_EVERY="450")
            run = subprocess.run([os.environ["ME_ROUTE_BINARY"], os.environ["ME_SP01_DATA"],
                                  os.environ["ME_FLIGHT_STAGE"], route, out / "run"],
                                 env=env, capture_output=True, text=True, timeout=180)
            self.assertEqual(run.returncode, 0, run.stderr[-1500:])
            with (out / "run.ticks.csv").open(encoding="utf-8") as file:
                ticks = list(csv.DictReader(file))
            with (out / "run.state.tsv").open(encoding="utf-8") as file:
                states = {int(row[0]): row[2] for row in csv.reader(file, delimiter="\t") if len(row) > 2}
            with (out / "light.tsv").open(encoding="utf-8") as file:
                lights = [row for row in csv.DictReader(file, delimiter="\t") if row["frame"] == "450"]
            return ticks, states, lights

    def test_sun_on_first_person_arms(self):
        def arms(*flags):
            _, _, lights = self.replay(16, "ME_LEVEL_LIGHT", *flags)
            rows = [r for r in lights if r["person"] == "Mesh1p"]
            self.assertEqual(len(rows), 1, lights)
            return rows[0]

        lit = arms()
        self.assertEqual(lit, arms("ME_PEOPLE_SHADOWS"))
        # Captured player light before the secondary texture, distinct from the Mesh3p query.
        for key, value in zip(("red", "green", "blue", "lamp_red", "lamp_green", "lamp_blue", "dx", "dy", "dz"),
                              (.336090, .300038, .250904, 2.58689, 2.31364, 1.84005, .711445, .433501, .553103)):
            self.assertAlmostEqual(float(lit[key]), value, delta=.00001, msg=key)

    def test_street_spawn_precedes_recovery(self):
        off, a, _ = self.replay(32)
        on, b, _ = self.replay(32, "ME_CROWD")
        self.assertEqual(a[264], b[264])
        self.assertNotEqual(a[265], b[265])
        self.assertEqual(len(off), len(on))
        self.assertGreater(len(off), 944)
        self.assertEqual([x["frame"] for x in off], [x["frame"] for x in on])

        def first_change(keys):
            return next((int(x["frame"]) for x, y in zip(off, on) if any(x[k] != y[k] for k in keys)), None)

        self.assertEqual(first_change(off[0]), 943)
        self.assertEqual(first_change(("vel_x", "vel_y")), 943)
        self.assertEqual(first_change(("loc_x", "loc_y", "loc_z")), 944)


if __name__ == "__main__":
    unittest.main()
