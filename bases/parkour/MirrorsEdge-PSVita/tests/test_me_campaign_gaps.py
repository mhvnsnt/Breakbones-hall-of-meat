"""What a prefab holds is not in the level: 26 panes of a class that never plays came from there."""
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import me_campaign_gaps as gaps  # noqa: E402
from me_audit import Export, Package  # noqa: E402

IMPORTS = ["Level", "Prefab", "Pane", "Prop", "Bot"]


def export(kind, outer):
    return Export(-1 - IMPORTS.index(kind), kind, 0, 0, outer, 0, 0)


class Placed(unittest.TestCase):
    def test_what_a_prefab_holds_is_not_placed(self):
        exports = [export("Level", 0), export("Prefab", 0), export("Pane", 2), export("Prop", 1), export("Prop", 3)]
        package = Package(memoryview(b""), [], IMPORTS, [], exports)
        with mock.patch.object(gaps, "read_package", return_value=package):
            _, count = gaps.classes(Path("chapter/level.me1"))
        self.assertEqual(count["Prop"], 1)
        self.assertNotIn("Pane", count)
        self.assertEqual(count["Bot"], 0)  # only named, such as one to spawn
        self.assertIn("Bot", count)


if __name__ == "__main__":
    unittest.main()
