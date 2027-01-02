import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import device_check

HEAD = "id\tside\tkind\tchapter\ttrigger\tbranch\twindow\texpected\n"
WHITE = "restart/white\tconsole\tcover\tC1\trestart\t-\t0-1.4\tffffff>=0.94\n"
VOICE = "voices\tconsole\tvoice\tC1\tcheckpoint:Office\t-\t0-10\tBot>=50\n"
NOMAT = "materials\tconsole\tnomat\tC1\t-\t-\t-\t0\n"
SPRITES = "smoke\tconsole\teffects\tC1\t-\t-\t-\tsprites\n"
MESHES = "far\tconsole\teffects\tC1\t-\t-\t-\tmeshes\n"


def frame(n, grey=80, points=144, quad="-", nomat=0, pixels=True):
    """One presented frame. `points` of it have the grey, the others are black."""
    grid = f"{grey:02x}" * 3 * points + "000000" * (144 - points) if pixels else "-"
    return f"device f={n} ev=- id=- quad={quad} grid={grid} nomat={nomat} ms={n * 100 // 3}\n"


def event(n, name, thing="-"):
    return f"device f={n} ev={name} id={thing} quad=- grid=- nomat=0 ms={n * 100 // 3}\n"


def scene(body, chapter="C1", start="Start", part=1):
    return f"device part={part} chapter={chapter} from={start}\n" + body


END = "device lost=0 longest_read_us=40\n"


def restart(shown):
    """A restart at frame 100, and the frames after it: shown(n) is the text of one."""
    return "device record: on\n" + scene(event(100, "restart") + "".join(shown(n) for n in range(100, 146))) + END


