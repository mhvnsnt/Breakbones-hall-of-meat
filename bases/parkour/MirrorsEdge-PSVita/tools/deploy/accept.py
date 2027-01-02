#!/usr/bin/env python3
"""Accept a release from its runs on the console, or refuse it.

    python accept.py CONFIG RUNS --collect ROUTE   once the game has left the screen: fetch its run into RUNS/ROUTE
    python accept.py CONFIG RUNS --read-card       ask the console what it holds, into RUNS/card.json
    python accept.py CONFIG RUNS                   compare with the last accepted release
    python accept.py CONFIG RUNS --first WHY       accept without a reference, once, and keep the reason

A release passes its host gates before it is installed (release.py). Speed, memory, missing actors, scenery and
colours can only be measured on the console, so this is the last gate.

RUNS holds one folder per run, <route> or <route>~<n> for more passes: boot.log, flight.tsv, frames.bin, and
film.mkv or the film.json that tools/film_check.py makes of it. A route named in `log_only` of the configuration
may be a single <route>.log. It refuses

* a run of another build: each log must hold the id of the receipt of this release, and no trial mark;
* a card that is not the one of the receipt, and a route file that the release does not hold;
* a route of the reference that was not played, a run that did not finish, a place that was not reached;
* any red line of tools/perf_check.py, tools/scene_materials_check.py and tools/film_check.py;
* a seek of RUNS/expected.tsv that no run did, and a seek in a run where nobody pressed the skip button;
* any red line of tools/device_check.py: a white screen, a voice or a material that the list in games/ expects and
  the console did not give, and an event of that list that no run of its chapter met.

What could not be judged is printed as GREY. An accepted release goes to <accepted>/<receipt id> with its runs,
without the films, and becomes the reference of the next one. A pull request into main names this id.
"""
import argparse
import csv
import hashlib
import json
import re
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import device_check  # noqa: E402
import film_check  # noqa: E402
import install  # noqa: E402
import perf_check  # noqa: E402
import scene_materials_check  # noqa: E402
from release import EBOOT, MANIFEST, Refused, app_payload, identity, parse_manifest  # noqa: E402

KEEP = ("boot.log", "flight.tsv", "frames.bin", "film.json")
SKIP_FRAMES = 90  # a skip moves its film within this time
CLOSED = 360  # seconds for a program to write the last file of its run, once it has left the screen
DEVICE_CELLS = Path(__file__).resolve().parents[2] / "games/mirrors-edge.device.tsv"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def log_of(path):
    return path / "boot.log" if path.is_dir() else path


def release_routes(config, receipt):
    """{hash: name} of the route files of this release: those it ships, and those of its source tree."""
    out = {}
    manifest = Path(config["out"]).expanduser() / MANIFEST
    if manifest.is_file():
        text = manifest.read_bytes()
        if sha(text) != receipt["manifest_sha256"]:
            raise Refused("the manifest is not the one of the receipt")
        out.update({h: name for name, h in parse_manifest(text.decode()).items() if name.endswith(".route")})
    for path in (Path(config["work"]).expanduser() / "src/tools/routes").glob("*.route"):
        out.setdefault(sha(path.read_bytes().replace(b"\r\n", b"\n")), path.name)
    return out


def check_build(path, receipt, routes):
    """The log belongs to this release and played one of its routes. Returns the name of the route file."""
    data = log_of(path).read_bytes()
    if b"ME_TRIAL_ONLY_V1" in data:
        raise Refused(f"{path.name} contains a trial run")
    ids = set(re.findall(rb"build receipt: (\S+)", data))
    if ids != {receipt["id"].encode()}:
        raise Refused(f"{path.name} is not a log of release {receipt['id']}: {sorted(ids) or 'no receipt'}")
    if path.is_file():
        return None
    played = re.findall(rb"route file: sha256=([0-9a-f]{64})", data)
    if not played:
        raise Refused(f"{path.name} does not say which route file it played")
    names = {routes.get(h.decode()) for h in played}
    if None in names:
        raise Refused(f"{path.name} played a route file that is not in the release")
    return ", ".join(sorted(names))


def events(path):
    """[(frame, event, object)] of the device lines of a log."""
    text = log_of(path).read_text(encoding="utf-8", errors="replace")
    return [(int(f), ev, thing) for f, ev, thing in re.findall(r"^device f=(\d+) ev=(\S+) id=(\S+)", text, re.M)]


