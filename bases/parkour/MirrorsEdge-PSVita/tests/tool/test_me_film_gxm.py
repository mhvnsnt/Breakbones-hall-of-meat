"""Run the Vita driver's open and close paths with a host stand-in for the SDK."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class FilmDriver(unittest.TestCase):
    def test_consumers_finish_before_decoder_release(self):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            for name in ("psp2/gxm", "psp2/audioout", "psp2/avplayer", "psp2/kernel/sysmem",
                         "psp2/kernel/threadmgr", "psp2/sysmodule", "malloc", "vita/render"):
                header = folder / (name + ".h")
                header.parent.mkdir(parents=True, exist_ok=True)
                header.touch()
            binary = folder / "film"
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-I", folder, "-I", ROOT / "src",
                            ROOT / "tests/tool/film_gxm_host.cpp", "-o", binary], check=True)
            subprocess.run([binary], check=True, timeout=10)
