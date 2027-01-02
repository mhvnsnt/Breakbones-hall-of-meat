#!/usr/bin/env python3
"""The start of the program in the language of the console, on a card that this script makes, up to the main menu.

    me_language_check.py <me_menus_play> <PC game> <packages> <packages of the title> <fonts> <voices> <pictures.meup> <work folder>

<fonts> holds UI_Fonts_Final_<CODE>.upk expanded, <voices> v-<CODE>/<CODE>/audio.vap of me_cook_audio --sample. The
captions come from me_cook_captions beside the program. Needs the packages of the player: a private test.
"""
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import me_languages

VOICES = "INT FRA DEU ESN ITA POL RUS".split()
ALL = "INT FRA DEU ESN ITA POL RUS CZE HUN POR".split()
CONSOLE = {1: "INT", 18: "INT", 2: "FRA", 3: "ESN", 4: "DEU", 5: "ITA", 7: "POR", 17: "POR", 8: "RUS", 16: "POL"}


def make_card(card, languages, game, packages, fonts, voices, captions):
    if card.exists():
        shutil.rmtree(card)
    (card / "audio").mkdir(parents=True)
    (card / "plain").symlink_to(packages)
    for code in VOICES:
        shutil.copytree(voices / f"v-{code}" / code, card / "audio" / code)
    me_languages.card(game, card, languages, fonts, captions, [card / "audio"])
    for part in ("Engine", "TdGame"):
        (card / "game" / part / "Config").symlink_to(game / part / "Config")


def main(arguments):
    program, game, packages, title, fonts, voices, pictures, work = (Path(a) for a in arguments)
    card, results = work / "card", []

    def start(name, console, language, speaker, captions=None):
        save = work / "saves" / f"{name} {console}"
        shutil.rmtree(save, ignore_errors=True)
        save.mkdir(parents=True)
        try:
            done = subprocess.run([program, "start", card, save, f"{packages}:{title}", str(console), "150", "cross", "90", "memory"],
                                  capture_output=True, timeout=110, stdin=subprocess.DEVNULL,
                                  env=dict(os.environ, ME_PICTURES=str(pictures)))
        except subprocess.TimeoutExpired:
            return f"{name}\tconsole {console}\tBAD: hangs"
        rows = {line.split("\t")[0]: line.split("\t")[1:] for line in done.stdout.decode("utf-8", "replace").splitlines()}
        said = rows.get("voices", [""] * 5)
        menu = "TdMainMenu" in "".join(rows.get("90", []))
        letters = rows.get("memory", [""])[-2:] == ["without picture 0", "of another package 0"]
        good = (done.returncode == 0 and rows.get("language", [""])[0] == language and said[0] == speaker and
                (said[1] == "ready") == (speaker != "none") and (said[3] == (captions or language) or speaker == "none") and
                rows.get("missing") == [str(card / "audio" / language) if speaker == "none" else ""] and menu and letters)
        return "\t".join([name, f"console {console}", rows.get("language", ["?"])[0], "voices " + said[0], "captions " + said[3],
                          said[4], "good" if good else f"BAD: exit {done.returncode} menu {menu} letters {letters} "
                          + done.stderr.decode("utf-8", "replace")[-300:]])

    def cases(*rows):  # on the card as it is now
        with ThreadPoolExecutor(3) as pool:
            for line in pool.map(lambda row: start(*row), rows):
                results.append(line)
                print(line, flush=True)

    def make(languages):
        make_card(card, languages, game, packages, fonts, voices, program.parent / "me_cook_captions")

    make(ALL)
    cases(*(("all ten", console, CONSOLE.get(console, "INT"),
             CONSOLE.get(console, "INT") if CONSOLE.get(console, "INT") in VOICES else "INT") for console in [-1, *range(20), 99]))
    # Each fault is on another language, so one card has them all. The captions go with the folder: English ones then.
    for gone in ("audio/POL", "audio/FRA", "menus/RUS", "game/TdGame/Localization/DEU"):
        shutil.rmtree(card / gone)
    cases(("no voices of its own", 16, "POL", "INT", "INT"), ("no voices of its own", 2, "FRA", "INT", "INT"),
          ("no letters", 8, "INT", "INT"), ("no texts", 4, "INT", "INT"))
    (card / "languages.txt").write_text("")
    cases(("empty list", 5, "INT", "INT"))
    for first in ("CZE", "HUN"):
        make([first, "FRA"])
        cases((first + " first in the list", 1, first, "INT"), (first + " first in the list", 2, "FRA", "FRA"))
    shutil.rmtree(card / "audio")
    cases(("no voices at all", 2, "FRA", "none"))
    bad = sum(not line.endswith("good") for line in results)
    print("all good" if not bad else f"{bad} bad", len(results))
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