def check_seeks(paths, expected):
    """Problems, and the lines of the report. A run where nobody pressed the button is a watching run."""
    runs, red, lines = {p.name: events(p) for p in paths}, [], []
    seen = {}  # film: the runs that skipped it
    for name, rows in runs.items():
        presses = [f for f, ev, _ in rows if ev == "skip_input"]
        for frame, ev, film in rows:
            if ev != "matinee_seek":
                continue
            if any(0 <= frame - f <= SKIP_FRAMES for f in presses):
                seen.setdefault(film, []).append(name)
            else:
                red.append(f"{name}: {film} was moved forward at frame {frame} and nobody pressed the skip button")
    if not expected.is_file():
        return red, ["GREY no expected.tsv: the films that a run must skip or watch are not judged"]
    text = [line for line in expected.read_text(encoding="utf-8").splitlines() if not line.startswith("#")]
    for row in csv.DictReader(text, delimiter="\t"):
        if row["side"] != "console" or row["kind"] != "seek":
            continue
        film = row["trigger"]
        if row["branch"] == "watch":
            found = [n for n, rows in runs.items() if not any(ev == "skip_input" for _, ev, _ in rows)
                     and any(ev == "matinee_completed" and thing == film for _, ev, thing in rows)]
        else:
            found = seen.get(film, [])
        if found:
            lines.append(f"ok {row['id']}: {', '.join(found)}")
        else:
            red.append(f"{row['id']}: no console run did it")
    return red, lines


def check_device(paths, cells):
    """What the screen showed and what was heard around the events of all runs."""
    runs, red, lines = {}, [], []
    for path in paths:
        if path.is_file():
            continue  # a log alone is grey already
        if "device record: off" in log_of(path).read_text(encoding="utf-8", errors="replace"):
            lines.append(f"GREY {path.name}: the record of the screen was off")
            continue
        try:
            runs[path.name] = device_check.read(path)
        except (OSError, ValueError) as e:
            red.append(str(e))
    try:
        r, more = device_check.check(device_check.cells_of(cells), runs, "console")
    except (OSError, ValueError) as e:
        return red + [str(e)], lines
    return red + r, lines + more


def check_pictures(path, reference):
    """Scenery counts and film of one run folder. `reference`: the film.json of the last accepted release."""
    if path.is_file():
        return [], [f"GREY {path.stem}: a log alone, its places, scenery and film are not judged"]
    text = log_of(path).read_text(encoding="utf-8", errors="replace")
    red = [f"{path.name}: {fault}" for fault in scene_materials_check.check(text)[1][:5]]
    film = path / "film.json"
    try:
        if (path / "film.mkv").is_file():
            film_check.measure(path)
        if not film.is_file():
            return red + [f"{path.name}: no film"], []
        new = film_check.load(film, path / "frames.bin")
        if reference is None:
            return red, [f"GREY {path.name}: film of {len(new)} places, no reference to compare its colours with"]
        r, line = film_check.compare(film_check.load(reference), new)
    except (OSError, ValueError, KeyError) as e:
        return red + [f"{path.name}: film: {e}"], []
    return red + [f"{path.name}: {x}" for x in r], [f"{path.name}: {line}"] if line else []


def collect(config, runs, name, connect=None, clock=time.time, sleep=time.sleep):
    """The files of the last launch, into runs/name. Called once the game has left the screen: a question while it
    plays costs it frames, and a read while it closes can freeze the console."""
    target = runs / name
    if target.exists():
        raise Refused(f"{target} is there already")
    connect = connect or (lambda: install.Console(config))
    out = Path(config["out"]).expanduser()
    staged = [p.relative_to(out).as_posix() for p in out.rglob("*") if p.name == EBOOT or p.suffix.lower() == ".vpk"]
    if install.signs_end(app_payload(config, out, staged)[EBOOT]):
        install.wait_done(connect, clock() + CLOSED, clock, sleep)
    else:
        print(f"this program does not say when it has closed: reading in {install.CLOSING} s", flush=True)
        sleep(install.CLOSING)
    console = connect()
    log = install.launch_log(console)
    log = log[max(0, log.rfind(b"MEDGE0001 boot")):]
    probe = re.search(rb"frame probe: ux0:data/MirrorsEdge/(frames/[0-9-]+\.bin)\r?\n", log)
    table = console.get("flight.tsv")
    frames = console.get(probe[1].decode()) if probe else None
    missing = [what for what, data in (("boot.log", log), ("flight.tsv", table), ("frames.bin", frames)) if not data]
    if missing:
        raise Refused("the console has no " + ", ".join(missing) + " of this run")
    target.mkdir(parents=True)
    for what, data in (("boot.log", log), ("flight.tsv", table), ("frames.bin", frames)):
        (target / what).write_bytes(data)
    console.delete(install.DONE)  # the next collect must not take it for its own
    print(f"collected {target}")