class DeviceCheck(unittest.TestCase):
    def check(self, log, cells=WHITE, side="console"):
        with tempfile.TemporaryDirectory() as d:
            Path(d, "expected.tsv").write_text("# why\n" + HEAD + cells)
            Path(d, "run").mkdir()
            Path(d, "run/boot.log").write_text("another line\n" + log)
            out = io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
                code = device_check.main([f"{d}/expected.tsv", "--side", side, f"{d}/run"])
            return code, out.getvalue()

    def assertRed(self, reason, log, *cell, **side):
        code, text = self.check(log, *cell, **side)
        self.assertEqual(code, 1, text)
        self.assertIn("RED " + reason, text)
        return text

    def test_a_white_flash_of_one_frame_is_found(self):
        code, text = self.check(restart(lambda n: frame(n, 255 if n == 107 else 80)))
        self.assertEqual((code, text.splitlines()), (0, ["ok restart/white: run: ffffff from 0.23 to 0.23 s"]))

    def test_a_picture_without_white_is_red_even_when_the_quad_was_asked_for(self):
        self.assertRed("cover-absent restart/white: run: frame 100: at most 0.31",
                       restart(lambda n: frame(n, quad="1.000,1.000,1.000,1.0000")))

    def test_half_a_white_picture_is_red(self):
        self.assertRed("cover-absent", restart(lambda n: frame(n, 255, points=120 if n < 110 else 0)))

    def test_text_over_the_white_is_accepted(self):
        self.assertEqual(self.check(restart(lambda n: frame(n, 255 if n < 110 else 80, points=135)))[0], 0)

    def test_white_that_never_goes_is_red(self):
        self.assertRed("cover-stays", restart(lambda n: frame(n, 255)))

    def test_a_record_that_stops_is_red(self):
        self.assertRed("no-pixels", scene(event(100, "restart") + frame(100, 255)) + END)
        self.assertRed("no-pixels", restart(lambda n: frame(n, pixels=False)))

    def test_an_event_that_did_not_happen_is_red_and_a_chapter_that_was_not_played_is_grey(self):
        self.assertRed("cell-not-run restart/white", scene(frame(1)) + END)
        code, text = self.check(scene(frame(1), chapter="C2") + END)
        self.assertEqual((code, text), (0, "GREY restart/white: no run of C1\n"))

    def test_the_start_of_a_scene_is_told_by_its_checkpoint(self):
        cell = WHITE.replace("\trestart\t", "\tstart:Start\t")
        shown = "".join(frame(n, 255 if n < 20 else 80) for n in range(1, 50))
        self.assertEqual(self.check(scene(shown) + END, cell)[0], 0)
        self.assertRed("cell-not-run", scene(shown, start="Office") + END, cell)

    def test_a_host_is_judged_on_the_quad(self):
        cell = WHITE.replace("console", "host")
        log = lambda n: frame(n, pixels=False, quad="1.000,1.000,1.000,0.9900" if n < 105 else "-")
        self.assertEqual(self.check(restart(log), cell, "host")[0], 0)
        self.assertRed("cover-absent", restart(lambda n: frame(n, pixels=False)), cell, side="host")
        self.assertRed("cover-absent", restart(
            lambda n: frame(n, pixels=False, quad="0.000,0.000,0.000,1.0000" if n < 105 else "-")), cell, side="host")

    def test_a_voice_needs_energy_and_its_speaker(self):
        around = event(30, "checkpoint", "Office") + "".join(frame(n) for n in range(30, 331, 30))
        voice = "voice f={} cue=Radio speaker={} energy={}\n".format
        self.assertEqual(self.check(scene(around + voice(100, "P_1.Bot_3", 812.5)) + END, VOICE)[0], 0)
        for name, line in (("none", ""), ("quiet", voice(100, "P_1.Bot_3", 3.)), ("other", voice(100, "P_1.Player_3", 812.5)),
                           ("early", voice(20, "P_1.Bot_3", 812.5)), ("late", voice(900, "P_1.Bot_3", 812.5))):
            with self.subTest(name):
                self.assertRed("voice-silent", scene(around + line) + END, VOICE)

    def test_a_draw_without_its_material_is_red(self):
        self.assertEqual(self.check(scene(frame(1)) + END, NOMAT)[0], 0)
        self.assertRed("nomat materials: 1 frames, first run frame 2 with 7 draws",
                       scene(frame(1) + frame(2, nomat=7)) + END, NOMAT)

    def test_effects_in_view_that_nobody_draws_are_red_between_two_checkpoints(self):
        def stretch(first, fx, mesh="-/0", count=6):
            return "".join(frame(n).rstrip("\n") + f" fx={fx} fxmesh={mesh}\n" for n in range(first, first + 30 * count, 30))
        office = event(400, "checkpoint", "Office")
        code, text = self.check(scene(stretch(30, "4/2") + office + stretch(420, "1/1")) + END, SPRITES)
        self.assertEqual((code, text.splitlines()), (0, [
            "ok smoke: run: Start: sprites in view in 6 frames, 6 of them draw some",
            "ok smoke: run: Office: sprites in view in 6 frames, 6 of them draw some"]))
        # What is drawn at one place says nothing about the other.
        text = self.assertRed("effects-absent smoke: run: Office: sprites in view in 6 frames, none drawn",
                              scene(stretch(30, "4/2") + office + stretch(420, "0/1")) + END, SPRITES)
        self.assertIn("ok smoke: run: Start", text)
        # A sprite is no mesh, and a mesh that no code counts is unknown.
        self.assertRed("effects-absent far", scene(stretch(30, "4/2", "0/3")) + END, MESHES)
        code, text = self.check(scene(stretch(30, "4/2", "-/3")) + END, MESHES)
        self.assertEqual((code, text), (0, "GREY far: run: Start: meshes in view in 6 frames, and nothing counts what is drawn\n"))
        # Too short a look, or nothing in view.
        for name, log in (("short", stretch(30, "0/2", count=4)), ("empty", stretch(30, "0/0")), ("old", frame(30))):
            with self.subTest(name):
                code, text = self.check(scene(log) + END, SPRITES)
                self.assertEqual((code, text), (0, "GREY smoke: sprites are nowhere in view for 5 frames\n"))

    def test_each_scene_of_a_run_is_judged(self):
        good = "".join(frame(n, 255 if n == 101 else 80) for n in range(100, 146))
        bad = "".join(frame(n) for n in range(100, 146))
        log = scene(event(100, "restart") + good) + scene(event(100, "restart") + bad, part=2) + END
        self.assertIn("ok restart/white", self.assertRed("cover-absent", log))

    def test_a_record_that_cannot_be_judged_is_not_green(self):
        for name, log in (("none", "device record: off\n"), ("lost", scene(frame(1)) + END.replace("=0", "=3")),
                          ("headless", frame(1) + END), ("short", scene("device f=1 ev=- id=- quad=-\n") + END),
                          ("grid", scene(event(1, "restart") + frame(1).replace("505050", "", 1)) + END)):
            with self.subTest(name):
                self.assertEqual(self.check(log)[0], 2)
        self.assertEqual(self.check(scene(frame(1)) + END, WHITE.replace("console", "host"))[0], 2)

    def test_the_list_of_the_game_can_be_read(self):
        path = Path(__file__).resolve().parents[1] / "games/mirrors-edge.device.tsv"
        cells = device_check.cells_of(path)
        self.assertEqual(len({c["id"] for c in cells}), len(cells))
        for cell in cells:
            self.assertIn(cell["kind"], device_check.KINDS)
            self.assertIn(cell["side"], ("console", "host"))


if __name__ == "__main__":
    unittest.main()
