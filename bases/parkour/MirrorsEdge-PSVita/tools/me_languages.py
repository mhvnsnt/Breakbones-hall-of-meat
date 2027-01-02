#!/usr/bin/env python3
"""The languages that go on the card, for the player's converter.

me_languages.py choose <PC game> [--languages POL,RUS] [--settings TdEngine.ini]
    Prints the codes, the first one first. Without --languages: the language that the PC game runs in (Language= of
    the player's TdEngine.ini, else of BaseEngine.ini), and English when that says nothing we have.
me_languages.py card <PC game> <output> --languages POL,RUS [--fonts DIR] [--captions me_cook_captions] [--voices DIR]...
    Writes what a language needs beside its voices: languages.txt, its texts, the package of its letters from the
    expanded packages of --fonts, and audio.vst in each folder of voices, which holds <CODE>/audio.vap.

The game starts in the language of the console when it is on the card, else in the first one of the list. The PS Vita has
no Czech and no Hungarian in its settings: to play in one of them, ask for it alone (CZE), or first in the list. A list
that also has the language of the console starts in that one.
"""
import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

VOICES = ("INT", "FRA", "DEU", "ESN", "ITA", "POL", "RUS")
TEXTS_ONLY = ("CZE", "HUN", "POR")  # the PC has English voices for them
LETTERS = ("POL", "RUS", "CZE", "HUN")  # a package UI_Fonts_Final of their own
ALL = VOICES + TEXTS_ONLY


def read(path):
    data = path.read_bytes()
    return data.decode("utf-16" if data[:2] in (b"\xff\xfe", b"\xfe\xff") else "cp1252", "replace")


def folder(parent, name):
    """The spelling on the disk differs from one release to the next."""
    found = [p for p in parent.iterdir() if p.name.lower() == name.lower()] if parent.is_dir() else []
    return found[0] if found else None


def has_texts(game, code):
    return folder(game / "TdGame/Localization", code) is not None


def of_game(game, settings):
    for path in (settings, game / "Engine/Config/BaseEngine.ini"):
        if path is None or not path.is_file():
            continue
        # The last line wins, as in the game. The section is Engine.Engine.
        said = re.findall(r"(?im)^\s*Language\s*=\s*(\w+)", read(path))
        if said and said[-1].upper() in ALL and has_texts(game, said[-1]):
            return said[-1].upper()
    return "INT"


def choose(game, asked, settings=None):
    if not asked:
        return [of_game(game, settings)]
    out = []
    for code in re.split(r"[,\s]+", asked.strip().upper()):
        if code not in ALL:
            raise SystemExit(f"{code}: not a language of ours ({' '.join(ALL)})")
        if not has_texts(game, code):
            raise SystemExit(f"{code}: this PC game has no texts of it")
        if code not in out:
            out.append(code)
    return out


def with_voices(languages):
    """The banks of voices to cook: English also stands under the languages without voices."""
    out = [code for code in languages if code in VOICES]
    if any(code in TEXTS_ONLY for code in languages) and "INT" not in out:
        out.append("INT")
    return out


def card(game, output, languages, fonts, captions, voices):
    output.mkdir(parents=True, exist_ok=True)
    # The settings of the PC game: no chapter and no menu starts without them.
    for part, start in (("Engine", "base"), ("TdGame", "default")):
        source = folder(game / part, "Config")
        files = [f for f in source.iterdir() if f.name.lower().startswith(start) and f.suffix.lower() == ".ini"] if source else []
        if not files:
            raise SystemExit(f"no settings in {game / part / 'Config'}")
        (output / "game" / part / "Config").mkdir(parents=True, exist_ok=True)
        for f in files:
            shutil.copyfile(f, output / "game" / part / "Config" / f.name)
    # English texts stand under all others: the game reads them first.
    for code in dict.fromkeys(["INT", *languages]):
        for part in ("Engine", "TdGame"):
            source = folder(game / part / "Localization", code)
            if source:  # Portuguese has no texts of the engine
                shutil.copytree(source, output / "game" / part / "Localization" / code, dirs_exist_ok=True)
    for code in languages:
        if fonts and code in LETTERS:
            target = output / "menus" / code
            target.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(fonts / f"UI_Fonts_Final_{code}.upk", target / "UI_Fonts_Final.upk")
        for bank in voices if captions else ():
            spoken = bank / (code if (bank / code / "audio.vap").is_file() else "INT")
            made = output / (code + ".captions")
            subprocess.run([captions, spoken, game, code, made], check=True)
            (bank / code).mkdir(exist_ok=True)
            shutil.move(made / "audio.vst", bank / code / "audio.vst")
            made.rmdir()
    # Last: the program believes in a language when it is in the list.
    (output / "languages.txt").write_text("\n".join(languages) + "\n", encoding="ascii")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("what", choices=("choose", "voices", "letters", "card"))
    parser.add_argument("game", type=Path)
    parser.add_argument("output", type=Path, nargs="?")
    parser.add_argument("--languages", default="")
    parser.add_argument("--settings", type=Path)
    parser.add_argument("--fonts", type=Path)
    parser.add_argument("--captions")
    parser.add_argument("--voices", type=Path, action="append", default=[])
    args = parser.parse_args(argv)
    languages = choose(args.game, args.languages, args.settings)
    if args.what == "card":
        if not args.output:
            parser.error("card needs an output folder")
        card(args.game, args.output, languages, args.fonts, args.captions, args.voices)
    else:
        print(*{"choose": languages, "voices": with_voices(languages),
                "letters": [code for code in languages if code in LETTERS]}[args.what])
    return 0


if __name__ == "__main__":
    sys.exit(main())
