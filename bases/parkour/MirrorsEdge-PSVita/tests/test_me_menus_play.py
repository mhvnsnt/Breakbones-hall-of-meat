"""The ways of a player through the real menus, one test for each: title, new game, pause, options, quit, death, ends.

It needs the player's files, so it is skipped without them:
  ME_MENUS_PROGRAM   the built me_menus_play
  ME_MENUS_PACKAGES  a folder with the expanded menu packages, also the data root of the title
  ME_MENUS_FRONT     a folder with TdMainMenu.upk and, from `me_cook_collision title`, its TdMainMenu.alc
  ME_MENUS_STAGE     the data of the prologue with its collision `sp01_z0`, and the training in `sp00` with `collision`
  ME_GAME            the folder of the game
"""
import math
import concurrent.futures
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

PROGRAM, PACKAGES, FRONT, STAGE = (os.environ.get("ME_MENUS_" + n) for n in ("PROGRAM", "PACKAGES", "FRONT", "STAGE"))
STORY = "?AllowCPSaving=TRUE?AllowLevelAchievements=TRUE"
END = "op:SeqAct_TdTutorialCompleted"
LAST = "last op:SeqAct_TdLevelCompleted:tdmainmenu"
VISIT = "start 20 down 15 cross 40 cross 40 circle 30 circle 30 circle 30 heap "  # the pause, the options, a page of them, back
SOFTER = "60 start 30 down 20 cross 60 down 20 down 20 cross 60 down 20 left 20"  # the music, one step down
WALKS = {  # the place, a save, and what the player does: buttons and numbers of frames
    "new game": ("title", "", "150 cross 90 cross 60 cross 60"),
    "title floor": ("title", "", "30 300"),
    "continue": ("title", "SP01a:News_Chopper", "150 cross 90 cross 60"),
    "pause": ("story", "", "60 start 30 circle 30 start 30"),
    "options": ("story", "", "60 start 30 down 20 cross 60 cross 60 down 20 circle 40 circle 40 circle 60 30 start 40"),
    "fifty visits": ("story", "", "60 " + 50 * VISIT),
    "no room": ("story", "", "60 room:1000000 start 30 room:6000000 60 start 30"),
    "volume thrown away": ("story", "", f"{SOFTER} circle 60 cross 60 circle 40"),
    "bag": ("story", "", "10 playable 30 bags op:SeqAct_TdRegisterStat 30 bags", "10 bags"),
    "hint": ("story", "", "10 playable 30 op:SeqAct_TdTriggerSplashHint 60 cross 60 " + f"{SOFTER} cross 60 circle 40",
             "10 playable 30 op:SeqAct_TdTriggerSplashHint 60"),  # seen: kept by the next save of the profile, here the one of the options
    "hint in the training": ("training", "", "60 op:SeqAct_TdTriggerSplashHint 60 cross 60"),
    "volume kept": ("story", "", f"{SOFTER} cross 60 circle 40", f"{SOFTER} circle 60 cross 60"),  # then a second program
    "quit": ("story", "", "60 start 30 up 20 cross 40 cross 40 cross 40"),
    "death": ("story", "", "60 event:pawn:Suicide 60 120 120 120 start 30 circle 30"),
    "last checkpoint": ("story", "", "60 event:game:RestartFromLastCheckpoint 60 120 120 start 30"),
    "end of chapter": ("story", "", "60 op:SeqAct_TdLevelCompleted 120 60"),
    "no next chapter": ("story", "", "10 playable 30 op:SeqAct_TdLevelCompleted:Cranes_p:SP03_Start 120 60 save"),
    # The last chapter: its logo, the names, alone to their end or left with a button, then the title.
    "end of the game": ("story", "", f"10 playable 300 300 {LAST} 60 credits seen:3000 credits seen:9100"),
    "end of the game waiting": ("story", "", f"10 playable 300 300 {LAST} 60 120"),
    "end of the game routed": ("story", "", f"10 playable 300 300 {LAST} 60 route:120"),
    "end of the game skipped": ("story", "", f"10 playable 300 300 {LAST} 60 circle 60"),
    "logo of the end": ("title", "", "150 scene:TdUI_InGame.TdEndLogo 75 drawn:TdMenu_Logo 1"),
    "sign of the disk": ("title", "", "150 cross 90 disk:1 5 drawn:LoadingCircle 6 drawn:LoadingCircle disk:7 5 drawn:LoadingCircle 6 drawn:LoadingCircle disk:4 5 drawn:SavingArrow 6 drawn:SavingArrow drawn:SavingRing"),
    "stay in training": ("training", "", f"60 kismet {END} 90 kismet circle 60 60 kismet start 30 circle 30"),
    "leave training": ("training", "", f"60 {END} 90 cross 60 60"),
    "city": ("title", "", "150 camera cross 60 camera 300 camera"),
    "no network": ("title", "", "150 down 30 cross 90 right 60 cross 60 30 circle 60 60 cross 60 circle 60"),
    # One program from the title to the level and back, as on the console.
    "whole new game": ("whole", "", "150 cross 90 cross 60 cross 60 60 start 60 up 20 cross 60 cross 60 cross 60 150"),
    "whole continue": ("whole", "SP01a:Before_Balance_Walk", "150 cross 90 cross 60 60 start 60 circle 60 "
                       "start 60 up 20 cross 60 cross 60 cross 60 150 cross 90 cross 60 60"),
    "whole path": ("whole", "SP01a:Before_Balance_Walk", "150 cross 90 cross 60 60 start 60 down 20 cross 60 circle 60 circle 60 "
                   "start 60 up 20 cross 60 cross 60 cross 60 150"),
    "words of a load": ("title", "", "150 words:LoadingFaith01:edge_p words:LoadingFaith02:tt_edge_p words:scene_01:tutorial_p words:LoadingSimple:TdMainMenu"),
    "whole chapter": ("whole", "SP01a:Before_Balance_Walk", "150 cross 90 down 20 cross 60 right 30 cross 60 right 30 cross 60 60"),
    "film of the title": ("title", "", "150 2700 2700 60"),
    "film of the title skipped": ("title", "", "150 2700 60 start 60 start 90"),
    "film before the training": ("whole", "", "150 cross 90 cross 60 cross 60 3000 60"),
    "film before the training skipped": ("whole", "", "150 cross 90 cross 60 cross 300 square 30 cross 60"),
}
# The lengths of the player's films (tools/me_cook_films.py writes this table); the program needs nothing else of them here.
FILMS = "name\tseconds\tsound\tlanguage\tfile\nscene_01\t76.009\tMovieVoice\tFRA\t-\nattract_movie\t91.124\tMovieEffects\t-\t-\n"
runs = {}


