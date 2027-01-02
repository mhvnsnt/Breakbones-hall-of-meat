"""Chapter 1 source selection and static preview states."""

import math
import re

from .swf import IDENTITY


LANGUAGES = ("INT", "DEU", "FRA", "ESN", "ITA")
FONT_LIBRARY = "AliceFonts.gfxfontlib"
GAME_UI = "AliceGame.AliceGameUI"
MOVIES = {
    "HUD": GAME_UI + ".HUD.HUD",
    "inGameMenu": GAME_UI + ".inGameMenu.inGameMenu",
    "weapons": GAME_UI + ".weapons.weapons",
    "uiShare": GAME_UI + ".uiShare.uiShare",
    "title": "AliceEntry.AliceGameUI.titlePlayerMenu.titlePlayerMenu",
}
CHALKBOARDS = {
    "Dodge": "W1_JUNK_01_S",
    "ShrinkSense": "W1_JUNK_02_S",
    "Vents": "W1_MHGATE_01_S",
    "VorpalBlade": "W1_VoT_05_S",
    "FloatCycle": "W1_VoT_06_S",
    "PepperGrinder": "W1_VoT_06_S",
    "Snouts": "W1_VoT_06a_S",
    "ClockBombCombat": "W2_ASSEM_01_S",
    "BlockUmbrella": "W2_HUB_01_S",
    "ClockBombBreakableWall": "W2_RR_01_S",
    "AimingSwitch": "W2_RR_02_S",
    "Hysteria": "W2_RR_02_S",
    "ClockBombPressurePad": "W2_RR_03_S",
}
for chalk, suffix in CHALKBOARDS.items():
    MOVIES[chalk] = f"Chapter1_{suffix}.AliceGameUI.intros.{chalk}"
for language in LANGUAGES:
    group = "weaponFound" if language == "INT" else f"weaponFound_{language}"
    MOVIES[f"weaponFound_{language}"] = f"Chapter1_W1_VoT_05_S_LOC_{language}.{group}.weaponFound"

LOCALIZATION = re.compile(r"FlashUI_[\w]+", re.IGNORECASE | re.ASCII)


def placed(character, depth, x, y, name):
    return {"id": character, "depth": depth, "matrix": (*IDENTITY[:4], x, y), "name": name}