def read_card(config, runs):
    """Sizes of all data and the hash of every app file, against the receipt."""
    receipt = json.loads((Path(config["work"]).expanduser() / "receipt.json").read_text(encoding="utf-8"))
    install.verify(install.Console(config), config)
    (runs / "card.json").write_text(json.dumps(dict(receipt=receipt["id"], manifest_sha256=receipt["manifest_sha256"])),
                                    encoding="utf-8")


def check_card(runs, receipt):
    path = runs / "card.json"
    if not path.is_file():
        raise Refused("no card.json: run --read-card with the console that played")
    card = json.loads(path.read_text(encoding="utf-8"))
    if (card.get("receipt"), card.get("manifest_sha256")) != (receipt["id"], receipt["manifest_sha256"]):
        raise Refused(f"the card holds {card.get('receipt')}, not {receipt['id']}")


def accept(config, runs, first=None):
    receipt = json.loads((Path(config["work"]).expanduser() / "receipt.json").read_text(encoding="utf-8"))
    if receipt["id"] != identity(receipt):
        raise Refused("the receipt was edited")
    store = Path(config["accepted"]).expanduser()
    pointer = store / "current"
    found = perf_check.entries(runs)
    if not found:
        raise Refused("no run")
    alone = sorted({route for route, path in found if path.is_file()} - set(config.get("log_only", ())))
    if alone:
        raise Refused(f"{', '.join(alone)}: a run is a folder with {', '.join(KEEP[:3])} and its film")
    routes = release_routes(config, receipt)
    played = {path.name: check_build(path, receipt, routes) for _, path in found}
    check_card(runs, receipt)
    old = None
    if pointer.is_file():
        if first:
            raise Refused("there is a reference already: " + pointer.read_text())
        old = store / pointer.read_text().strip()
    elif not first:
        raise Refused("no accepted release to compare with; use --first REASON once")
    try:
        new = perf_check.routes(runs)
        signed = perf_check.signatures(runs)
    except ValueError as e:
        raise Refused(str(e)) from e
    result = dict(receipt=receipt["id"], commit=receipt["commit"], routes=new, route_files=played)
    if old:
        result["reference"] = old.name
        red, lines = perf_check.check(perf_check.routes(old / "logs"), new, signed)
    else:
        result["first"] = first
        red, lines = [f"{route}: {bad}" for route, run in new.items() for bad in run["bad"]], perf_check.known(new)
        for route, run in new.items():
            r, more = perf_check.compare_windows(route, None, run["windows"], {})
            red, lines = red + r, lines + more
    for route, path in found:
        films = sorted((old / "logs").glob(route + "*/film.json")) if old else []
        r, more = check_pictures(path, films[0] if films else None)
        red, lines = red + r, lines + more
    r, more = check_seeks([path for _, path in found], runs / "expected.tsv")
    red, lines = red + r, lines + more
    r, more = check_device([path for _, path in found], config.get("device_cells", DEVICE_CELLS))
    red, lines = red + r, lines + more
    print("\n".join(lines))
    if red:
        raise Refused("; ".join(red))
    result["grey"] = [line[5:] for line in lines if line.startswith("GREY ")]
    target = store / receipt["id"]
    shutil.rmtree(target, ignore_errors=True)
    for _, path in found:
        if path.is_dir():
            (target / "logs" / path.name).mkdir(parents=True)
            for name in KEEP:
                shutil.copy2(path / name, target / "logs" / path.name)
        else:
            (target / "logs").mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, target / "logs")
    (target / "accept.json").write_text(json.dumps(result, indent=1), encoding="utf-8")
    pointer.write_text(receipt["id"], encoding="utf-8")
    print(f"accepted {receipt['id']} commit {receipt['commit'][:12]}, {len(new)} routes, {len(result['grey'])} grey")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("config", type=Path)
    parser.add_argument("runs", type=Path)
    parser.add_argument("--collect", metavar="ROUTE")
    parser.add_argument("--read-card", action="store_true")
    parser.add_argument("--first", metavar="WHY")
    a = parser.parse_args()
    config = json.loads(a.config.read_text(encoding="utf-8"))
    try:
        if a.collect:
            collect(config, a.runs, a.collect)
        elif a.read_card:
            read_card(config, a.runs)
        else:
            accept(config, a.runs, a.first)
    except Refused as e:
        print("not accepted:", e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
