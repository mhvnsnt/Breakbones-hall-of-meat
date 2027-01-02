#!/usr/bin/env python3
"""Compare the colours of two films of the console, place by place.

    python film_check.py measure RUN [--film FILE] [--out FILE]    RUN/film.json from RUN/film.mkv
    python film_check.py compare REFERENCE NEW                     two of these files, or their folders

RUN holds the frame record of the same play. The film and the record meet at the end of the loading screen, the
first frame of the game. A place is a cube of 10 m that the player crossed; only places in both films are compared.
Refused: a colour under 0.9 of the reference (median of the places), a quarter of the places under half of it, or
too few places in common. Exit code 1 is refused, 2 is an input error.
Needs ffmpeg and numpy.
"""
import argparse
import hashlib
import json
import statistics
import subprocess
import sys
from pathlib import Path

import frame_probe

WIDTH, HEIGHT, RATE = 96, 54, 4
COLOUR = .9        # of the reference: two films of one build give 0.98 to 1.02
GREY_PLACES = .25  # share of places that may have less than half of the colour
PLACES = 40        # in common, below this nothing is proved
LOOK = ("colour", "detail", "contrast")


def pictures(film):
    import numpy as np
    done = subprocess.run(["ffmpeg", "-v", "error", "-threads", "4", "-i", str(film), "-vf",
                           f"fps={RATE},scale={WIDTH}:{HEIGHT}:flags=area", "-an", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
                          capture_output=True)
    if done.returncode or not done.stdout:
        raise ValueError(f"{film}: no picture: {done.stderr.decode('utf-8', 'replace').strip()[-200:]}")
    return np.frombuffer(done.stdout, np.uint8).reshape(-1, HEIGHT, WIDTH, 3)


def loading(picture):
    """The loading screen: a white page with a red word."""
    return (picture.min(axis=2) > 235).mean() > .9


def look(picture):
    import numpy as np
    p = picture.astype(float)
    high, low, grey = p.max(axis=2), p.min(axis=2), p.mean(axis=2)
    detail = np.abs(np.diff(grey, axis=1)).mean() + np.abs(np.diff(grey, axis=0)).mean()
    return (high - low).mean(), detail, np.percentile(grey, 95) - np.percentile(grey, 5)


def places(film, rows):
    """{"x,y,z": [colour, detail, contrast]} of the cubes that the player crossed."""
    white = [loading(p) for p in film]
    if True not in white:
        raise ValueError("no loading screen in the film: it cannot be put beside the record")
    at = white.index(True)
    while at < len(white) and white[at]:
        at += 1
    out, row, start = {}, 0, rows[0]["start"]
    for i in range(at, len(film)):
        us = start + (i - at) * 1e6 / RATE
        while row + 1 < len(rows) and rows[row + 1]["start"] <= us:
            row += 1
        if us > rows[-1]["start"]:
            break
        if not white[i]:
            out.setdefault(",".join(str(int(rows[row][c] // 1000)) for c in "xyz"), []).append(look(film[i]))
    return {k: [round(float(statistics.median(v)), 3) for v in zip(*seen)] for k, seen in out.items()}


def measure(run, film=None, out=None):
    run = Path(run)
    rows = [r for c in frame_probe.read(run / "frames.bin") for r in c["rows"]]
    record = hashlib.sha256((run / "frames.bin").read_bytes()).hexdigest()
    result = dict(version=1, rate=RATE, record=record, places=places(pictures(film or run / "film.mkv"), rows))
    (Path(out) if out else run / "film.json").write_text(json.dumps(result), encoding="utf-8")
    return result


def load(path, record=None):
    """The places of a film.json. `record`: the frames.bin that it must belong to."""
    path = Path(path)
    data = json.loads((path / "film.json" if path.is_dir() else path).read_text(encoding="utf-8"))
    if record and data["record"] != hashlib.sha256(Path(record).read_bytes()).hexdigest():
        raise ValueError(f"{path.name} belongs to another run")
    return data["places"]


def compare(old, new):
    """Problems, and one line of report."""
    both = sorted(old.keys() & new.keys())
    if len(both) < PLACES:
        return [f"film: only {len(both)} places in common with the reference, {PLACES} needed"], ""
    ratio = [[b / max(a, 1) for a, b in zip(old[k], new[k])] for k in both]
    middle = [statistics.median(r[i] for r in ratio) for i in range(3)]
    grey = sum(r[0] < .5 for r in ratio) / len(ratio)
    red = []
    if middle[0] < COLOUR:
        red.append(f"film: colour {middle[0]:.2f} of the reference, limit {COLOUR}")
    if grey > GREY_PLACES:
        red.append(f"film: {grey:.0%} of the places have less than half of their colour, limit {GREY_PLACES:.0%}")
    return red, f"film: {len(both)} places, " + ", ".join(f"{n} {m:.2f}" for n, m in zip(LOOK, middle)) + \
        f" of the reference, {grey:.0%} of the places under half of the colour"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    mode = parser.add_subparsers(dest="mode", required=True)
    p = mode.add_parser("measure")
    p.add_argument("run", type=Path)
    p.add_argument("--film", type=Path)
    p.add_argument("--out", type=Path)
    p = mode.add_parser("compare")
    p.add_argument("reference", type=Path)
    p.add_argument("new", type=Path)
    a = parser.parse_args(argv)
    try:
        if a.mode == "measure":
            print(f"{len(measure(a.run, a.film, a.out)['places'])} places")
            return 0
        red, line = compare(load(a.reference), load(a.new))
    except (OSError, ValueError, KeyError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    print(line)
    for r in red:
        print("REFUSED", r)
    return 1 if red else 0


if __name__ == "__main__":
    sys.exit(main())
