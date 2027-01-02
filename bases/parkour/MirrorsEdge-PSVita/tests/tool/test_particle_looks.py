"""Check the bytes produced by the particle cooker, including Windows newline handling."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


@unittest.skipUnless(os.getenv("ME_COOK_PARTICLES") and os.getenv("ME_SP01_DATA"),
                     "requires ME_COOK_PARTICLES and ME_SP01_DATA")
class ParticleLooks(unittest.TestCase):
    def test_looks_lf(self):
        data = Path(os.environ["ME_SP01_DATA"])
        with tempfile.TemporaryDirectory() as out:
            subprocess.run([os.environ["ME_COOK_PARTICLES"], data / "plain", data / "game",
                            out, "--size", "16", "--tile", "16"], check=True, stdout=subprocess.DEVNULL)
            table = (Path(out) / "looks.tsv").read_bytes()
            self.assertEqual(table.count(b"\r"), 0)
            self.assertTrue(table.startswith(b"looks 5\n"))
            self.assertGreater(table.count(b"\n"), 1)
            self.assertTrue(table.endswith(b"\n"))


if __name__ == "__main__":
    unittest.main()
