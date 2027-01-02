"""The rows of a level pack, and a chapter that plays with them."""
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import level_sets  # noqa: E402


class Sets(unittest.TestCase):
    def test_a_part_of_another_set_needs_no_row(self):
        lines = ["held frame=0 E0 Start +A+B", "other +A", "held frame=9 E0 Start +A+B+C", "held frame=12 E1 Next +C+D",
                 "held frame=15 E1 Next "]
        self.assertEqual(level_sets.largest(level_sets.held(lines)), [frozenset("ABC"), frozenset("CD")])


class StoryPacks(unittest.TestCase):
    chapters = (("sp05", "mall", 10), ("sp06", "factory", 7), ("sp07", "boat", 7))

    @staticmethod
    def rows(name):
        return (ROOT / "tools/routes" / (name + ".level-sets.txt")).read_text(encoding="utf-8").splitlines()

    def test_sweep_rows_are_maximal_and_fit_the_mask_with_all_restores(self):
        for chapter, name, zones in self.chapters:
            with self.subTest(chapter=chapter):
                rows = self.rows(name)
                sets = [frozenset(row.split("+")) for row in rows]
                self.assertTrue(rows)
                self.assertLessEqual(zones + len(rows), 64)
                self.assertEqual(rows, ["+".join(sorted(row)) for row in level_sets.largest(sets)])

    def test_story_packs_fit_the_three_banks_and_match_their_sources(self):
        need = ("ME_STREAM_PACK", "ME_STORY_TABLE", "ME_STORY_STAGE", "ME_CHAPTER_CHUNKS")
        if not all(os.environ.get(key) for key in need):
            self.skipTest("needs " + ", ".join(need))
        tool, table, stage, chunks = (os.environ[key] for key in need)
        profile = json.loads((ROOT / "games/mirrors-edge-sp03.json").read_text(encoding="utf-8"))["packs"]["sp03"]
        budget = ["--free", *map(str, profile["free"]), "--cap", "83886080"]
        command = [tool, "--chapters", table]
        for chapter, name, zones in self.chapters:
            with self.subTest(chapter=chapter), tempfile.TemporaryDirectory() as folder:
                pack = Path(folder) / "levels.vlp"
                build = [chapter.upper(), Path(chunks) / chapter, pack, *map(str, range(zones)), *self.rows(name)]
                check = ["--check", pack, "--stage", chapter.upper(), Path(stage) / chapter]
                for args in (build, check):
                    run = subprocess.run([*command, *args, *budget], text=True, stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT)
                    self.assertEqual(run.returncode, 0, run.stdout[-1200:])


class Jacknife(unittest.TestCase):
    def play(self, folder, name, **more):
        need = ("ME_PLAYER_EXE", "ME_CAMPAIGN_DATA_ROOT", "ME_STORY_STAGE", "ME_STORY_TABLE", "ME_STORY_PACK")
        if not all(os.environ.get(key) for key in need):
            self.skipTest("needs " + ", ".join(need))
        player, data, stage, table, pack = (os.environ[key] for key in need)
        env = dict(os.environ, ME_LEVEL_PACK=pack, AMR_STREAM_UNITS="8192", ME_ROUTE_SEED="2", **more)
        log = open(Path(folder) / (name + ".log"), "w+", encoding="utf-8", errors="replace")
        self.addCleanup(log.close)
        return log, subprocess.Popen([player, "--chapters", table, "--chapter", "SP02", data, stage + "/sp02",
                                      ROOT / "tools/routes/jacknife.route", Path(folder) / (name + ".tsv"), "Canals"],
                                     env=env, stdout=log, stderr=log)

    def test_the_route_never_lacks_room_and_goes_on_without_it(self):
        """The pack as it is, one MiB less for the vertices, and four MiB less."""
        with tempfile.TemporaryDirectory() as folder:
            runs = {name: self.play(folder, name, **more) for name, more in
                    {"whole": {}, "one": {"ME_BANK_CUT": "0:1"}, "four": {"ME_BANK_CUT": "0:4"}}.items()}
            counts = {}
            for name, (log, run) in runs.items():
                run.wait(timeout=600)
                log.seek(0)
                text = log.read()
                last = (Path(folder) / (name + ".tsv")).read_text(encoding="utf-8").splitlines()[-1].split("\t")
                self.assertEqual((last[3], last[4]), ("jk_lastjump", "0"), name + text[-500:])  # every step is done
                line = re.search(r"^display pools: (.*)", text, re.M).group(1)
                counts[name] = {key: int(n) for key, n in re.findall(r"([a-z_]+)=(\d+)", line.replace("a level=", "lack="))}
        self.assertEqual(set(counts["whole"].values()), {0}, counts)
        self.assertGreater(counts["four"]["too_big"], 0, counts)
        self.assertGreater(counts["one"]["reloaded"] + counts["one"]["elsewhere"], 0, counts)
        self.assertEqual(counts["one"]["lack"], 0, counts)