def walk(name):
    place, save, *programs = WALKS[name]
    env = os.environ.copy()
    env.pop("ME_CHAPTER_TABLE", None)  # these walks include a deliberately missing chapter
    with tempfile.TemporaryDirectory() as home:
        folder = os.path.join(home, "save")
        os.mkdir(folder)
        films = os.path.join(home, "films")
        if name.startswith("film"):
            os.mkdir(films)
            with open(os.path.join(films, "films.tsv"), "w", encoding="utf-8", newline="\n") as out:
                out.write(FILMS)
        given = {"title": [PACKAGES, folder, f"{PACKAGES}:{FRONT}"],
                 "story": [STAGE, folder, f"{STAGE}/sp01_z0", PACKAGES, STORY],
                 "whole": [PACKAGES, folder, STAGE, f"{PACKAGES}:{FRONT}"],
                 "training": [f"{STAGE}/sp00", folder, f"{STAGE}/sp00/collision", PACKAGES, "?Game=TdGame.TdSPTutorialGame"]}[place]
        for steps in programs:
            run = subprocess.run([PROGRAM, place, *given, *steps.split()], text=True, encoding="utf-8", errors="replace",
                                 capture_output=True, cwd=home, timeout=300,
                                 env={**env, "HOME": home, **({"ME_FILMS": films} if name.startswith("film") else {}), **({"ME_SAVE": save} if save else {})})
            if run.returncode:
                break
        beside = sorted(set(os.listdir(home)) - {"save", "films"})  # a save outside the folder that was given
    rows = [line.split("\t") for line in run.stdout.splitlines()
            if "\t" in line and not line.startswith(("log", "startup"))]
    first = next((i for i, r in enumerate(rows) if r[0] == "start"), len(rows))
    return run, rows[first:], beside


