#!/usr/bin/env python3
"""Where a story goes on, from our own menus to those of the PC and back, on saves that this script makes itself.

    me_save_check.py <me_menus_play> <stage> <packages> <packages of the title> <work folder>

Our own menus know only profile.sav: ME_SAVE stands for what they have written there. The menus of the PC keep the place
in settings.sav and write it into profile.sav too. Needs the packages of the player: a private test.
"""
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

MENU = ["120", "cross", "120", "cross", "90"]
OPTIONS = "?LoadCheckpoint={}?AllowCPSaving=TRUE?AllowLevelAchievements=TRUE"


class Player:
    def __init__(self, tool, name):
        self.program, self.stage, self.packages, self.title, work = tool
        self.save = Path(work) / name
        if self.save.exists():
            shutil.rmtree(self.save)
        self.save.mkdir(parents=True)

    def run(self, words, own_menus=None):
        surroundings = dict(os.environ, **({"ME_SAVE": own_menus} if own_menus else {}))
        done = subprocess.run([self.program, *words], capture_output=True, text=True, timeout=110, env=surroundings,
                              stdin=subprocess.DEVNULL)
        (self.save / "last.txt").write_text(done.stdout + done.stderr, encoding="utf-8")
        return [line.split("\t") for line in done.stdout.splitlines()]

    def menu(self, *steps, own_menus=None):
        """What the main menu starts, and what has the focus when it opens."""
        lines = self.run(["title", self.packages, str(self.save), self.packages + ":" + self.title, *MENU, *steps], own_menus)
        focus = [line[2] for line in lines if line[0] == MENU[-1]][:1]
        order = [line[2:4] for line in lines if line[0] == "order"]
        left = [line[1:3] for line in lines if line[0] == "save"]
        return focus[0] if focus else "", order[0] if order else None, left[-1] if left else None

    def go_on(self, **how):
        return self.menu("to:LoadGameButton", "cross", "60", **how)[1]

    def play(self, *steps):
        lines = self.run(["story", self.stage, str(self.save), self.stage + "/sp01_z0", self.packages,
                          OPTIONS.format("Edge_Start"), *steps, "save"])
        return [line[1:3] for line in lines if line[0] == "save"][-1:]


def old_to_new(p):
    return p.go_on(own_menus="SP01a:Cops"), ["SP01a", "Cops"]


def old_chapter_only(p):
    return p.go_on(own_menus="SP01b:"), ["SP01b", "Start"]


def never_played(p):
    return p.menu("save")[::2], ("NewGameButton", ["SP00", ""])


def new_to_old(p):
    written = p.play("10", "playable", "30")
    return written + [p.go_on()], [["SP01a", "After_Intro"]] * 2


def old_plays_on(p):
    p.play("10", "playable", "30")
    return p.go_on(own_menus="SP01a:Rooftop_Action"), ["SP01a", "Rooftop_Action"]


def new_game(p):
    p.go_on(own_menus="SP01b:Office")
    started = p.menu("to:NewGameButton", "cross", "60", "cross", "60", "cross", "60")[1:]
    return started + (p.menu()[0],) + tuple(p.play("10")), (["SP00", ""], ["SP00", ""], "NewGameButton", ["SP01a", "Edge_Start"])


def later_place(p):
    """A later checkpoint, then two programs that go on there and play: the same place, and not one byte of the files changed."""
    p.play("10", "playable", "30")
    written = p.play("10", "playable", "30", "reach:Before_Balance_Walk", "30", "save", "reach:SWAT_Response", "60")
    files = {f.name: f.read_bytes() for f in p.save.glob("*.sav*")}
    places = []
    for _ in range(2):
        lines = p.run(["whole", p.packages, str(p.save), p.stage, p.packages + ":" + p.title, "150", "cross", "90", "cross", "60", "60", "save"])
        places += [line[2:4] for line in lines if line[0] == "order"] + [line[1:3] for line in lines if line[0] == "save"][-1:]
    same = files == {f.name: f.read_bytes() for f in p.save.glob("*.sav*")}
    return written + places + [bool(files) and same], [["SP01a", "SWAT_Response"]] * 5 + [True]


def main(arguments):
    if len(arguments) != 5:
        print(__doc__)
        return 2
    cases = [old_to_new, old_chapter_only, never_played, new_to_old, old_plays_on, new_game, later_place]
    bad = 0
    with ThreadPoolExecutor(3) as pool:
        for case, (got, wanted) in zip(cases, pool.map(lambda c: c(Player(arguments, c.__name__)), cases)):
            bad += got != wanted
            print(case.__name__, "good" if got == wanted else f"BAD  {got} and not {wanted}", flush=True)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
