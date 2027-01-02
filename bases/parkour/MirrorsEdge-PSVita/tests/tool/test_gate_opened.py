"""What the program opens is in the package, or a line says why not."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from gates import opened  # noqa: E402

SOURCE = """#include "core/names.txt"
// fopen(ROOT "/ui/old.fx")
fopen(ROOT "/ui/taser.fx", "rb"); load(ROOT "/ui"); log(ROOT "/boot.log"); there(ROOT "/fast.flag");
load(std::string(root) + "/menus/city/Main" + ".vsc"); load(join(folder, "me_ui.pak"));
"""


class Opened(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.src = Path(folder.name)
        (self.src / "src/vita").mkdir(parents=True)
        (self.src / "src/vita/app.cpp").write_text(SOURCE)
        (self.src / "src/vita/other.cpp").write_text('load(ROOT "/other.fx");')
        self.rule = dict(root=["ROOT", r"std::string\(root\)"], sources=["src/vita"], kinds=["fx", "pak", "txt"],
                         other_sources=["src/vita/other.cpp"], not_packed={"/boot.log": "a log"})

    def reds(self, *files):
        return {code: sorted(items) for code, items in opened.check(dict(opens=self.rule), self.src, set(files)).reds.items()}

    def test_a_file_that_the_package_lacks_is_red_by_its_name(self):
        self.assertEqual(self.reds("ui/me_ui.pak", "menus/city/Main.vsc"), {"opened-not-packed": ["/ui/taser.fx"]})
        self.assertEqual(self.reds("menus/city/Main.vsc", "ui/taser.fx"), {"opened-not-packed": ["me_ui.pak"]})
        self.assertEqual(self.reds("ui/me_ui.pak", "ui/taser.fx"), {"opened-not-packed": ["/menus/city/Main"]})
        self.assertEqual(self.reds("ui/me_ui.pak", "ui/taser.fx", "menus/city/Main.vsc"), {})

    def test_a_reason_that_nobody_needs_is_red_and_an_empty_one_is_none(self):
        files = ("ui/me_ui.pak", "ui/taser.fx", "menus/city/Main.vsc")
        self.rule["not_packed"]["/ui/taser.fx"] = "can wait"
        self.assertEqual(self.reds(*files), {"not-packed-unused": ["/ui/taser.fx"]})
        self.rule["not_packed"] = {"/boot.log": ""}
        self.assertEqual(self.reds(*files), {"opened-not-packed": ["/boot.log"], "not-packed-unused": ["/boot.log"]})

    def test_a_game_without_the_table_is_not_judged(self):
        self.assertEqual(opened.check({}, self.src, set()).code, 0)


if __name__ == "__main__":
    unittest.main()