def setUpModule():
    if not all((PROGRAM, PACKAGES, FRONT, STAGE)):
        raise unittest.SkipTest("the player's files are not given")
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        runs.update(zip(WALKS, pool.map(walk, WALKS)))


class Menus(unittest.TestCase):
    def rows(self, name):
        run, rows, _ = runs[name]
        self.assertEqual(run.returncode, 0, run.stderr[-2000:])
        return rows

    def order(self, name):
        last = self.rows(name)[-1]
        self.assertEqual(last[0], "order", last)
        return last[1:]

    def scenes(self, name):
        return [(r[1], r[2], r[3]) for r in self.rows(name) if len(r) > 3 and r[0] not in ("op", "order", "volume", "kismet")]

    def test_a_level_opens_its_hint_once(self):
        for name in ("hint", "hint in the training"):
            run, rows, _ = runs[name]
            self.assertEqual(run.returncode, 0, run.stderr[-2000:])
        shown = self.scenes("hint in the training")
        self.assertIn(("TdSplashHint", "ButtonBar", "paused"), shown)
        self.assertEqual(shown[-1][0], "")
        self.assertEqual(shown[-1][2], "runs")
        self.assertIn("op", [r[0] for r in self.rows("hint")])
        self.assertFalse([s for s in self.scenes("hint") if "TdSplashHint" in s[0]])

    def test_new_game_starts_the_training(self):
        self.assertIn(("tdstart>TdMainMenu", "NewGameButton", "runs"), self.scenes("new game"))
        go, chapter, _, options = self.order("new game")
        self.assertEqual((go, chapter), ("play", "SP00"))
        self.assertIn("Game=TdGame.TdSPTutorialGame", options)

    def test_the_player_of_the_title_stands_on_its_floor(self):
        """MEASURED on the PC: she falls from 420.8, stands before tick 25 and stays at (-79.898, -467.835, 96.617)."""
        self.assertEqual([r[4] for r in self.rows("title floor") if r[0] != "note"][-2:], ["at -80 -468 97 health 100"] * 2)

    def test_continue_starts_at_the_saved_checkpoint(self):
        self.assertIn(("tdstart>TdMainMenu", "LoadGameButton", "runs"), self.scenes("continue"))
        self.assertEqual(self.order("continue")[:3], ["play", "SP01a", "News_Chopper"])

    def test_continue_reads_the_installed_chapter_table(self):
        # A late chapter is known only through the table. The other walks deliberately
        # have a smaller installation, including the test for an absent next chapter.
        with tempfile.TemporaryDirectory() as home:
            table = Path(home, "chapter.tsv")
            table.write_text("chapter\tSP05\tMall\tMall_p\t1\ncheckpoint\tLevelStart\t0\t0\ndefault\tLevelStart\n",
                             encoding="utf-8")
            save = Path(home, "save")
            save.mkdir()
            run = subprocess.run([PROGRAM, "title", PACKAGES, save, f"{PACKAGES}:{FRONT}",
                                  "150", "cross", "90", "cross", "60"], cwd=home, check=True,
                                 capture_output=True, timeout=60, env={**os.environ, "HOME": home, "ME_VITA_VIEW": "1",
                                                                      "ME_SAVE": "SP05:LevelStart", "ME_CHAPTER_TABLE": str(table)})
            self.assertIn(b"order\tplay\tSP05\tLevelStart\t", run.stdout)

    def test_saving_a_volume_keeps_the_port_settings_without_a_progress_file(self):
        language = struct.pack("<III3s", 0x4D454C4E, 4, 3, b"ITA")
        updates = struct.pack("<III3s", 0x4D455550, 4, 3, b"off")
        content = struct.pack("<I", 2) + language + updates
        with tempfile.TemporaryDirectory() as home:
            save = Path(home, "save")
            save.mkdir()
            settings = save / "settings.sav"
            # The v1 writer uses the profile CRC routine, which zeroes bytes 12..15 of its input.
            crc = zlib.crc32(content[:12] + bytes(4) + content[16:])
            settings.write_bytes(struct.pack("<4sIII", b"MEST", 1, len(content), crc) + content)
            subprocess.run([PROGRAM, "story", STAGE, save, f"{STAGE}/sp01_z0", PACKAGES, STORY,
                            *SOFTER.split(), "cross", "60", "circle", "40"], cwd=home, check=True,
                           capture_output=True, timeout=120, env={**os.environ, "HOME": home})
            saved = settings.read_bytes()[16:]
            self.assertNotEqual(saved, content)
            self.assertIn(language, saved)
            self.assertIn(updates, saved)

    def test_the_map_holds_the_camera_behind_the_menu(self):
        pawn, *seen = [[float(x) for x in r[1].split()] for r in self.rows("city") if r[0] == "camera"]
        self.assertEqual(len(seen), 2)
        self.assertNotEqual(pawn[6], seen[0][6])  # the lens of the director, not the one of the player who falls
        self.assertEqual(seen[0][6], seen[1][6])
        self.assertLess(abs(seen[0][2] - seen[1][2]), 1)
        self.assertGreater(abs(seen[0][0] - seen[1][0]) + abs(seen[0][1] - seen[1][1]), 10)  # it goes round the city

    def test_pause_stops_the_game_and_resume_gives_it_back(self):
        seen = self.scenes("pause")
        self.assertEqual(seen[3], ("TdSPPause", "ResumeGameButton", "paused"))
        self.assertEqual(seen[5], ("", "-", "runs"))
        self.assertEqual(seen[-1], ("TdSPPause", "ResumeGameButton", "paused"))

    def test_options_open_over_the_pause_and_go_back(self):
        seen = self.scenes("options")
        self.assertTrue(any(">" in scene for scene, _, _ in seen), seen)
        self.assertIn(("", "-", "runs"), seen[4:])
        self.assertEqual(seen[-1][::2], ("TdSPPause", "paused"))

    def test_the_log_names_each_page_once(self):
        def pages(name):
            return [r[1].removeprefix("real menu page ") for r in self.rows(name) if r[0] == "note" and r[1].startswith("real menu page ")]
        # The pause, its options, a page of them, back to the game, and the pause again: a line for each step and none between.
        seen, left = pages("options"), []
        self.assertEqual(seen[0], "open: TdSPPause")
        self.assertIn("open: TdPauseOptions", seen)
        for line in seen:
            what, name = line.split(": ")
            left.append(name) if what == "open" else left.remove(name)
        self.assertEqual(left, ["TdSPPause"])
        self.assertLess(len(seen), 14)
        self.assertIn("open: TdMainMenu", pages("new game"))
        self.assertFalse([line for line in pages("stay in training") if "HUDMessage" in line])

    def test_title_picture_uses_the_console_viewport(self):
        with tempfile.TemporaryDirectory() as home:
            target = Path(home, "title.ppm")
            save = Path(home, "save")
            save.mkdir()
            subprocess.run([PROGRAM, "title", PACKAGES, save, f"{PACKAGES}:{FRONT}",
                            "150", "cross", "90", f"picture:{target}"], cwd=home, check=True,
                           capture_output=True, timeout=60, env={**os.environ, "HOME": home, "ME_VITA_VIEW": "1"})
            header, size, depth, pixels = target.read_bytes().split(b"\n", 3)
            self.assertEqual((header, size, depth), (b"P6", b"960 544", b"255"))
            self.assertEqual(len(pixels), 960 * 544 * 3)
            self.assertGreater(len(set(pixels)), 16)

    def test_title_options_enter_and_return_to_every_row_on_the_console_viewport(self):
        names = ["TdControlsSettings", "TdVideoSettings", "TdAudioSettings", "TdControlsSettingsPS3", "TdGameSettings"]
        rows = ["GamepadButton", "VideoButton", "AudioButton", "ControlsButton", "GameSettingsButton"]
        steps = "150 cross 90 right 60 right 90 heap cross 90 circle 60" + " down 20 cross 90 circle 60" * 4
        with tempfile.TemporaryDirectory() as home:
            save = Path(home, "save")
            save.mkdir()
            run = subprocess.run([PROGRAM, "title", PACKAGES, save, f"{PACKAGES}:{FRONT}", *steps.split()],
                                 cwd=home, capture_output=True, timeout=120, check=True,
                                 env={**os.environ, "HOME": home, "ME_SAVE": "SP01a:News_Chopper",
                                      "ME_VITA_VIEW": "1", "ME_TITLE_HEAP": "1"})
        lines = [line.split("\t") for line in run.stdout.decode("utf-8", "replace").splitlines()]
        entered = [r[1].split(">")[-1] for r in lines if r[0] == "90" and r[1].count(">") == 2]
        self.assertEqual(entered, names)
        self.assertEqual([r[2] for r in lines if r[0] == "60" and r[1] == "tdstart>TdMainMenu"][-5:], rows)
        if sys.platform == "darwin" or sys.platform.startswith("linux"):
            before, opened, closed = [int(r[1]) for r in lines if r[0] == "heap"]
            self.assertGreater(opened, before)
            self.assertLess(closed, opened)

    @unittest.skipUnless(sys.platform.startswith("linux") or sys.platform == "darwin", "no heap counter on this host")
    def test_fifty_visits_give_everything_back(self):
        held = [int(r[1]) for r in self.rows("fifty visits") if r[0] == "heap"]
        self.assertEqual(len(held), 50)
        # The first visits fill tables that stay. Then each page leaves the two objects its scripts make outside of it.
        # MEASURED: 38 visits leave 143 KB with the scenes kept in memory and 146 KB with the shelf, in the same number of
        # pieces. The counter of the C library adds the small pieces that it keeps for itself: 4.2 and 4.7 KB for a visit.
        self.assertLess((held[-1] - held[5]) / 44, 5000 if "ME_MENU_SHELF" in os.environ else 4500, held)

    def test_without_room_the_plain_pause_is_asked_for(self):
        rows = self.rows("no room")
        self.assertEqual(sum(r[0] == "plain pause" for r in rows), 1)
        self.assertEqual(sum(r[0] == "note" and "no room" in r[1] for r in rows), 1)
        seen = self.scenes("no room")
        self.assertEqual(seen[3], ("", "-", "runs"))
        self.assertEqual(seen[-1], ("TdSPPause", "ResumeGameButton", "paused"))  # with room for it

    def music(self, name):
        return [r[2] for r in self.rows(name) if r[0] == "volume" and r[1] == "Music"]

    def test_a_volume_is_heard_at_once_and_comes_back_when_thrown_away(self):
        heard = self.music("volume thrown away")
        self.assertEqual((heard[0], heard[-1]), ("0.4", "0.5"))
        self.assertEqual(self.scenes("volume thrown away")[-1][0], "TdSPPause")

    def test_a_volume_that_was_kept_is_there_in_the_next_program(self):
        heard = self.music("volume kept")
        self.assertEqual((heard[0], heard[-1]), ("0.3", "0.4"))

    def test_a_hidden_bag_that_was_found_is_there_in_the_next_program(self):
        run, rows, _ = runs["bag"]
        self.assertEqual(run.returncode, 0, run.stderr[-2000:])
        first = next(r for r in rows if r[0] == "bags")[1]
        self.assertRegex(first, r"^\d+ $")

    def test_quit_asks_and_goes_to_the_main_menu(self):
        self.assertTrue(any("TdMessageBox" in scene for scene, _, _ in self.scenes("quit")))
        self.assertEqual(self.order("quit")[0], "main menu")

    def films(self, name):
        return [r[1:] for r in self.rows(name) if r[0] == "film"]

    def test_the_film_of_the_title_plays_to_its_end(self):
        self.assertEqual(self.films("film of the title")[:2], [["attract_movie", "starts"], ["attract_movie", "ends", "91"]])
        self.assertEqual(self.scenes("film of the title")[-1][::2], ("tdstart", "runs"))

    def test_a_button_ends_the_film_of_the_title_and_the_next_one_opens_the_menu(self):
        self.assertEqual([f[:2] for f in self.films("film of the title skipped")], [["attract_movie", "starts"], ["attract_movie", "ends"]])
        seen = [scene for scene, _, _ in self.scenes("film of the title skipped")]
        self.assertEqual(seen[-4:], ["tdstart", "tdstart", "tdstart>TdMainMenu", "tdstart>TdMainMenu"])

    def test_the_film_before_the_training_has_its_length(self):
        self.assertEqual(self.films("film before the training"), [["scene_01", "starts"], ["scene_01", "ends", "76"]])
        self.assertEqual(self.scenes("film before the training")[-1], ("", "-", "runs"))

    def test_story_film_uses_the_menus_language(self):
        with tempfile.TemporaryDirectory() as home:
            save = Path(home, "save")
            save.mkdir()
            Path(home, "films.tsv").write_text(FILMS + "scene_01\t35.0\tMovieVoice\tINT\t-\n", encoding="utf-8")
            steps = WALKS["film before the training"][-1]
            run = subprocess.run([PROGRAM, "whole", PACKAGES, save, STAGE, f"{PACKAGES}:{FRONT}", *steps.split()],
                                 cwd=home, capture_output=True, timeout=120, check=True,
                                 env={**os.environ, "HOME": home, "ME_FILMS": home, "ME_LANGUAGE": "INT"})
            self.assertIn(b"film\tscene_01\tends\t35", [line for line in run.stdout.splitlines() if line.startswith(b"film\t")])

    def test_the_film_before_the_training_ends_with_a_button_of_the_pc(self):
        self.assertEqual([f[:2] for f in self.films("film before the training skipped")], [["scene_01", "starts"], ["scene_01", "skipped"]])
        self.assertEqual(self.films("film before the training skipped")[1][2], "11")
        self.assertEqual(self.scenes("film before the training skipped")[-1], ("", "-", "runs"))

    def test_death_brings_the_player_back(self):
        health = [r[4].split()[-1] for r in self.rows("death") if len(r) > 4 and "health" in r[4]]
        self.assertIn("0", health)
        self.assertEqual(health[-1], "100")
        self.assertEqual(self.scenes("death")[-1], ("", "-", "runs"))

    def test_the_pause_opens_after_the_last_checkpoint(self):
        self.assertEqual(self.scenes("last checkpoint")[-1][::2], ("TdSPPause", "paused"))

    def test_the_end_of_a_chapter_starts_the_next(self):
        self.assertEqual(self.order("end of chapter")[:3], ["play", "SP01b", "Start"])

    def test_a_chapter_that_is_not_there_is_said_and_the_place_is_kept(self):
        self.assertEqual(self.order("no next chapter")[0], "absent")
        self.assertIn(["save", "SP01a", "After_Intro"], self.rows("no next chapter"))

    # TdGameEngine.OnLoadLevel: LOADING and a hint, LOADING CHAPTER over its shadow, LOADING MAIN MENU. Empty without the natives.
    def test_the_script_writes_over_the_film_of_a_load(self):
        loads, rows = [], []
        for row in self.rows("words of a load"):
            if row[0].startswith("words:"):
                loads.append((row[0].split(":")[1], int(row[1].split()[0])))
                rows.append([])
            if row[0] == "row":
                rows[-1].append((int(row[1]), int(row[2])))
        self.assertEqual([name for name, _ in loads], ["LoadingFaith01", "LoadingFaith02", "scene_01", "LoadingSimple"])
        for level in rows[:2]:  # one line of the title, and a hint of several lines that starts at 0.87 of the height
            self.assertGreaterEqual(len({y for y, _ in level}), 3)
        self.assertEqual(loads[2][1] % 2, 0)
        self.assertGreater(loads[2][1], 0)
        self.assertGreater(loads[3][1], 0)

    def test_the_circle_of_the_sign_turns_over_its_shadow(self):
        """-5 radians a second on the coordinates of the material, so the picture goes the way of a clock."""
        drawn = [[float(v) for v in r[1:]] for r in self.rows("sign of the disk") if r[0] == "drawn"][:4]
        self.assertEqual([r[:2] for r in drawn], [[1, .51], [1, 1]] * 2)
        ways = []
        for one in drawn:
            x, y = one[2::2], one[3::2]
            ways.append(math.atan2(y[1] - y[0], x[1] - x[0]))
            self.assertAlmostEqual(math.hypot(x[1] - x[0], y[1] - y[0]), 50.6 / 1.05, delta=.1)
        self.assertAlmostEqual((ways[3] - ways[1]) % (2 * math.pi), 6 * 5 / 30, delta=.01)
        self.assertAlmostEqual(drawn[0][2] - drawn[1][2], .04 / 1.05 * 50.6, delta=.01)

    def test_the_sign_with_black_words_turns_a_black_circle_without_a_shadow(self):
        """TdHUD.NotifyDiskAccess asks for the black picture for kinds 7, 8 and 9, and for the arrow only for 3 and 4."""
        drawn = [[float(v) for v in r[1:]] for r in self.rows("sign of the disk") if r[0] == "drawn"][4:6]
        self.assertEqual([r[:2] for r in drawn], [[1, 0]] * 2)
        ways = [math.atan2(r[5] - r[3], r[4] - r[2]) for r in drawn]
        self.assertAlmostEqual((ways[1] - ways[0]) % (2 * math.pi), 6 * 5 / 30, delta=.01)

    def test_the_arrow_of_a_save_slides_inside_its_ring(self):
        """tests/unit/test_save_sign.cpp compares the picture; here the sign of the game holds it, over its shadow."""
        drawn = [[float(v) for v in r[1:]] for r in self.rows("sign of the disk") if r[0] == "drawn"][6:]
        rings, arrows = drawn[-2:], drawn[:-2]
        self.assertEqual([r[:2] for r in rings], [[1, .51], [1, 1]])
        self.assertIn(len(arrows), (2, 4))
        self.assertEqual([r[:2] for r in arrows], [[1, .51], [1, 1]] * (len(arrows) // 2))
        self.assertAlmostEqual(rings[0][2] - rings[1][2], .04 / 1.05 * 50.6, delta=.01)
        x, y = rings[1][2::2], rings[1][3::2]
        self.assertAlmostEqual(x[1] - x[0], 50.6 / 1.05, delta=.1)
        for one in arrows[1::2]:
            self.assertGreater(min(one[2::2]), x[0])
            self.assertLess(max(one[2::2]), x[1])
            self.assertGreater(min(one[3::2]), y[0])
            self.assertLess(max(one[3::2]), y[2])
        if len(arrows) == 4:
            self.assertNotEqual(arrows[1], arrows[3])

    def test_the_sign_of_the_disk_has_the_text_of_its_kind(self):
        """The scripts give no text to a short access, and the one of the player's language to a save."""
        signs = [r[1] for r in self.rows("sign of the disk") if r[0] == "sign"]
        self.assertEqual([signs[0], signs[2]], ["'", "'"])
        self.assertGreater(len(signs[1]), 20)

    def test_the_player_may_stay_in_the_training(self):
        seen = self.scenes("stay in training")
        self.assertIn("TdMessageBox", [scene for scene, _, _ in seen])
        self.assertIn("TdTutorialPause", [scene for scene, _, _ in seen])
        self.assertEqual(seen[-1], ("", "-", "runs"))

    def test_the_level_comes_back_only_when_the_player_has_chosen_to_stay(self):
        rows = self.rows("stay in training")
        chosen = next(i for i, r in enumerate(rows) if r[0] == "circle")
        shown = [i for i, r in enumerate(rows) if r[0] == "kismet" and '"StayInTutorial" -> Engine.SeqAct_ToggleHidden' in r[1]]
        self.assertEqual(len(shown), 1)
        self.assertGreater(shown[0], chosen)
        self.assertTrue(any(r[0] == "kismet" and "activate TdGame.SeqAct_TdTutorialCompleted" in r[1] for r in rows[:chosen]))

    def test_the_end_of_the_training_goes_to_the_main_menu(self):
        self.assertIn("TdMessageBox", [scene for scene, _, _ in self.scenes("leave training")])
        self.assertEqual(self.order("leave training")[0], "main menu")

    def test_a_race_without_network_is_offline(self):
        seen = [scene for scene, _, _ in self.scenes("no network")]
        self.assertIn("tdstart>TdMainMenu>TdOnlineCheck", seen)
        self.assertIn("tdstart>TdMainMenu>TdTTSelectStretchOffline", seen)
        self.assertEqual(seen[-1], "tdstart>TdMainMenu")

    def orders(self, name):
        return [r[1:4] for r in self.rows(name) if r[0] == "order"]

    def test_new_game_to_the_first_ticks_and_back(self):
        self.assertEqual(self.orders("whole new game")[0], ["play", "SP00", ""])
        self.assertEqual([o[0] for o in self.orders("whole new game")], ["play", "main menu"])
        seen = self.scenes("whole new game")
        self.assertIn(("TdTutorialPause", "ResumeGameButton", "paused"), seen)
        self.assertEqual(seen[-1][::2], ("tdstart", "runs"))

    def test_the_path_of_a_player_from_the_title_and_back(self):
        """Title, main menu, continue, game, pause, options, pause, game, pause, title: one program, in this order."""
        seen = self.scenes("whole path")
        wanted = [("tdstart", "runs"), ("tdstart>TdMainMenu", "runs"), ("", "runs"), ("TdSPPause", "paused"),
                  ("TdSPPause>TdPauseOptions", "paused"), ("TdSPPause", "paused"), ("", "runs"), ("TdSPPause", "paused"),
                  ("TdSPPause>TdMessageBox", "paused"), ("tdstart", "runs")]
        for scene, state in wanted:
            place = next((i for i, row in enumerate(seen) if row[0].startswith(scene) and bool(row[0]) == bool(scene)
                          and row[0].count(">") == scene.count(">") and row[2] == state), None)
            self.assertIsNotNone(place, (scene, state, seen))
            seen = seen[place:]
        self.assertEqual({row[0] for row in seen}, {"tdstart"})  # no scene of the level is left
        self.assertEqual([o[0] for o in self.orders("whole path")], ["play", "main menu"])

    def test_continue_pause_quit_and_continue_again(self):
        there = ["play", "SP01a", "Before_Balance_Walk"]
        orders = self.orders("whole continue")
        self.assertEqual((orders[0], orders[1][0], orders[2]), (there, "main menu", there))
        seen = self.scenes("whole continue")
        paused = seen.index(("TdSPPause", "ResumeGameButton", "paused"))
        self.assertIn(("", "-", "runs"), seen[paused:])
        self.assertEqual(seen[-1], ("", "-", "runs"))
        starts = [r[4] for r in self.rows("whole continue") if r[0] == "start" and len(r) > 4]
        self.assertIn(starts[1], starts[2:])  # the same place both times (the pause is a button "start" as well)

    def test_a_chapter_and_a_checkpoint_chosen_by_keys(self):
        self.assertIn("tdstart>TdMainMenu>TdLoadLevel>TdLoadCheckpoint", [scene for scene, _, _ in self.scenes("whole chapter")])
        self.assertEqual(self.orders("whole chapter"), [["play", "SP01a", "After_Intro"]])
        self.assertEqual(self.scenes("whole chapter")[-1], ("", "-", "runs"))

    def test_route_waits_for_the_credits_and_leaves_with_the_menu_order(self):
        self.assertEqual(self.scenes("end of the game waiting")[-1][0], "TdCredits")
        self.assertFalse(any(r[0] == "order" for r in self.rows("end of the game waiting")))
        self.assertIn(("TdCredits", "ScreenRegionPanel", "runs"), self.scenes("end of the game routed"))
        self.assertEqual(self.order("end of the game routed")[:2], ["main menu", "SP00"])

    def test_the_last_chapter_ends_with_the_names_and_the_title(self):
        for name in ("end of the game", "end of the game skipped"):
            self.assertIn(("TdCredits", "ScreenRegionPanel", "runs"), self.scenes(name))
            self.assertEqual(self.order(name)[:2], ["main menu", "SP00"])
        names = [(int(r[1]), int(r[2]), r[4]) for r in self.rows("end of the game") if r[0] == "credits"]
        self.assertEqual(names[0], (0, 29, "0 0 0 1"))  # black, on the white that the last chapter leaves
        self.assertGreater(names[1][0], 0)
        self.assertEqual(self.scenes("logo of the end")[-1][0], "tdstart>TdEndLogo")

    def test_only_the_given_folder_holds_a_save(self):
        self.assertEqual({name: run[2] for name, run in runs.items() if run[2]}, {})


if __name__ == "__main__":
    unittest.main()
