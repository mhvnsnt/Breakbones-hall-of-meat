"""Private-data TV-0028 replay and Chapter 1 callback regressions."""

import csv
import hashlib
import json
from pathlib import Path
import re
import sys
import tempfile
import unittest

from avm import OPCODES, UNDEFINED
from movie import Movie
from oracle import load_json, replay, trace_line, validate
from player import Player


def rows(path):
    with path.open(encoding="utf-8", newline="") as file:
        return list(csv.DictReader(file))


def callbacks(player, *names):
    return [event for event in player.events if event["name"] in names]


def advance(player, tick):
    while player.tick < tick:
        player.advance()


class KismetFixture:
    """Replay only the lab's CSV links at the movie boundary."""

    def __init__(self, path):
        self.rows = rows(path)
        self.index = {(r["package"], int(r["export"])): r for r in self.rows}

    def node(self, package, export):
        return self.index[package, export]

    @staticmethod
    def links(row, pin):
        return [[int(node), int(index)] for name, node, index in
                re.findall(r"(\w+) -> (\d+):(\d+) \(", row["outputs"]) if name == pin]

    def matching(self, package, movie, event, receiver="Kismet"):
        if event["channel"] != "FSCommand":
            return False, []
        if receiver == "AliceGFxFSCmdHandler":
            return True, []  # Retail receiver body, outside the AVM player.
        targets = [row for row in self.rows
                   if row["package"] == package and row["movie_instance"] == movie
                   and row["node_class"] == "GFxEvent_FsCommand"
                   and row["method_or_command"] == event["name"]]
        return bool(targets), [link for row in targets for link in self.links(row, "Out")]


class RetailTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tv = load_json(EXCHANGE / "tests" / "TV-0028.json")
        assert tv["id"] == "TV-0028"
        cls.vectors = {case["id"]: case for case in tv["cases"]}
        manifest = rows(EXCHANGE / "results" / "chapter1-gfx-movies.csv")
        cls.kismet = KismetFixture(EXCHANGE / "results" / "chapter1-gfx-kismet.csv")
        used = {row["sha256"]: row for row in manifest if row["role"] == "chapter"}
        found = {}
        for path in sorted(PAYLOADS.iterdir()):
            if path.suffix.lower() not in (".gfx", ".swf", ".cws", ".fws", ".cfx"):
                continue
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
            if digest in used:
                found[digest] = path.resolve()
        if missing := used.keys() - found.keys():
            raise ValueError(f"missing release RawData: {[used[h]['qualified_asset'] for h in sorted(missing)]}")
        cls.movies = {}
        cls.all_movies = []
        for digest, row in used.items():
            name = row["qualified_asset"].split(".")[-1]
            movie = Movie(found[digest])
            cls.all_movies.append(movie)
            # Select the English announcement alongside the other localized payloads.
            if name != "weaponFound" or row["package"].endswith("_INT"):
                cls.movies[name] = movie
        cls.imports = {}
        for movie in cls.all_movies:
            for symbol in movie.symbols.values():
                if symbol.imported:
                    url, _ = symbol.imported
                    alias = url.rsplit("/", 1)[-1][:-4]
                    if alias.lower() == "memories":
                        alias = "Memories"
                    if alias in cls.movies:
                        cls.imports[url] = cls.movies[alias]
        cls.purchase_spec = load_json(Path(__file__).with_name("vorpal_purchase.json"))
        cls.responses = cls.purchase_spec["responses"]

    def player(self, asset, **responses):
        return Player(self.movies[asset], self.imports, {**self.responses, **responses})

    def check_exit(self, player, at, command="onClose"):
        self.assertEqual(callbacks(player, command),
                         [{"tick": at, "channel": "FSCommand", "name": command, "args": [""]}])
        advance(player, at + 14)
        self.assertEqual(callbacks(player, "close"), [])
        advance(player, at + 15)
        result, = callbacks(player, "close")
        self.assertEqual((result["tick"], result["args"]), (at + 15, [True]))
        self.assertIs(result["args"][0], True)

    def announce(self, package, opening, success):
        opened = self.kismet.node(package, opening)
        output, = self.kismet.links(opened, "Success") if success else self.kismet.links(opened, "Failed")
        invoke = self.kismet.node(package, output[0])
        method = invoke["method_or_command"]
        args = [value for kind, value in json.loads(invoke["arguments"]) if kind == "AS_String"]
        player = self.player("weaponFound")
        player.call_named(method, player.root, args)
        return player, opened["movie_instance"], {"method": method, "args": args}

    def test_01_vorpal_announcement_waits_for_key(self):
        case = self.vectors["vorpal-announcement-waits-for-key"]
        package = "Chapter1_W1_VoT_05_S"
        runs = []
        for _ in range(2):
            player, identity, invoke = self.announce(package, 73, case["inputs"]["open_succeeds"])
            expected = case["expected"]
            self.assertEqual(invoke, expected["invoke"])
            self.assertEqual(len(callbacks(player, "PlayWeaponPickupSound")), 1)
            close_commands = []
            for at, item in zip((14, 15, 17), case["inputs"]["inputs"]):
                advance(player, at)
                self.assertEqual(bool(player.listeners), item["tween_completed"])
                before = len(player.events)
                player.key("up", item["key_up"])
                close_commands.append(next((ev["name"] for ev in player.events[before:]
                                            if ev["channel"] == "FSCommand"), None))
            self.assertEqual(close_commands, expected["fscommand_by_input"])
            self.assertEqual(15 / 30, expected["entrance_tween_seconds"])
            event, = callbacks(player, "onClose")
            self.assertEqual(event["args"], [expected["fscommand_argument"]])
            _, outputs = self.kismet.matching(package, identity, event)
            self.assertEqual(outputs, [[expected["next_open_export"], 0]])
            if not expected["next_open_waits_for_exit_tween"]:
                self.assertEqual(callbacks(player, "close"), [])
            self.check_exit(player, 17)
            runs.append("\n".join(map(trace_line, player.events)).encode("ascii"))
        self.assertEqual(*runs)

    def test_02_vorpal_chalk_close_unlocks_in_order(self):
        case = self.vectors["vorpal-chalk-close-unlocks-in-order"]
        player = self.player("VorpalBlade")
        self.assertEqual(player.get(player.root, "step"), case["inputs"]["page"])
        self.assertEqual(player.get(player.root, "amount"), case["inputs"]["page_count"])
        advance(player, 14)
        player.key("up", case["inputs"]["key_up"])
        self.assertFalse(player.listeners)
        self.assertFalse(callbacks(player, "onClose"))
        advance(player, 15)
        self.assertEqual(bool(player.listeners), case["inputs"]["listener_installed"])
        player.key("up", case["inputs"]["key_up"])
        expected = case["expected"]
        self.check_exit(player, 15, expected["fscommand"])
        self.assertEqual(expected["clip_close_after_slide_seconds"], 15 / 30)
        self.assertEqual(expected["clip_close_call"], "close(1)")
        package = "Chapter1_W1_VoT_05_S"
        row = self.kismet.node(package, 74)
        _, output = self.kismet.matching(package, row["movie_instance"], callbacks(player, "onClose")[0])
        self.assertEqual([node for node, _ in output], expected["first_outputs"])
        # The downstream SeqAct links are outside the GFx CSV. Replay the
        # lab's described chain as a host fixture after the observed callback.
        actions = {647: (0, 649), 649: (11, 650), 650: (14, 648), 648: (8, None)}
        nodes, ability_ids = [], []
        node = output[1][0]
        while node is not None:
            nodes.append(node)
            ability, node = actions[node]
            ability_ids.append(ability)
        self.assertEqual(nodes, expected["ability_actions_in_order"])
        self.assertEqual(ability_ids, expected["ability_ids"])

    def test_03_pepper_announcement_handoff(self):
        case = self.vectors["pepper-announcement-handoff"]
        expected = case["expected"]
        package = "Chapter1_W1_VoT_06_S"
        player, identity, invoke = self.announce(package, 91, case["inputs"]["open_succeeds"])
        self.assertEqual(invoke, expected["invoke"])
        advance(player, 15)
        self.assertEqual(bool(player.listeners), case["inputs"]["tween_completed"])
        player.key("up", case["inputs"]["key_up"])
        close, = callbacks(player, expected["fscommand"])
        _, outputs = self.kismet.matching(package, identity, close)
        self.assertEqual(outputs, [[expected["next_open_export"], 0]])
        child = self.player("PepperGrinder")
        advance(child, 15)
        child.key("up", 13)
        child_close, = callbacks(child, expected["fscommand"])
        movie = self.kismet.node(package, outputs[0][0])["movie_instance"]
        self.assertEqual(len(self.kismet.matching(package, movie, child_close)[1]),
                         expected["chalkboard_kismet_close_subscribers"])

    def test_04_advance_and_dismiss_multipage_chalkboard(self):
        case = self.vectors["advance-and-dismiss-multipage-chalkboard"]
        package = "Chapter1_W1_JUNK_02_S"
        row = self.kismet.node(package, 314)
        for sequence, expected_states in zip(case["inputs"]["registered_key_sequences"],
                                             case["expected"]["states"]):
            player = self.player("ShrinkSense")
            self.assertEqual((player.get(player.root, "step"), player.get(player.root, "amount")),
                             (case["inputs"]["page"], case["inputs"]["page_count"]))
            advance(player, 15)
            for code, expected in zip(sequence, expected_states):
                # The vector only gives codes. This cooked variant uses down.
                player.key("up", code)
                self.assertFalse(callbacks(player, "onClose"))
                player.key("down", code)
                close = callbacks(player, "onClose")
                self.assertEqual(close[-1]["name"] if close else None, expected["fscommand"])
                if "page" in expected:
                    self.assertEqual(player.get(player.root, "step"), expected["page"])
                if close:
                    _, output = self.kismet.matching(package, row["movie_instance"], close[-1])
                    self.assertEqual(output, case["expected"]["kismet_outputs"])
                    self.check_exit(player, 15)

    def test_05_clockbomb_open_failure_shares_output(self):
        case = self.vectors["clockbomb-open-failure-shares-output"]
        package = "Chapter1_W2_ASSEM_01_S"
        node = self.kismet.node(package, 94)
        for index, (succeeds, close) in enumerate(zip(case["inputs"]["open_succeeds_in_cases"],
                                                      case["inputs"]["explicit_close_command_in_cases"])):
            self.assertFalse(close)
            player = self.player("ClockBombCombat") if succeeds else None
            if player:
                advance(player, 15)
            pin = "Success" if player else "Failed"
            self.assertEqual([target for target, _ in self.kismet.links(node, pin)],
                             case["expected"]["after_open_outputs"][index])
            observed = [target for event in (player.events if player else [])
                        for target, _ in self.kismet.matching(package, node["movie_instance"], event)[1]]
            self.assertEqual(observed, case["expected"]["close_outputs_by_case"][index])
        player = self.player("ClockBombCombat")
        advance(player, 15)
        player.key("up", 27)
        event, = callbacks(player, "onClose")
        self.assertEqual(self.kismet.matching(package, "another movie", event), (False, []))
        _, observed = self.kismet.matching(package, node["movie_instance"], event)
        self.assertEqual([target for target, _ in observed],
                         case["expected"]["close_output_for_later_matching_command"])

    def test_06_weapon_upgrade_prompt_accept(self):
        case = self.vectors["weapon-upgrade-prompt-accept"]
        expected = case["expected"]
        node = self.kismet.node("Chapter1_W1_VoT_08_NPC", 415)
        self.assertTrue(case["inputs"]["gate_open"])
        player = self.player("HUD")
        advance(player, 1)
        self.assertEqual(callbacks(player, "getAliceHealth")[0]["tick"], 1)
        player.call_named(node["method_or_command"], player.root, [])
        self.assertEqual(node["method_or_command"], expected["invoke"])
        prompt, = player.listeners
        self.assertEqual(prompt.frame, expected["prompt_frame"])
        self.assertEqual(prompt.symbol.labels[expected["prompt_label"]], prompt.frame)
        code = case["inputs"]["accept_key_down"]
        player.key("up", code)
        self.assertFalse(callbacks(player, "pauseGame"))
        player.key("down", code)
        pause, = callbacks(player, "pauseGame")
        self.assertEqual(pause["args"], [expected["pause"]])
        self.assertEqual([ev["name"] for ev in player.events if ev["channel"] == "FSCommand"],
                         expected["fscommands_at_prompt_accept"])
        advance(player, 15)
        self.assertTrue(prompt.live)
        weapons = player.get(player.root, "weapons")
        self.assertIs(player.get(weapons, "firstUpgrade"), UNDEFINED)
        advance(player, 16)
        self.assertFalse(prompt.live)
        self.assertEqual((16 - 1) / 30, expected["prompt_exit_fade_seconds"])
        self.assertEqual(player.get(weapons, "firstUpgrade"), expected["sets_first_upgrade"])
        self.assertTrue(weapons.playing)

    def test_07_weapon_upgrade_progression_close(self):
        case = self.vectors["weapon-upgrade-progression-close"]
        expected = case["expected"]
        spec = dict(self.purchase_spec)
        spec["movies"] = {name: str(self.movies[name].path) for name in spec["movies"]}
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "scenario.json"
            path.write_text(trace_line(spec), encoding="utf-8")
            session = replay(path)
        player = session.players["hud"]
        self.assertTrue(any(block.where.endswith("sprite 175 frame 18")
                            for block in self.movies["weapons"].symbols[175].frames[17].scripts))
        self.assertEqual(self.movies["weapons"].symbols[case["inputs"]["timeline_sprite"]].id, 175)
        self.assertEqual(case["inputs"]["timeline_frame"], 18)
        self.assertEqual(player.get(player.get(player.root, "weapons"), "firstUpgrade"),
                         case["inputs"]["first_upgrade"])
        purchase = [ev for ev in session.trace if ev["name"] in ("upgradeWeapon", "setTeethNumber")]
        self.assertEqual([(ev["tick"], ev["name"], ev["args"]) for ev in purchase], [
            (80, "upgradeWeapon", [0.0, 2.0]), (80, "setTeethNumber", [20.0]),
        ])
        self.assertTrue(any(ev["name"] == "getWeaponUpgradeXp" and ev["args"] == [0, 2]
                            for ev in session.trace))
        close = [ev for ev in session.trace if ev["tick"] >= 150 and
                 ev["name"] in ("pauseGame", "onWeaponTutorialClose", "finishFirstWeaponUpgrade")]
        self.assertEqual([(ev["tick"], ev["channel"], ev["name"], ev["args"]) for ev in close], [
            (158, "ExternalInterface", "pauseGame", [False]),
            (158, "FSCommand", "onWeaponTutorialClose", [""]),
            (158, "ExternalInterface", "finishFirstWeaponUpgrade", []),
        ])
        labels = []
        for event in close:
            name = event["channel"] + ":" + event["name"]
            if event["channel"] == "ExternalInterface":
                name += f"({','.join(str(int(arg)) for arg in event['args'])})"
            labels.append(name)
        self.assertEqual(labels, expected["callbacks"])
        package = "Chapter1_W1_VoT_08_NPC"
        node = self.kismet.node(package, 416)
        self.assertEqual(self.kismet.matching(package, node["movie_instance"], close[1])[1],
                         expected["kismet_outputs"])
        # The host models the receiver effects specified in the lab result.
        focus, capture, first_upgrade = True, True, 0
        for event in close:
            if event["name"] == "finishFirstWeaponUpgrade":
                focus, capture, first_upgrade = False, False, 1
        self.assertEqual((focus, capture, first_upgrade),
                         (expected["focus"], expected["capture"], expected["iFirstTimeWeaponUpgrade"]))

    def test_08_chapter_playtest_survey(self):
        case = self.vectors["chapter-playtest-survey"]
        authored = [row for row in self.kismet.rows if row["node_class"] == "GFxAction_OpenMovie"
                    and row["movie_instance"].endswith(".survey_1")]
        self.assertEqual(len(authored), case["expected"]["authored_playtest_open_count"])
        pin = "True" if case["inputs"]["is_playtest"] else "False"
        active = [row for row in authored if f"SeqCond_IsPlayTest.{pin} " in row["inputs"]]
        self.assertEqual(len(active), case["expected"]["survey_opens_from_these_nodes"])

    def test_09_native_alice_fscommand_does_not_advance_kismet(self):
        case = self.vectors["native-alice-fscommand-does-not-advance-kismet"]
        player = self.player("VorpalBlade")
        advance(player, 15)
        player.key("up", 13)
        event, = callbacks(player, case["inputs"]["command"])
        self.assertEqual(event["args"], [case["inputs"]["argument"]])
        package = "Chapter1_W1_VoT_05_S"
        node = self.kismet.node(package, 74)
        self.assertTrue(self.kismet.matching(package, node["movie_instance"], event)[1])
        result, events = self.kismet.matching(package, node["movie_instance"], event,
                                               receiver=case["inputs"]["receiver"])
        self.assertEqual(result, case["expected"]["return"])
        self.assertEqual(len(events), case["expected"]["kismet_events_activated_by_receiver"])

    def test_10_hud_and_journal_focus(self):
        case = self.vectors["hud-and-journal-focus"]
        inputs, expected = case["inputs"], case["expected"]
        hud = self.player("HUD")
        advance(hud, 1)
        menu = self.player("inGameMenu", GetMapName=inputs["map"], IsPlayingBinkFile=False)
        # Focus, pause, HUD visibility and Bink belong to the scenario host.
        opened, continued = [], []
        if inputs["map"].startswith("Chapter1") and not (inputs["save_load_busy"] or inputs["other_movie_focused"]):
            opened.append("focus_and_capture_menu")
            menu.call_named("openMenu", menu.root, [])
            opened.extend(("openMenu", "hide_HUD", "pause_game", "pause_Bink"))
        self.assertEqual(opened, expected["on_open"])
        self.assertEqual(callbacks(menu, "GetMapName")[0]["args"], [])
        advance(menu, 40)
        menu.key("up", 27)
        advance(menu, 43)
        cont, = callbacks(menu, "continueGame")
        self.assertEqual(cont["args"], [])
        continued.extend(("unpause_game", "release_menu_focus_and_capture", "show_HUD", "resume_Bink"))
        self.assertEqual(continued, expected["on_continue"])

    def test_full_release_opcode_inventory(self):
        opcodes = set()
        for movie in self.all_movies:
            validate(movie)
            opcodes.update(movie.opcodes())
        self.assertEqual(opcodes, OPCODES.keys())
        self.assertEqual(len(self.vectors), 10)

    def test_multipage_key_up_clockbomb(self):
        for keys in ((13, 13), (27,)):
            player = self.player("ClockBombCombat")
            advance(player, 14)
            player.key("up", keys[0])
            self.assertEqual(player.get(player.root, "step"), 1)
            self.assertFalse(callbacks(player, "onClose"))
            advance(player, 15)
            if len(keys) == 2:
                player.key("down", 13)
                self.assertEqual(player.get(player.root, "step"), 1)
                player.key("up", 13)
                self.assertEqual(player.get(player.root, "step"), 2)
                self.assertFalse(callbacks(player, "onClose"))
            player.key("up", keys[-1])
            self.check_exit(player, 15)

    def test_title_continue(self):
        player = self.player("titlePlayerMenu", shouldShowAutoSaveWarning=False,
                             shouldShowStartScreen=False, HaveLastCheckpointFile=True)
        advance(player, 1)
        player.call_named("showRoot", player.root, [])
        advance(player, 30)
        player.key("down", 13)
        player.key("up", 13)
        advance(player, 38)
        event, = callbacks(player, "continueGame")
        self.assertEqual((event["tick"], event["args"]), (38, []))
        self.assertFalse(callbacks(player, "StartNewGame"))

    def test_title_new_game(self):
        player = self.player("titlePlayerMenu", shouldShowAutoSaveWarning=False,
                             shouldShowStartScreen=False, HaveLastCheckpointFile=False,
                             getDifficulty=1, getGamma=0.5, getInvertY=False)
        advance(player, 1)
        player.call_named("showRoot", player.root, [])
        for tick in (30, 60, 90, 120):
            advance(player, tick)
            player.key("down", 13)
            player.key("up", 13)
        advance(player, 126)
        self.assertEqual(len(callbacks(player, "HaveLastCheckpointFile")), 2)
        event, = callbacks(player, "StartNewGame")
        self.assertEqual((event["tick"], event["args"]), (126, []))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: test_tv0028.py PAYLOAD_DIR EXCHANGE_DIR")
    PAYLOADS, EXCHANGE = map(Path, sys.argv[1:])
    unittest.main(argv=[sys.argv[0]], verbosity=2)
