"""A package without something that its program can show is red, and the cook makes each language and each character itself."""
import contextlib
import hashlib
import io
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RECIPE = ROOT / "tools/deploy/recipes"
sys.path.insert(0, str(RECIPE))
import complete  # noqa: E402

SETTINGS = """[TdGame.TdGameEngine]
DefaultLoadGameMovie = LoadingSimple
+StartupMovies = StartupMovie
[LoadMovies]
+tutorial_P = scene_01
; edge, no loading movie
+escape_p = scene_02
[Other]
+a = scene_99
"""
FILMS = {"scene_01": "FRA INT", "scene_02": "FRA INT", "loadingsimple": "-", "startupmovie": "-", "attract_movie": "-"}


class Complete(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.src, self.out, self.game = (Path(folder.name) / n for n in ("src", "out", "game"))
        self.put(self.game / "TdGame/Config/DefaultEngine.ini", SETTINGS)
        for name, text in (("me_cook_films.py", "x"), ("me_cook_menus.cpp", "x"), ("me_cook_characters.cpp", 'if (a == "--crowd") if (a == "--marks") if (a == "--check-weapons")')):
            self.put(self.src / "tools" / name, text)
        for bank in complete.BANKS:
            for language in ("FRA", "INT"):
                self.put(self.out / bank / language / "audio.vap", bank + language)
                self.put(self.out / bank / language / "audio.vst", "text")
        rows = [(name, "1.0", "", language, f"{name}_{language}.mp4") for name, said in FILMS.items() for language in said.split()]
        self.put(self.out / "films/films.tsv", "\n".join("\t".join(r) for r in [("name", "seconds", "sound", "language", "file"), *rows]) + "\n")
        for r in rows:
            self.put(self.out / "films" / r[4], "film")
        self.put(self.out / "films/loadingsimple.film", "film")
        for name in ("menus.meup", "languages.txt", "menus/TdMainMenu.upk", "menus/alc3.sources", "menus/A_HUD.upk", "menus/TdMainMenu_Audio0.upk", "menus/audio/audio.vap", "menus/city/TdMainMenu.vsc"):
            self.put(self.out / name, "x")
        self.put(self.out / "menus/city/TdMainMenu.vsc.vsl", "lod")
        self.put(self.out / "menus/city/textures.vtp", "textures")
        (self.out / "menus/me-boot.id").write_bytes(b"a" * 64 + b"\n")
        for package in (self.out / "menus").glob("*.upk"):
            self.put(package.with_suffix(".amb"), "AMB1")
        self.put(self.game / "Engine/Config/BaseEngine.ini", "[a]")
        self.put(self.out / "game/Engine/Config/BaseEngine.ini", "[a]")
        self.put(self.out / "game/TdGame/Config/DefaultEngine.ini", SETTINGS)
        for language in ("FRA", "INT", "DEU"):
            self.put(self.out / f"game/TdGame/Localization/{language}/a.{language.lower()}", "text")
        for folder in complete.CROWDS:
            self.put(self.out / folder / "crowd.list", "mesh\tPeds.Man\tcrowd-man.vsk\nclothes\tPeds.A\t0\t0\n")
            self.put(self.out / folder / "crowd-man.vsk", "x")
        for folder in complete.MARKS:
            self.put(self.out / folder / "marks.tsv", "sheet\t8\t1\nshines\t2\t.6\nFx.Metal\t0\nFx.Glass\t0\t.5\nFx.None\t-1\n")
            self.put(self.out / folder / "marks.vtex", "x")
            self.put(self.out / folder / "shines.vtex", "x")
        self.put(self.out / "sp01b/characters/weapons.list", "weapon-A-1.vsk\t2\n")
        self.put(self.out / "sp01b/characters/weapon-paths.list", "weapon-A-1.vsk\twp_a.sk_a\nweapon-S-1.vsk\twp_s.sk_s\n")
        self.put(self.out / "sp01b/characters/weapon-A-1.vsk", "x")
        self.put(self.src / "src/host/me_view_material.h", "x")
        self.put(self.out / "sp01b/characters/bodies.list", "a.b\t-\tbody-a-b.vsk\t2\tweapon-S-1.vsk\na.c\t-\tbody-a-c.vsk\t0\t-\n")
        for name in ("body-a-b.vsk", "body-a-c.vsk", "weapon-S-1.vsk"):
            self.put(self.out / "sp01b/characters" / name, "x")

    def put(self, path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def missing(self, *languages):
        return complete.check(self.src, self.out, self.game, languages or ("FRA", "INT"))

    def test_edge_animation_indexes_are_paired(self):
        self.put(self.src / "tools/me_animation_pack.h", "x")
        def index(folder, role, digest):
            stamp = bytes([97 + role]) * 64
            self.put(self.out / folder / "me-boot.id", stamp.decode() + "\n")
            header = bytearray(b"ANP1" + role.to_bytes(4, "little") + bytes(8) + stamp + b"c" * 64 + digest * 96)
            header[12:16] = zlib.crc32(header).to_bytes(4, "little")
            (self.out / folder / "animations.anp").write_bytes(header)
        index("plain", 1, b"a")
        self.assertIn("sp01_z0/plain/animations.anp", self.missing()[0])
        index("sp01_z0/plain", 1, b"a")
        self.assertIn("invalid index", self.missing()[0])
        index("sp01_z0/plain", 0, b"b")
        self.assertIn("disagree", self.missing()[0])
        index("sp01_z0/plain", 0, b"a")
        self.assertEqual(self.missing(), [])
        self.put(self.out / "sp01_z0/plain/me-boot.id", "e" * 64)
        self.assertIn("stamp", self.missing()[0])

    def test_menu_pack_per_search_folder_and_exact_stamp(self):
        folder = self.out / "menus/FRA"
        self.put(folder / "Ui.upk", "package")
        self.assertEqual(len(list(complete.menus(self.out))), 2)
        self.put(folder / "Ui.amb", "AMB1")
        for bad in (b"a"*64, b"a"*64+b"\r\n", b"A"*64+b"\n", b"a"*65, b"g"*64+b"\n"):
            (folder / "me-boot.id").write_bytes(bad)
            self.assertEqual(len(list(complete.menus(self.out))), 1)
        (folder / "me-boot.id").write_bytes(b"0123456789abcdef"*4+b"\n")
        self.assertEqual(list(complete.menus(self.out)), [])
        (self.out / "menus/city/textures.vtp").unlink()
        self.assertIn("textures.vtp", next(complete.menus(self.out)))

    def test_a_whole_package_misses_nothing(self):
        self.assertEqual(self.missing(), [])
        args = ["complete.py", str(self.src), str(self.out), str(self.game)]
        with contextlib.redirect_stdout(io.StringIO()) as said, contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual([complete.main([*args, *spoken]) for spoken in (("FRA", "INT"), ("FRA", "DEU"), ())], [0, 1, 2])
        self.assertIn("RED     films: scene_01 has no voices in DEU", said.getvalue())

    def test_each_thing_that_goes_is_named(self):
        for path in ("films", "films/films.tsv", "films/scene_02_INT.mp4", "films/startupmovie_-.mp4", "films/loadingsimple.film", "menus.meup", "languages.txt", "menus",
                     "menus/city", "game", "game/Engine/Config/BaseEngine.ini", "game/TdGame/Config", "game/TdGame/Localization/FRA", "sp01_z0/audio/FRA", "sp01_z2/audio/INT/audio.vst", "audio/FRA/audio.vap", "sp01b/characters/crowd.list",
                     "sp01b/characters/weapons.list", "sp01b/characters/weapon-paths.list", "sp01b/characters/weapon-A-1.vsk",
                     "sp01b/characters/bodies.list", "sp01b/characters/body-a-c.vsk", "sp01b/characters/weapon-S-1.vsk",
                     "sp01_z0/scene/characters/crowd.list", "sp01_z0/scene/characters/crowd-man.vsk", "sp00/characters/marks.tsv",
                     "sp01b/characters/marks.vtex", "sp01_z0/scene/characters/shines.vtex"):
            with self.subTest(path):
                kept, gone = self.out / path, self.out.parent / "gone"
                shutil.move(kept, gone)
                self.assertNotEqual(self.missing(), [])
                shutil.move(gone, kept)
        self.assertEqual(self.missing(), [])

    def test_the_settings_are_those_of_the_pc_game(self):
        self.put(self.out / "game/Engine/Config/BaseEngine.ini", "[b]")
        self.assertEqual(self.missing(), ["settings: game/Engine/Config/BaseEngine.ini is not the one of the PC game"])
        (self.game / "Engine/Config/BaseEngine.ini").unlink()
        self.assertEqual(self.missing(), ["settings: the PC game has none in Engine/Config"])

    def test_the_draw_distances_are_those_of_the_scenes(self):
        self.put(self.src / "src/vita/draw_reach.h", "x")
        self.assertEqual(self.missing(), ["draw distances: sp01b/levels.reach is not there"])
        digests = []
        for zone in ("E0", "E1"):
            self.put(self.out / f"sp01b/{zone}/scene/Escape_p.vsc", zone)
            digests.append(hashlib.sha256(zone.encode()).digest())
        (self.out / "sp01b/levels.reach").write_bytes(b"VDR1" + bytes([2, 0, 0, 0, 0, 0, 0, 0]) + b"".join(digests))
        self.assertEqual(self.missing(), [])
        self.put(self.out / "sp01b/E1/scene/Escape_p.vsc", "cooked again")
        self.assertEqual(self.missing(), ["draw distances: sp01b/levels.reach is of other scenes"])

    def test_a_sheet_of_marks_without_a_cell_is_red(self):
        self.put(self.out / "sp00/characters/marks.tsv", "sheet\t1\t0\nFx.None\t-1\n")
        self.assertEqual(self.missing(), ["marks: sp00/characters/marks.tsv names no picture"])

    def test_a_screen_has_its_film(self):
        self.put(self.src / "tools/me_screens.h", "x")
        self.put(self.out / "sp01b/E7/scene/materials.tsv", "material\tflags\ttexture\trule\nTv\t0\ta.vtex\tgraph BC1 film=12ab\n")
        self.assertEqual(self.missing(), ["screens: sp01b/E7 Tv: 12ab.film is not there"])
        self.put(self.out / "sp01b/screens/12ab.film", "x")
        self.assertEqual(self.missing(), [])
        self.put(self.out / "sp01b/E7/scene/materials.tsv", "Tv\t0\t-\tno texture expression diagnostic=EmissiveColor=non-2D texture \n")
        self.assertEqual(self.missing(), ["screens: sp01b/E7 Tv has a film that the cook did not get"])

    def test_a_cook_without_the_lists_of_patterns_is_red(self):
        self.put(self.src / "tools/me_spread_layer.h", "x")
        said = "patterns: no material of {} has its pattern apart, so the cook had no list (ME_NO_PATTERNS=1: accept that)"
        self.assertEqual(self.missing(), [said.format("sp01b/E*"), said.format("sp01_z*")])
        with unittest.mock.patch.dict(os.environ, ME_NO_PATTERNS="1"):
            self.assertEqual(self.missing(), [])
        self.put(self.out / "sp01b/E7/scene/materials.tsv", "Floor\tT_Tiles\tgraph pattern-apart=UV0*4,4\n")
        self.assertEqual(self.missing(), [said.format("sp01_z*")])
        self.put(self.out / "sp01_z0/scene/materials.tsv", "Roof\tT_Gravel\tgraph pattern-apart=UV0*8,8\n")
        self.assertEqual(self.missing(), [])

    def test_pictures_for_the_sampler_are_there_when_the_configuration_asks(self):
        said = "textures: no picture of {} is for the sRGB sampler, but SCENE_OPTIONS asks for it"
        self.assertEqual(self.missing(), [])
        with unittest.mock.patch.dict(os.environ, SCENE_OPTIONS="--srgb-textures --diffuse-budget 7.plan"):
            self.put(self.out / "sp01b/textures/old.vtex", "VTX1\x01\x00\x01\x01")  # colour, for the decoder of the shader
            self.assertEqual(self.missing(), [said.format(p) for p in ("sp01b", "sp01_z0", "sp01_z2")])
            for place in ("sp01b/textures", "sp01_z0/scene", "sp01_z2/scene"):
                self.put(self.out / place / "new.vtex", "VTX1\x01\x00\x01\x05")
            self.assertEqual(self.missing(), [])

    def test_an_empty_file_is_a_missing_one(self):
        self.put(self.out / "films/scene_01_FRA.mp4", "")
        self.assertEqual(self.missing(), ["films: scene_01_FRA.mp4 is not there", "films: scene_01 has no voices in FRA"])

    def test_a_film_speaks_every_language_of_the_package(self):
        self.put(self.out / "films/films.tsv", (self.out / "films/films.tsv").read_text().replace("\tINT\t", "\tDEU\t"))
        self.assertEqual(self.missing(), ["films: scene_01 has no voices in INT", "films: scene_02 has no voices in INT"])
        self.assertEqual(self.missing("FRA"), [])

    def test_two_languages_with_the_same_voices_are_red(self):
        shutil.copy(self.out / "sp01_z0/audio/INT/audio.vap", self.out / "sp01_z0/audio/FRA/audio.vap")
        self.assertEqual(self.missing(), ["voices: sp01_z0/audio speaks the same in FRA and INT"])

    def test_a_commit_without_the_cook_asks_for_nothing(self):
        for name in ("me_cook_films.py", "me_cook_menus.cpp"):
            (self.src / "tools" / name).unlink()
        self.put(self.src / "tools/me_cook_characters.cpp", "no such option")
        for name in ("films", "menus"):
            shutil.rmtree(self.out / name)
        (self.out / complete.CROWDS[0] / "crowd.list").unlink()
        (self.out / complete.MARKS[0] / "marks.tsv").unlink()
        self.assertEqual(self.missing(), [])


class Recipe(unittest.TestCase):
    def setUp(self):
        self.cook = self.read("cook.sh")
        self.shared = self.read("streamed.sh")

    def read(self, name):
        return re.sub(r"(?m)^\s*#.*\n", "", (RECIPE / name).read_text(encoding="utf-8"))

    def test_menu_packages_are_stamped_after_the_language_folders_are_written(self):
        self.assertLess(self.cook.index('languages card '), self.cook.index('for folder in "$O/menus"'))
        self.assertIn('"$H/me_pack_textures" "$O/menus/city/TdMainMenu.vsc"', self.cook)

    def test_every_sound_bank_is_cooked_for_every_language_with_its_packages(self):
        banks = [line for line in (self.shared + self.cook).split("\n") if "/me_cook_audio" in line]
        menus = [line for line in banks if " --menus " in line]  # songs and buttons, the same in every language
        self.assertEqual(len(menus), 1)
        self.assertEqual(len(banks), 4)  # a chapter with streamed levels, the tutorial, the two of the Edge, the menus
        for line in [b for b in banks if b not in menus]:
            self.assertRegex(line, r'--loc "\$[ST]/[\w-]+"')
            self.assertRegex(line, r"--lang \$[l4]")
        for cook, call in ((self.cook, 'streamed_bank sp01b "$C" $O/sp01b/audio $l'), (self.read("chapter-cook.sh"), 'streamed_bank $ID "$X" $F/audio $l')):
            self.assertIn(call, cook)
        self.assertEqual(self.cook.count("for l in $VOICES"), 3)
        self.assertNotRegex(self.cook, r"for l in [A-Z]{3}")

    def test_the_characters_and_the_pedestrians_come_from_this_cook(self):
        self.assertEqual(re.findall(r'people --crowd "\$T" \$c (.*?) >', self.cook), ['"$T/sp01_z0"', '"${E[@]}"'])
        self.assertEqual(re.findall(r'people --marks (.*?); }', self.cook), ['"$C" $c "$T/sp00"', '"$T" $c "$T/sp01_z0"', '"$T" $c "${E[@]}"'])
        self.assertLess(self.cook.index('people --cast "$C"'), self.cook.index('people "$C" $c'), "--cast shrinks two pictures of the tutorial")
        for name in ("cook.sh", "env.sh", "streamed.sh"):
            self.assertNotRegex((RECIPE / name).read_text(encoding="utf-8"), "PREVIOUS_OUT|CAST_ROOT")

    def test_a_chapter_is_cooked_with_its_water(self):
        self.assertRegex(self.read("chapter-cook.sh"), r'(?m)^ZONE_OPTIONS="[^"]*--water-layers[ "]')

    def test_the_people_of_a_chapter_come_from_its_zones_and_its_live_sets(self):
        cook, shared = self.read("chapter-cook.sh"), self.read("streamed.sh")
        for call in ('streamed_cast "$X" $F/characters Z "${E[@]}"', 'people --marks "$X" $F/characters "${E[@]}"', 'people --crowd "$X" $F/characters "${E[@]}"'):
            self.assertIn(call, cook)
        run = "\n".join(["S=/s G=/s/graph CHAPTER=sp03 zones=2 live=1", *re.findall(r"(?m)^(?:zone_dir\(\)|ALL=|E=\().*", shared + "\n" + cook), 'echo "${E[@]}"'])
        done = subprocess.run(["bash", "-c", run], capture_output=True, text=True)
        self.assertEqual(done.stdout.split(), ["/s/graph/sp03/E0", "/s/zone1/sp03/E1", "/s/zone-L0/sp03/L0"], done.stderr)
        self.assertRegex(self.read("chapter-presence.sh"), r"(?m)^python3 \S*/loose_meshes\.py .*\|\| rc=1$")

    def test_the_presence_gate_asks_for_the_whole_package(self):
        text = (RECIPE / "presence.sh").read_text(encoding="utf-8")
        self.assertIn("python3 $RECIPE/complete.py $SRC $O", text)
        for check in ("me_chapter_table.py", "loose_meshes.py", "presence_check.py"):
            self.assertRegex(text, rf"(?m)^python3 (?:\S*/)?{re.escape(check)} .*\|\| rc=1$")
        self.assertEqual(text.count("|| rc=1"), 5)
        self.assertTrue(text.rstrip().endswith("exit $rc"))
        cases = (RECIPE / "cases.sh").read_text(encoding="utf-8")
        for name in ("ME_FILMS=$O/films", "ME_GAME=", "ME_CROWD_CHARACTERS=$O/"):
            self.assertIn(name, cases)

    def test_a_cook_that_stops_names_the_job_and_its_last_log(self):
        shared = (RECIPE / "streamed.sh").read_text(encoding="utf-8")
        for name in ("cook.sh", "chapter-cook.sh", "streamed.sh"):
            cook = (RECIPE / name).read_text(encoding="utf-8")
            self.assertNotIn("pids+=($!)", cook.replace("job() { pids+=($!);", ""), "a job without its log")
            started = re.findall(r"(?<![&>])&(?![&\d>])(.*)", re.sub(r"(?m)^\s*#.*\n", "", cook))
            self.assertGreater(len(started), {"cook.sh": 5}.get(name, 0))
            self.assertEqual([line for line in started if not line.startswith(" job ")], [])
        parts = shared[shared.index("pids=(); declare"):shared.index("# the languages of the card")]
        run = """set -euo pipefail
( echo first >a.log; sleep 1.1; echo "me_cook_audio: graph_missing=393" >b.log; false; echo never ) & job a.log b.log
( echo fine >c.log ) & job c.log
( false ) & job unwritten.log
gather
echo went on"""
        with tempfile.TemporaryDirectory() as folder:
            done = subprocess.run(["bash", "-c", parts + run], cwd=folder, capture_output=True, text=True)
        self.assertEqual(done.returncode, 1, done.stderr)
        self.assertEqual(done.stdout.splitlines(), ["failed: b.log", "me_cook_audio: graph_missing=393", "failed: unwritten.log"])

    def test_the_films_of_the_screens_are_all_there_before_the_first_zone(self):
        shared = (RECIPE / "streamed.sh").read_text(encoding="utf-8")
        for name, zones in (("cook.sh", "streamed_zones "), ("chapter-cook.sh", "streamed_zones ")):
            cook = self.read(name)
            self.assertLess(cook.index("screen_films "), cook.index(zones), name)
        part = shared[shared.index("screen_films() {"):shared.index("zone_dir() {")]
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for made in ("src/tools", "data/screens", "stage"):
                (root / made).mkdir(parents=True)
            (root / "data/screens/old.frames").write_text("x")
            # The tool makes the film that is not there with the program that it gets, and stops when that fails.
            (root / "src/tools/me_screen_frames.py").write_text(
                "import pathlib, subprocess, sys\nout = pathlib.Path(sys.argv[1])\n"
                "for p in sys.argv[2:sys.argv.index('--ffmpeg')]:\n"
                "    if not (out / (p + '.frames')).is_file():\n        subprocess.run([sys.argv[-1]], check=True)\n        (out / (p + '.frames')).write_text(p)\n")
            run = 'set -euo pipefail\nSRC=$PWD/src D=$PWD/data S=$PWD/stage; cd stage\n' + part + 'screen_films old $FILM; ls $SCREENS'
            for film, tool, code, said in (("", "false", 0, ["screens-ok", "old.frames"]), ("new", "true", 0, ["screens-ok", "new.frames", "old.frames"]), ("new", "false", 1, None)):
                done = subprocess.run(["bash", "-c", run], cwd=folder, capture_output=True, text=True, env={**os.environ, "FILM": film, "FFMPEG": tool})
                self.assertEqual(done.returncode, code, done.stdout + done.stderr)
                if said:
                    self.assertEqual(done.stdout.split(), said)

    def test_flight_adds_the_stair_poster_only_with_the_pattern_lists(self):
        part = self.cook[self.cook.index("EDGE=$(pattern edge)"):self.cook.index("streamed_zones sp01b")]
        run = 'set -eu\npattern() { :; }\n' + part + 'echo "$ZONE_OPTIONS"'
        poster = ROOT / "tools/routes/flight.billboards.tsv"
        self.assertIn("ad|M_Advertisement.04.MI_Ad_04_4-1_ColC_Pink\t512", poster.read_text(encoding="utf-8").splitlines())
        for disabled in ("", "1"):
            args = subprocess.check_output(["bash", "-c", run], text=True,
                                           env={**os.environ, "ME_NO_PATTERNS": disabled, "SRC": str(ROOT)})
            self.assertEqual("--patterns " + str(poster) in args, not disabled)

    def test_a_missing_list_of_patterns_stops_the_cook_at_once(self):
        # g19 was cooked without its two lists, with a warning only: the floor of a footbridge came out blurred.
        cook = (RECIPE / "cook.sh").read_text(encoding="utf-8")
        part = cook[cook.index("# The surfaces whose pattern"):cook.index("# the cook walks these folders too")]
        for later in ("relink.py", "streamed_zones ", "$(pattern edge)", "$(pattern flight)"):
            self.assertLess(cook.index("# The surfaces whose pattern"), cook.index(later), later)
        run = 'set -euo pipefail\nD=$PWD/data S=$PWD/stage; cd stage\n' + part + 'echo "[$(pattern edge)][$(pattern flight)]"'
        row = "# surface\tsize\nM|Mesh|3\t256\n"
        for edge, flight, none, code in ((row, row, "", 0), (row, None, "", 1), (None, row, "", 1), (row, "", "", 1), ("# surface\tsize\n", row, "", 1),
                                         (None, None, "1", 0), (row, row, "1", 0)):
            with self.subTest(edge=edge, flight=flight, none=none), tempfile.TemporaryDirectory() as folder:
                for made in ("data/patterns", "stage"):
                    (Path(folder) / made).mkdir(parents=True)
                for name, text in (("edge", edge), ("flight", flight)):
                    if text is not None:
                        (Path(folder) / f"data/patterns/{name}.tsv").write_text(text)
                done = subprocess.run(["bash", "-c", run], cwd=folder, capture_output=True, text=True, env={**os.environ, "ME_NO_PATTERNS": none})
                self.assertEqual(done.returncode, code, done.stdout + done.stderr)
                if code:
                    self.assertIn("no patterns/", done.stdout)
                    self.assertIn("ME_NO_PATTERNS=1", done.stdout)
                elif none:
                    self.assertIn("[][]", done.stdout)
                else:
                    self.assertRegex(done.stdout, r"^\[--patterns \S+/stage/patterns/edge\.tsv\]\[--patterns \S+/stage/patterns/flight\.tsv\]$")


class Chapter(unittest.TestCase):
    """A package of one chapter: each zone and live set of its table came with its levels, sounds and draw distances."""
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.out = Path(folder.name)
        table = ("chapter\tSP02\tDrains\tDrain_p\t2\nlevel\tDrain_A\t0\t1\nlevel\tDrain_B\nlevel\tDrain_C\t1\nlive\t0\tDrain_A\tDrain_B\n"
                 "asset\tFX_Rain\nvolumes\tDrain_A\n")
        self.table = self.put("chapter.tsv", table)
        self.survey = self.out / "survey.tsv"
        self.survey.write_text(table, encoding="utf-8")
        for name in ("E0/plain/FX_Rain.upk", "E1/plain/FX_Rain.upk", "E0/plain/TdGame.upk", "E0/collision/Drain_A.volumes.alc"):
            self.put(name, name)
        for zone, levels, packages in (("E0", "Drain_p Drain_A", "Drain_p Drain_A"), ("E1", "Drain_p Drain_A Drain_C", "Drain_C"), ("L0", "Drain_p Drain_A Drain_B", "Drain_B")):
            self.put(zone + "/zone.levels", levels.replace(" ", "\n") + "\n")
            for name in packages.split():
                self.put(f"{zone}/plain/{name}.upk", name)
        scenes = [self.put(f"E{i}/scene/Drain_p.vsc", f"scene {i}") for i in (0, 1)]
        named = b"".join(hashlib.sha256(p.read_bytes()).digest() for p in scenes)
        (self.out / "sp02/levels.reach").write_bytes(b"VDR1" + (2).to_bytes(4, "little") + bytes(4) + named)
        for name in ("levels.vlp", "E0/stream-ahead.txt", "E0/stream-units.txt", "characters/cast.list", "characters/celeste.vsk", "characters/body-a.vsk",
                     "audio/FRA/audio.vap", "audio/FRA/audio.vst", "characters/marks.vtex", "characters/weapon-A-1.vsk"):
            self.put(name, name)
        self.put("characters/marks.tsv", "sheet\t8\t1\nFx.Metal\t0\n")
        self.put("characters/weapons.list", "weapon-A-1.vsk\t2\n")
        self.put("characters/weapon-paths.list", "weapon-A-1.vsk\twp_a.sk_a\n")
        self.put("characters/crowd.list", "")
        self.put("characters/bodies.list", "ch.sk\t-\tbody-a.vsk\t2\t-\n")

    def put(self, name, text):
        path = self.out / "sp02" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def missing(self):
        shown = io.StringIO()
        with contextlib.redirect_stdout(shown):
            code = complete.main(["complete.py", "--chapter", "sp02", "--survey", str(self.survey), str(self.out), "FRA"])
        found = [line.split(None, 1)[1] for line in shown.getvalue().splitlines() if line.startswith("RED")]
        self.assertEqual(code, 1 if found else 0)
        return found

    def test_a_whole_chapter_misses_nothing(self):
        self.assertEqual(self.missing(), [])

    def test_a_live_set_without_its_list_or_its_package_is_named(self):
        (self.out / "sp02/L0/plain/Drain_B.upk").unlink()
        self.assertEqual(self.missing(), ["zones: no package of Drain_B, asked by L0"])
        (self.out / "sp02/L0/zone.levels").unlink()
        self.assertEqual(self.missing(), ["zones: L0/zone.levels is not there"])

    def test_the_table_names_the_volumes_and_the_loose_packages(self):
        whole = self.table.read_text(encoding="utf-8")
        # What me_chapter_table.py alone writes: no row of the two.
        self.table.write_text(whole.partition("asset")[0], encoding="utf-8")
        self.assertEqual(self.missing(), ['table: chapter.tsv has no row "volumes" for Drain_A', 'table: chapter.tsv has no row "asset" for FX_Rain'])
        self.table.write_text(whole + "volumes\tDrain_C\nasset\tFX_Snow\n", encoding="utf-8")
        self.assertEqual(self.missing(), ["table: chapter.tsv names Drain_C, no movement volumes of it", "table: chapter.tsv names FX_Snow, no package of it"])
        self.table.write_text(whole, encoding="utf-8")
        self.survey.write_text(whole + "asset\tFX_Fog\n", encoding="utf-8")  # the survey asked for it, and no zone got it
        self.assertEqual(self.missing(), ['table: chapter.tsv has no row "asset" for FX_Fog'])
        self.survey.unlink()
        self.assertEqual(self.missing(), ["table: the survey of the chapter is not there"])

    def test_large_placed_bodies_get_individual_rows_but_factories_must_fit_a_shared_row(self):
        def body(name, vertices):
            self.put("characters/" + name, "")
            (self.out / "sp02/characters" / name).write_bytes(b"VSK1" + bytes(12) + vertices.to_bytes(4, "little") + bytes(92))
        self.put("characters/cast.list", "Drain_p\t1\tbag.vsk\tBag.SK_Bag\tplaced\t\t1\n"
                 "Drain_p\t2\tbag.vsk\tBag.SK_Bag\tplaced\t\t1\nDrain_p\t3\tman.vsk\tA.SK_Man\tdriven\t\t1\n")
        body("bag.vsk", 1200)
        body("man.vsk", 9000)
        self.assertEqual(self.missing(), [])
        body("bag.vsk", 3235)
        self.assertEqual(self.missing(), [])
        self.put("characters/cast.list", "".join(f"Drain_p\t{i}\tbag.vsk\tBag.SK_Bag\tplaced\t\t1\n" for i in range(41)))
        self.assertEqual(self.missing(), ["sp02/characters/cast.list needs 41 dedicated prop rows, only 40 exist"])
        self.put("characters/cast.list", "Drain_p\t1\tbag.vsk\tBag.SK_Bag\tfactory\t\t1\n")
        self.assertEqual(self.missing(), ["placed bodies: sp02/characters/bag.vsk (Bag.SK_Bag) has 3235 vertices, a row holds 1200"])
        (self.out / "sp02/characters/bag.vsk").unlink()
        self.assertEqual(self.missing(), ["placed bodies: sp02/characters/bag.vsk (Bag.SK_Bag) is not there"])

    def test_the_table_the_pack_and_the_sounds_are_asked_for(self):
        for name, said in (("levels.vlp", "zones: levels.vlp is not there"), ("audio/FRA/audio.vst", "voices: sp02/audio/FRA/audio.vst is not there"),
                           ("levels.reach", "draw distances: sp02/levels.reach is not there"), ("chapter.tsv", "zones: chapter.tsv is not there or names no zone")):
            path = self.out / "sp02" / name
            kept = path.read_bytes()
            path.unlink()
            self.assertEqual(self.missing(), [said])
            path.write_bytes(kept)

    def test_weapon_paths_cover_all_base_meshes(self):
        self.put("characters/weapon-A-1.l1.vsk", "x")
        self.assertEqual(self.missing(), [])
        self.put("characters/weapon-B-1.vsk", "x")
        self.assertEqual(self.missing(), ["weapons: no mesh path for weapon-B-1.vsk"])

    def test_the_marks_the_weapons_the_pedestrians_and_the_screens_are_asked_for(self):
        for name, said in (("characters/marks.tsv", "marks: sp02/characters/marks.tsv names no picture"),
                           ("characters/marks.vtex", "marks: sp02/characters/marks.vtex is not there"),
                           ("characters/weapons.list", "weapons: sp02/characters/weapons.list is not there"),
                           ("characters/weapon-paths.list", "weapons: sp02/characters/weapon-paths.list is not there"),
                           ("characters/weapon-A-1.vsk", "weapons: weapon-A-1.vsk is not there"),
                           ("characters/crowd.list", "crowd: sp02/characters/crowd.list names no body")):
            path = self.out / "sp02" / name
            kept = path.read_bytes()
            path.unlink()
            self.assertEqual(self.missing(), [said])
            path.write_bytes(kept)
        self.put("characters/crowd.list", "mesh\tPeds.Man\tcrowd-man.vsk\n")
        self.assertEqual(self.missing(), ["crowd: sp02/characters/crowd-man.vsk is not there"])
        self.put("characters/crowd.list", "")
        self.put("E1/scene/materials.tsv", "Tv\t0\ta.vtex\tgraph BC1 film=12ab\n")
        self.assertEqual(self.missing(), ["screens: sp02/E1 Tv: 12ab.film is not there"])


if __name__ == "__main__":
    unittest.main()
