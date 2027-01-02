"""TV-0028 on the native controller plus exact modal callback comparisons."""

import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

import test_tv0028 as assets


class NativeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        assets.RetailTests.setUpClass()
        cls.fixture = assets.RetailTests()
        cls.vectors = cls.fixture.vectors
        cls.kismet = cls.fixture.kismet

    def native(self, commands):
        result = subprocess.run([BINARY], input="\n".join(commands) + "\n", text=True,
                                capture_output=True, check=True)
        return [json.loads(line) for line in result.stdout.splitlines()]

    @staticmethod
    def callbacks(rows, name):
        return [row for row in rows if row.get("name") == name]

    def dispatch(self, rows, package, export, command="onClose"):
        node = self.kismet.node(package, export)
        event, = self.callbacks(rows, command)
        return self.kismet.matching(package, node["movie_instance"], event)[1]

    def test_01_vorpal_announcement_waits_for_key(self):
        vector = self.vectors["vorpal-announcement-waits-for-key"]
        node = self.kismet.node("Chapter1_W1_VoT_05_S", 71)
        method = node["method_or_command"]
        variant, = [value for kind, value in json.loads(node["arguments"]) if kind == "AS_String"]
        self.assertEqual({"method": method, "args": [variant]}, vector["expected"]["invoke"])
        rows = self.native(["open 1 weaponFound weaponFound 1 1", f"invoke 1 {method} {variant}",
                            "tick 14", "state 1", "key up 13", "tick 15", "state 1", "key up 42",
                            "tick 17", "key up 27", "tick 31", "state 1", "tick 32", "state 1"])
        states = [row for row in rows if "state" in row]
        self.assertEqual([row["listening"] for row in states], [False, True, False, False])
        self.assertEqual([row["capture"] for row in states], [True, True, True, False])
        self.assertEqual(self.callbacks(rows, "onClose")[0]["tick"], 17)
        self.assertEqual(self.callbacks(rows, "onClose")[0]["args"], [vector["expected"]["fscommand_argument"]])
        self.assertIs(self.callbacks(rows, "close")[0]["args"][0], True)
        self.assertEqual(self.callbacks(rows, "close")[0]["tick"], 32)
        self.assertEqual(self.dispatch(rows, "Chapter1_W1_VoT_05_S", 75),
                         [[vector["expected"]["next_open_export"], 0]])

    def test_02_vorpal_chalk_close_unlocks_in_order(self):
        expected = self.vectors["vorpal-chalk-close-unlocks-in-order"]["expected"]
        rows = self.native(["open 1 VorpalBlade board 1 1", "tick 14", "key up 13",
                            "tick 15", "key up 13", "tick 30"])
        outputs = self.dispatch(rows, "Chapter1_W1_VoT_05_S", 74)
        self.assertEqual([node for node, _ in outputs], expected["first_outputs"])
        # The ability actions are downstream of the GFx boundary.
        links = {647: (649, 0), 649: (650, 11), 650: (648, 14), 648: (None, 8)}
        next_op = outputs[-1][0]
        order, abilities = [], []
        while next_op is not None:
            order.append(next_op)
            next_op, ability = links[next_op]
            abilities.append(ability)
        self.assertEqual(order, expected["ability_actions_in_order"])
        self.assertEqual(abilities, expected["ability_ids"])
        self.assertEqual(self.callbacks(rows, "close")[0]["tick"], 30)

    def test_03_pepper_announcement_handoff(self):
        expected = self.vectors["pepper-announcement-handoff"]["expected"]
        package = "Chapter1_W1_VoT_06_S"
        invoke = self.kismet.node(package, 88)
        variant, = [value for kind, value in json.loads(invoke["arguments"]) if kind == "AS_String"]
        self.assertEqual(expected["invoke"]["args"], [variant])
        rows = self.native(["open 1 weaponFound parent 1 1", f"invoke 1 found {variant}",
                            "tick 15", "key up 13", "open 2 PepperGrinder child 1 1",
                            "tick 30", "state 2", "key up 13", "tick 45"])
        self.assertEqual(self.dispatch([r for r in rows if r.get("movie") == "parent"], package, 93),
                         [[expected["next_open_export"], 0]])
        child, = [r for r in self.callbacks(rows, "onClose") if r["movie"] == "child"]
        movie = self.kismet.node(package, expected["next_open_export"])["movie_instance"]
        self.assertEqual(len(self.kismet.matching(package, movie, child)[1]),
                         expected["chalkboard_kismet_close_subscribers"])
        state, = [r for r in rows if "state" in r]
        self.assertEqual((state["focused"], state["listening"]), (2, True))

    def test_04_advance_and_dismiss_multipage_chalkboard(self):
        vector = self.vectors["advance-and-dismiss-multipage-chalkboard"]
        for sequence in vector["inputs"]["registered_key_sequences"]:
            commands = ["open 1 ShrinkSense board 1 1", "tick 15"]
            for key in sequence:
                commands += [f"key up {key}", f"key down {key}", "state 1"]
            rows = self.native(commands + ["tick 30"])
            if len(sequence) == 2:
                self.assertEqual([r for r in rows if "page" in r][0]["page"], 2)
            self.assertEqual(self.dispatch(rows, "Chapter1_W1_JUNK_02_S", 314),
                             vector["expected"]["kismet_outputs"])

    def test_05_clockbomb_open_failure_shares_output(self):
        expected = self.vectors["clockbomb-open-failure-shares-output"]["expected"]
        node = self.kismet.node("Chapter1_W2_ASSEM_01_S", 94)
        for i, asset in enumerate(("ClockBombCombat", "Missing")):
            rows = self.native([f"open 1 {asset} board 1 1", "tick 15"])
            pin = "Success" if any(r.get("opened") for r in rows) else "Failed"
            self.assertEqual([target for target, _ in self.kismet.links(node, pin)], expected["after_open_outputs"][i])
            self.assertEqual(self.callbacks(rows, "onClose"), expected["close_outputs_by_case"][i])
        rows = self.native(["open 1 ClockBombCombat board 1 1", "tick 15", "key up 27"])
        self.assertEqual([target for target, _ in self.dispatch(rows, "Chapter1_W2_ASSEM_01_S", 95)],
                         expected["close_output_for_later_matching_command"])

    def test_06_weapon_upgrade_prompt_accept(self):
        vector = self.vectors["weapon-upgrade-prompt-accept"]
        rows = self.native(["open 1 HUD hud 0 0", "tick 1", f"invoke 1 {vector['expected']['invoke']}",
                            "key up 13", "key down 13", "tick 15", "key up 27",
                            "tick 16", "state 1"])
        self.assertEqual([r["args"] for r in self.callbacks(rows, "pauseGame")], [[True]])
        self.assertEqual([r["name"] for r in rows if r.get("channel") == "FSCommand"],
                         vector["expected"]["fscommands_at_prompt_accept"])
        self.assertTrue(rows[-1]["capture"])

    def test_07_weapon_upgrade_progression_close(self):
        expected = self.vectors["weapon-upgrade-progression-close"]["expected"]
        rows = self.native(self.weapon_script(1, 120, 100))
        callbacks = [r for r in rows if r.get("tick") == 158]
        self.assertEqual([(r["channel"], r["name"], r["args"]) for r in callbacks], [
            ("ExternalInterface", "pauseGame", [False]),
            ("FSCommand", "onWeaponTutorialClose", [""]),
            ("ExternalInterface", "finishFirstWeaponUpgrade", []),
        ])
        self.assertEqual(self.dispatch(rows, "Chapter1_W1_VoT_08_NPC", 416, "onWeaponTutorialClose"),
                         expected["kismet_outputs"])
        self.assertEqual((bool(rows[-1]["focused"]), rows[-1]["capture"]),
                         (expected["focus"], expected["capture"]))

    def test_08_chapter_playtest_survey(self):
        expected = self.vectors["chapter-playtest-survey"]["expected"]
        authored = [r for r in self.kismet.rows if r["movie_instance"].endswith(".survey_1")
                    and r["node_class"] == "GFxAction_OpenMovie"]
        self.assertEqual(len(authored), expected["authored_playtest_open_count"])
        self.assertFalse(any("SeqCond_IsPlayTest.False" in r["inputs"] for r in authored))
        rows = self.native(["open 1 survey survey 1 1", "state 1"])
        self.assertEqual(sum(r.get("opened", False) for r in rows), expected["survey_opens_from_these_nodes"])

    def test_09_native_alice_fscommand_does_not_advance_kismet(self):
        vector = self.vectors["native-alice-fscommand-does-not-advance-kismet"]
        rows = self.native(["open 1 VorpalBlade board 1 1", "tick 15", "key up 13"])
        event, = self.callbacks(rows, vector["inputs"]["command"])
        node = self.kismet.node("Chapter1_W1_VoT_05_S", 74)
        accepted, outputs = self.kismet.matching(node["package"], node["movie_instance"], event,
                                                receiver=vector["inputs"]["receiver"])
        self.assertEqual(accepted, vector["expected"]["return"])
        self.assertEqual(len(outputs), vector["expected"]["kismet_events_activated_by_receiver"])

    def test_10_hud_and_journal_focus(self):
        rows = self.native(["open 1 HUD hud 0 0", "open 2 inGameMenu menu 0 0", "tick 1",
                            "focus 2 1 1", "invoke 2 openMenu", "invoke 1 hideHUD", "state 2",
                            "tick 41", "key up 27", "tick 44",
                            "focus 2 0 0", "invoke 1 showHUD", "state 2"])
        self.assertEqual(self.callbacks(rows, "continueGame")[0]["tick"], 44)
        opening, closing = [r for r in rows if "state" in r]
        self.assertEqual((opening["focused"], opening["capture"], opening["hud"]), (2, True, False))
        self.assertEqual((closing["focused"], closing["capture"], closing["hud"]), (0, False, True))

    def semantic_trace(self, rows, callbacks):
        return [(r["tick"], r["channel"], r["name"], r["args"])
                for r in rows if r.get("name") in callbacks]

    @staticmethod
    def weapon_script(level, teeth, cost):
        return [f"weapon-fixture {level} {teeth} {cost}", "open 1 HUD hud 0 0", "tick 1",
                "invoke 1 weaponUpgrade", "key down 13", "key up 13",
                "tick 40", "key down 13", "key up 13", "tick 80", "key down 13", "key up 13",
                "tick 150", "key down 27", "key up 27", "tick 158", "state 1"]

    def test_weapon_menu_oracle_parity(self):
        names = {"setFocus", "pauseGame", "PlaySound", "upgradeWeapon", "setTeethNumber",
                 "onWeaponTutorialClose", "finishFirstWeaponUpgrade"}
        # The baseline 100-tooth cost comes from the lab fixture. The three
        # additional level/cost pairs use the cooked Vorpal table.
        scenarios = [(1, 120, 100), (2, 675, 675), (3, 799, 800), (4, 10000, 0)]
        for level, teeth, cost in scenarios:
            with self.subTest(level=level, teeth=teeth):
                spec = copy.deepcopy(self.fixture.purchase_spec)
                spec["movies"] = {name: str(self.fixture.movies[name].path.resolve())
                                  for name in spec["movies"]}
                spec["events"] = [ev for ev in spec["events"] if ev["op"] != "respond"]
                spec["responses"].update(
                    GetVorpalBladeLevel=level, getTeethNumber=teeth,
                    getWeaponUpgradeXp={"$cases": [{"args": [0, level + 1], "return": cost}],
                                        "$default": 0})
                with tempfile.TemporaryDirectory() as temp:
                    path = Path(temp) / "scenario.json"
                    path.write_text(json.dumps(spec), encoding="utf-8")
                    oracle = assets.replay(path).trace
                native = self.native(self.weapon_script(level, teeth, cost))
                self.assertEqual(self.semantic_trace(native, names), self.semantic_trace(oracle, names))
                self.assertEqual(self.callbacks(native, "upgradeWeapon"),
                                 [] if level == 4 or teeth < cost else [{
                                     "tick": 80, "movie": "hud", "channel": "ExternalInterface",
                                     "name": "upgradeWeapon", "args": [0, level + 1],
                                 }])
                self.assertFalse(native[-1]["paused"])

    def test_journal_oracle_parity(self):
        menu = self.fixture.player("inGameMenu", GetMapName="Chapter1_W1_P", IsPlayingBinkFile=False)
        menu.call_named("openMenu", menu.root, [])
        assets.advance(menu, 40)
        menu.key("up", 27)
        assets.advance(menu, 43)
        native = self.native(["open 1 inGameMenu menu 1 1", "invoke 1 openMenu", "state 1",
                              "tick 40", "key up 27", "tick 43", "state 1"])
        names = {"continueGame", "PlaySound"}
        self.assertEqual(self.semantic_trace(native, names), self.semantic_trace(menu.events, names))
        self.assertTrue(native[1]["paused"])
        self.assertFalse(native[-1]["paused"])

    def test_title_oracle_parity(self):
        for checkpoint in (False, True):
            with self.subTest(checkpoint=checkpoint):
                oracle = self.fixture.player("titlePlayerMenu", shouldShowAutoSaveWarning=False,
                                             shouldShowStartScreen=False, HaveLastCheckpointFile=checkpoint,
                                             getDifficulty=1, getGamma=.5, getInvertY=False)
                assets.advance(oracle, 1)
                oracle.call_named("showRoot", oracle.root, [])
                commands = [f"checkpoint-fixture {int(checkpoint)}",
                            "open 1 titlePlayerMenu title 1 1", "tick 1", "invoke 1 showRoot"]
                for tick in ((30,) if checkpoint else (30, 60, 90, 120)):
                    assets.advance(oracle, tick)
                    oracle.key("down", 13)
                    oracle.key("up", 13)
                    commands.extend([f"tick {tick}", "key down 13", "key up 13"])
                end = 38 if checkpoint else 126
                assets.advance(oracle, end)
                commands.append(f"tick {end}")
                if not checkpoint:
                    card = oracle.get(oracle.get(oracle.root, "page_0"), "card_2")
                    oracle.call_named("newGame", card, [])
                    assets.advance(oracle, 163)
                    commands.extend(["invoke 1 _root.page_0.card_2.newGame", "tick 163"])
                native = self.native(commands)
                names = {"PlaySound", "StartNewGame", "startNewGame", "continueGame"}
                self.assertEqual(self.semantic_trace(native, names), self.semantic_trace(oracle.events, names))

    def test_all_authored_edges_and_weapon_cards(self):
        names = ("Dodge", "ShrinkSense", "Vents", "VorpalBlade", "FloatCycle", "PepperGrinder",
                 "Snouts", "ClockBombCombat", "BlockUmbrella", "ClockBombBreakableWall",
                 "AimingSwitch", "Hysteria", "ClockBombPressurePad")
        for name in names:
            edge = "down" if name in ("ShrinkSense", "AimingSwitch") else "up"
            opposite = "up" if edge == "down" else "down"
            rows = self.native([f"open 1 {name} board 1 1", "tick 14", f"key {edge} 27",
                                "tick 15", f"key {opposite} 27", f"key {edge} 27", "tick 30"])
            self.assertEqual([r["tick"] for r in self.callbacks(rows, "onClose")], [15], name)
            self.assertEqual([r["tick"] for r in self.callbacks(rows, "close")], [30], name)
        for card in range(1, 5):
            rows = self.native(["open 1 weaponFound weapon 1 1", f"invoke 1 found {card}",
                                "tick 15", "state 1", "key up 13", "tick 30"])
            state, = [r for r in rows if "state" in r]
            self.assertEqual(state["page"], card)
            self.assertEqual([r["tick"] for r in self.callbacks(rows, "close")], [30])

    def test_teeth_digest_records_resolved_count(self):
        def digest(command):
            return self.native(["open 1 HUD hud 0 0", "tick 1", command, "state 1"])[-1]["digest"]
        self.assertEqual(digest("invoke 1 UpdateTeeth"), digest("invoke-int 1 UpdateTeeth 120"))
        self.assertNotEqual(digest("invoke 1 UpdateTeeth"), digest("invoke-int 1 UpdateTeeth 121"))

    def test_callback_parity(self):
        scenarios = [
            ("weaponFound", [(14, "up", 13), (15, "up", 42), (17, "up", 27)], "1"),
            ("VorpalBlade", [(14, "up", 13), (19, "up", 13)], None),
            ("Vents", [(15, "up", 13), (28, "up", 13), (47, "up", 13)], None),
        ]
        for asset, keys, variant in scenarios:
            with self.subTest(asset=asset):
                player = self.fixture.player(asset)
                commands = [f"open 1 {asset} movie 1 1"]
                if variant:
                    player.call_named("found", player.root, [variant])
                    commands.append(f"invoke 1 found {variant}")
                for tick, edge, key in keys:
                    assets.advance(player, tick)
                    player.key(edge, key)
                    commands += [f"tick {tick}", f"key {edge} {key}"]
                end = keys[-1][0] + 15
                assets.advance(player, end)
                presentation = {"GetPlatform", "PS3UseCircleToAccept", "getLanguage"}
                actual = [r for r in self.native(commands + [f"tick {end}"]) if "channel" in r]
                self.assertFalse(any(r["name"] in presentation for r in actual))
                expected = [dict(event, movie="movie") for event in player.events
                            if event["name"] not in presentation]
                self.assertEqual([json.dumps(r, sort_keys=True) for r in actual],
                                 [json.dumps(r, sort_keys=True) for r in expected])


if __name__ == "__main__":
    BINARY = Path(sys.argv.pop(1)).resolve()
    assets.PAYLOADS = Path(sys.argv.pop(1)).resolve()
    assets.EXCHANGE = Path(sys.argv.pop(1)).resolve()
    unittest.main(verbosity=2)