class Recipe(unittest.TestCase):
    def test_streamed_recipe_asks_the_cooker_about_live_pictures(self):
        bash = "/opt/homebrew/bin/bash" if Path("/opt/homebrew/bin/bash").exists() else "bash"
        try:
            if subprocess.call([bash, "-c", "((BASH_VERSINFO[0] >= 4))"]):
                self.skipTest("release recipes need Bash 4 or later")
        except FileNotFoundError:
            self.skipTest("release recipes need Bash")
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            cook = root / "me_sp01_cook"
            cook.write_text("#!/bin/sh\nprintf '%s\\n' \"$@\"\n", encoding="utf-8")
            cook.chmod(0o755)
            script = """
                set -eu
                S=$PWD L=$PWD D=$PWD COOK_DATA=$PWD/data
                rsync() { true; }
                source "$1"
                streamed_zone CH data graph L2
            """
            subprocess.run([bash, "-c", script, "bash", ROOT / "tools/deploy/recipes/streamed.sh"],
                           cwd=root, check=True, stdout=subprocess.PIPE)
            args = (root / "zoneL2.log").read_text(encoding="utf-8").splitlines()
            self.assertEqual(set(args[args.index("--only") + 1].split(",")), {"boot", "collision", "scene"})
            self.assertIn("--streamed", args)
            self.assertNotIn("--srgb-textures", args)
            subprocess.run([bash, "-c", script, "bash", ROOT / "tools/deploy/recipes/streamed.sh"], cwd=root, check=True, stdout=subprocess.PIPE,
                           env={**os.environ, "SCENE_OPTIONS": "--srgb-textures --diffuse-budget /data/patterns/7.plan"})
            args = (root / "zoneL2.log").read_text(encoding="utf-8").splitlines()
            at = args.index("--srgb-textures")
            self.assertEqual(args[at:at + 5], ["--srgb-textures", "--diffuse-budget", "/data/patterns/7.plan", "--set", "L2"])


class Mall(unittest.TestCase):
    def test_only_the_last_roof_needs_a_live_scene(self):
        need = ("ME_SP01_COOK", "ME_CAMPAIGN_DATA_ROOT", "ME_STORY_STAGE", "ME_STORY_TABLE")
        if not all(os.environ.get(key) for key in need):
            self.skipTest("needs " + ", ".join(need))
        cook, data, stage, table = (os.environ[key] for key in need)
        with tempfile.TemporaryDirectory() as folder:
            graph = Path(folder)
            for name in ("plain", "texture-views"):
                source = Path(stage).resolve() / name
                if source.exists():
                    (graph / name).symlink_to(source, target_is_directory=True)
            # E0 exceeds the static budget when its vertices are charged to video memory.
            result = subprocess.run([cook, data, graph, "--chapters", table, "--chapter", "SP05", "--set", "L0,L1,L2,E0",
                                     "--shared-textures", "--streamed", "--only", "scene"], stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True)
            self.assertEqual(result.returncode, 0, result.stdout[-1000:])
            root = graph / "sp05"
            self.assertEqual(sorted(p.parent.parent.name for p in root.glob("*/scene/*.vsc")), ["E0", "L2"])
            for name in ("E0", "L2"):
                self.assertTrue((root / name / "scene/Mall_p.vsc.vsl").is_file())
            lines = (root / "L2/scene/source-map.csv").read_text(encoding="utf-8").splitlines()
            owners = {line.rsplit(",", 1)[-1] for line in lines[1:]}
            self.assertTrue({"Mall_Roof", "Mall_Roof_Art"} <= owners)


class GameFiles(unittest.TestCase):
    def test_every_file_that_a_pack_names_is_in_the_tree(self):
        """games/mirrors-edge-sp03.json named rows that nobody had added: level_pack.py would have stopped there."""
        packs = 0
        for game in sorted((ROOT / "games").glob("*.json")):
            for chapter, pack in json.loads(game.read_text(encoding="utf-8")).get("packs", {}).items():
                play = pack.get("play", {})
                for name in (pack.get("row_file"), pack.get("ahead"), play.get("route"), play.get("console")):
                    self.assertTrue(name is None or (ROOT / name).is_file(), f"{game.name} {chapter}: {name}")
                packs += 1
        self.assertGreater(packs, 2)

if __name__ == "__main__":
    unittest.main()