def states(name, movie, localization):
    symbols = movie["symbols"]
    root = symbols[0]
    if name == "HUD":
        return {"combat": {"frame": 2, "hide": ["weapons", "main/lockPoint_mc"],
                           "reveal": ["main/healthy_bar", "main/weapen_mc", "main/teeth"],
                           "copy": [{"path": "main/healthy_bar", "export": "rose_last",
                                     "name": f"rose_{i}", "x": i * 620, "y": 0}
                                    for i in range(4)],
                           "frames": {f"main/healthy_bar/rose_{i}": 9 for i in range(4)},
                           "text": {"main/teeth/teeth_txt": {"literal": "0", "face": "$SmallFont"}}}}
    if name == "inGameMenu":
        reveal = ["ingamemenu/" + part for part in ("clock_bg", "circle", "pages", "menu_hand")]
        copy = []
        text = {}
        for i, label in enumerate(("Weapons", "Memories", "Configuration", "Restart", "MainMenu")):
            angle = math.radians(i * 16 - 20)
            c, s = math.cos(angle), math.sin(angle)
            node = f"ingamemenu/menu_{i}"
            copy.append({"path": "ingamemenu", "export": "menu_txt", "name": f"menu_{i}",
                         "matrix": [c, s, -s, c, 0, 0]})
            reveal.append(f"{node}/txt")
            text[f"{node}/txt/txt"] = {"key": f"FlashUI_{label}", "face": "$NormalFont",
                                               "width": 3900}
        return {"pause": {"frame": 2, "reveal": reveal, "hide": ["pages_1"],
                          "frames": {"ingamemenu": 15}, "copy": copy, "text": text}}
    if name.startswith("weaponFound_"):
        display = root["frames"][0]
        cards = sorted((key, target) for key, target in movie["exports"].items()
                       if re.match(r"weapon_[1-4]_", key))
        if len(cards) != 4:
            raise ValueError(f"{name}: expected four weapon cards")
        return {key.split("_")[1]: {"frame": 1,
                                    "display": [placed(target, 1, 8000, 1200, "card"), display[-1]],
                                    "frames": {"ui": "console"}}
                for key, target in cards}
    if name in CHALKBOARDS:
        pages = {}
        for export, target in movie["exports"].items():
            match = re.fullmatch(r"(.+)-(\d+)", export)
            if not match:
                continue
            prefix, n = match.groups()
            key = f"flashui_chalkboard_{prefix}_{n}".lower()
            if key not in localization:
                raise ValueError(f"{name}: missing localized chalkboard key {key}")
            display = root["frames"][0]
            text = next(p for p in display if p.get("name") == "txt")
            symbol = symbols[text["id"]]
            symbol.setdefault("localization_by_state", {})["page" + n] = localization[key]
            display = display + [placed(target, text["depth"] - 1, 4880, 1880, "page_art")]
            pages["page" + n] = {
                "frame": 1,
                "display": sorted(display, key=lambda p: p["depth"]),
                "frames": {"chalk_ui": "console_2" if n == str(max(
                    int(k.rsplit("-", 1)[-1]) for k in movie["exports"]
                    if re.fullmatch(r".+-\d+", k))) else "console_1"},
                "text": {"txt": {"key": localization[key], "face": "$ContentFont",
                                 "height": 560, "color": [255, 255, 255, 255]}},
            }
        if not pages:
            raise ValueError(f"{name}: no chalkboard page exports")
        return pages
    if name == "title":
        menu = {"frame": 2, "hide": ["titleScreen", "autoSaveWarning", "profile", "page_0"],
                "frames": {"playerMenu": 22}, "copy": [], "text": {}}
        for i, key in enumerate(("FlashUI_ContinueGame", "FlashUI_NewGame")):
            node = f"menu_btn_{i}"
            menu["copy"].append({"path": "playerMenu", "export": "playerMenu_btn",
                                 "name": node, "x": 15200, "y": 3200 + 1000 * i})
            menu["text"][f"playerMenu/{node}/txt"] = {"key": key, "width": 4500}
        return {"start": {"frame": 2,
                          "hide": ["autoSaveWarning", "profile", "playerMenu", "page_0"],
                          "frames": {"titleScreen": 150}},
                "menu": menu,
                "new-game": {"frame": 2, "hide": ["titleScreen", "autoSaveWarning",
                                                   "profile", "playerMenu"],
                             "frames": {"page_0": 18}}}
    return {}


def trim_title(movie):
    """Keep title start, profile, and player menu through its normal selector."""
    symbols = movie["symbols"]
    root = symbols[0]
    keep = {"titleScreen", "autoSaveWarning", "profile", "playerMenu", "page_0"}
    for i, frame in enumerate(root["frames"]):
        root["frames"][i] = [p for p in frame if p.get("name") in keep]
    player = next(p["id"] for p in root["frames"][-1] if p["name"] == "playerMenu")
    customize = {"cust_btn_0", "cust_btn_1", "weapon_tip", "dress_tip", "hint_cust", "player_info"}
    for i, frame in enumerate(symbols[player]["frames"]):
        symbols[player]["frames"][i] = [p for p in frame if p.get("name") not in customize
                                        and not p.get("name", "").startswith("slider_")]
    reached = set()

    def visit(character):
        if character in reached or character not in symbols:
            return
        reached.add(character)
        item = symbols[character]
        if item["type"] == "timeline":
            for frame in item["frames"]:
                for placement in frame:
                    visit(placement["id"])
        elif item["type"] == "shape":
            for fill in item["fills"] + [line.get("fill", {}) for line in item["lines"]]:
                if "image" in fill:
                    visit(fill["image"])
        elif item["type"] == "text" and "font" in item:
            visit(item["font"])
        elif item["type"] == "static_text":
            for run in item["runs"]:
                visit(run["font"])
        elif item["type"] == "button":
            for record in item["states"]:
                visit(record["id"])

    visit(0)
    # Profile/menu popups can be attached by their exported name.
    for name in ("playerMenu_btn", "popup", "hint", "btn_confirm", "btn_press_start"):
        if name in movie["exports"]:
            visit(movie["exports"][name])
    movie["symbols"] = {k: v for k, v in symbols.items() if k in reached}
    movie["exports"] = {k: v for k, v in movie["exports"].items() if v in reached}
    movie["scale9"] = {k: v for k, v in movie["scale9"].items() if k in reached}
    movie["text_bindings"] = [b for b in movie["text_bindings"]
                              if b.get("timeline", b.get("button")) in reached]
    movie["listeners"] = [l for l in movie["listeners"]
                          if l.get("timeline", l.get("button")) in reached]
