"""Emit a controller route for the joined Flight trial, leaving the control unchanged."""
from pathlib import Path
import re
import sys


def trial(route):
    changes = {
        "check Office 30\nwait 7\n": "check Office 30\nuntil door 60\nwait 1.067\n",
        "run 8447 48500 3325 35 4": "until open_x 60\nenter 8447 48500 3325 35 60",
        "check Avenue 35 resumed\nwait 5": "check Avenue 60 resumed\nuntil open_x 60",
        "run 8445 48090 4253 45 4": "enter 8445 48090 4253 45 60",
    }
    for before, after in changes.items():
        if route.count(before) != 1:
            raise ValueError(before)
        route = route.replace(before, after)
    return route


def skipping_films(route):
    """The route of a player who skips the films: `#skip event film LIMIT` marks one, with the wait for its end."""
    route, films = re.subn(r"^#skip (event film .*)\n(?:wait .*\n)?", r"\1\nskip\n", route, flags=re.M)
    if not films:
        raise ValueError("no film to skip")
    return route


def patient(route):
    """Double the time limit of every step. With the console's delays the doors open later."""
    return re.sub(r"^((?:run|climb|jump|slide|enter|check|until) .*? )(\d+(?:\.\d+)?)( resumed| straight)?$",
                  lambda step: step[1] + format(2 * float(step[2]), "g") + (step[3] or ""), route, flags=re.M)


def skipping(route):
    """Skip the film of the Office, as a player does: the loader gets no time from it."""
    before = "run 5698 5690 12381 80 6\n"
    if route.count(before) != 1:
        raise ValueError(before)
    return route.replace(before, before + "event film 30\nskip\n")


if __name__ == "__main__":
    made = trial((Path(__file__).parent / "routes/flight.route").read_text(encoding="utf-8"))
    print(skipping(made) if "--skip-film" in sys.argv[1:] else made, end="")
