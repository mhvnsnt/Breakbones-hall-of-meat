"""The languages of the converter: which ones, and what lies on the card for them."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import me_languages as tool


class Languages(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = Path(self.dir.name)
        self.game = self.root / "pc"
        for part, codes in (("TdGame", "INT FRA POL CZE POR"), ("Engine", "INT FRA POL CZE")):
            for code in codes.split():
                (self.game / part / "Localization" / code).mkdir(parents=True)
                (self.game / part / "Localization" / code / ("a." + code.lower())).write_text(code)
        (self.game / "Engine/Config").mkdir()
        self.base = self.game / "Engine/Config/BaseEngine.ini"
        self.base.write_text("[Engine.Engine]\nLanguage=int\n")
        (self.game / "TdGame/Config").mkdir()
        (self.game / "TdGame/Config/DefaultGame.ini").write_text("[a]\n")
        (self.game / "TdGame/Config/notes.txt").write_text("not settings")

    def test_the_language_of_the_pc_game_comes_without_asking(self):
        self.assertEqual(tool.choose(self.game, ""), ["INT"])
        mine = self.root / "TdEngine.ini"
        mine.write_text("[Engine.Engine]\r\nLanguage=pol\r\n", encoding="utf-16")
        self.assertEqual(tool.choose(self.game, "", mine), ["POL"])
        for other in ("jpn", "deu"):  # not one of ours, and one whose texts this game does not have
            mine.write_text(f"Language={other}\n")
            self.assertEqual(tool.choose(self.game, "", mine), ["INT"])
        self.base.unlink()
        self.assertEqual(tool.choose(self.game, ""), ["INT"])

    def test_the_player_asks(self):
        self.assertEqual(tool.choose(self.game, "pol, CZE pol"), ["POL", "CZE"])
        for bad in ("JPN", "RUS"):
            with self.assertRaises(SystemExit):
                tool.choose(self.game, bad)
        self.assertEqual(tool.with_voices(["POL", "CZE"]), ["POL", "INT"])
        self.assertEqual(tool.with_voices(["FRA"]), ["FRA"])

    def test_the_card(self):
        fonts, out = self.root / "fonts", self.root / "card"
        fonts.mkdir()
        (fonts / "UI_Fonts_Final_POL.upk").write_bytes(b"letters")
        tool.card(self.game, out, ["POL", "POR"], fonts, None, [])
        self.assertEqual((out / "languages.txt").read_text(), "POL\nPOR\n")
        self.assertEqual((out / "menus/POL/UI_Fonts_Final.upk").read_bytes(), b"letters")
        self.assertFalse((out / "menus/POR").exists())
        settings = sorted(p.relative_to(out).as_posix() for p in (out / "game").glob("*/Config/*"))
        self.assertEqual(settings, ["game/Engine/Config/BaseEngine.ini", "game/TdGame/Config/DefaultGame.ini"])
        texts = sorted(p.relative_to(out).as_posix() for p in (out / "game").rglob("a.*"))
        self.assertEqual(texts, ["game/Engine/Localization/INT/a.int", "game/Engine/Localization/POL/a.pol",
                                 "game/TdGame/Localization/INT/a.int", "game/TdGame/Localization/POL/a.pol",
                                 "game/TdGame/Localization/POR/a.por"])
        self.base.unlink()
        with self.assertRaises(SystemExit):
            tool.card(self.game, out, ["POL"], fonts, None, [])


if __name__ == "__main__":
    unittest.main()
