"""A moment kept as a plain number comes from one function, or two of them cannot be compared."""
from pathlib import Path
import re
import unittest

SRC = Path(__file__).resolve().parents[1] / "src"
# Nanoseconds of a profiler, and the time of a pose. None is compared with a deadline.
OTHERS = {"core/engine_clock.h", "core/perf.h", "core/script_profile.cpp", "vita/game_camera_probe.cpp"}
OTHER_CLOCK = re.compile(r"time_since_epoch|gettimeofday|CLOCK_MONOTONIC|sceRtcGetCurrent(Tick|Clock)"
                         r"|sceKernelGetSystemTime")


class OneClock(unittest.TestCase):
    def test_no_second_clock_gives_plain_numbers(self):
        found = {p.relative_to(SRC).as_posix() for p in SRC.rglob("*") if p.suffix in (".cpp", ".h", ".c")
                 and OTHER_CLOCK.search(p.read_text(encoding="utf-8", errors="replace"))}
        self.assertEqual({f for f in found if not f.startswith("host/")} - OTHERS, set())


if __name__ == "__main__":
    unittest.main()
