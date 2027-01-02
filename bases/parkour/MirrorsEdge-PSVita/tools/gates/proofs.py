"""Every check is shown red again: the gates are run on kept samples that hold a known fault.

A fixture is a folder with a fixture.json, in tests/fixtures (made-up samples) or in a private folder (what an old
broken build left, which names the game):

    {"kind": "reader switch",              what it can prove, see below
     "note": "one line",
     "run": ["{python}", "{root}/tools/gate.py", ...],   {here} is a copy of the folder, {data} the private data
     "git": ["src"],                       folders of the copy that become a git tree with one commit
      "fill": ["config.json"],              files of the copy in which {here} is replaced too
     "clean": true,                        the sample as it is exits 0
     "red": ["scene-turns"],               or the sample as it is is red, with these reason codes and no other
     "says": ["regular expression"],       lines that a program without reason codes prints
     "switches": {"dropped case": {"remove": ["path"], "replace": {"path": [["old", "new"]]}, "append": {"path": "text"}, "copy": {"path": "other path"},
                                   "red": ["case-absent"], "says": []}}}

Kinds, from strong to weak:
  cause switch    the fault is put back in the engine, and the check goes red
  saved failure   the output of an old build that had the fault
  reader switch   the output is edited: this proves the comparer only, not that the fault reaches the output
A reason code without the first two is "unproved": printed grey, never green.
"""
import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from gates.verdict import Verdict

ROOT = Path(__file__).resolve().parents[2]
KINDS = ("cause switch", "saved failure", "reader switch")
RED = re.compile(r"^RED\s+([a-z][a-z0-9-]*) \d+$", re.M)


def codes(game, folder=ROOT / "tools/gates"):
    """Every reason code that the gates can print, read from their source."""
    found = set()
    for path in sorted(Path(folder).glob("*.py")):
        if path.name == "proofs.py":
            continue
        text = path.read_text(encoding="utf-8")
        found |= set(re.findall(r'\.red\(\s*"([a-z]+(?:-[a-z]+)+|scope)"', text))
        found |= set(re.findall(r'"((?:scene|skip|watch|case)-[a-z]+(?:-[a-z]+)*)"', text))
    found |= {"case-" + k for k in ("absent", "skip", "partial")}
    found |= {"scene-" + q for s in game.get("night", {}).get("scenes", []) for q in s["questions"]}
    return found


def edit(folder, switch):
    for name in switch.get("remove", []):
        path = folder / name
        shutil.rmtree(path) if path.is_dir() else path.unlink()
    for name, pairs in switch.get("replace", {}).items():
        path = folder / name
        text = path.read_text(encoding="utf-8")
        for old, new in pairs:
            if old not in text:
                raise ValueError(f"{name} does not hold {old!r}: the switch changes nothing")
            text = text.replace(old, new)
        path.write_text(text, encoding="utf-8", newline="\n")
    for name, other in switch.get("copy", {}).items():
        shutil.copy(folder / other, folder / name)
    for name, text in switch.get("append", {}).items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        with open(folder / name, "a", encoding="utf-8", newline="\n") as f:
            f.write(text)


def play(fixture, folder, switch, data):
    """(exit code, output) of the program on a fresh copy of the sample."""
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        here = Path(tmp) / "sample"
        shutil.copytree(folder, here)
        for name in fixture.get("git", []):
            for words in (("init", "-q"), ("add", "-A"), ("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "sample")):
                subprocess.run(["git", "-C", str(here / name), "-c", "core.autocrlf=false", *words], check=True, capture_output=True)
        for name in fixture.get("fill", []):
            (here / name).write_text((here / name).read_text(encoding="utf-8").replace("{here}", here.as_posix()), encoding="utf-8")
        edit(here, switch)
        for path in here.rglob("expected.tsv"):  # a checkout gives every file the date of today
            os.utime(path, (1, 1))
        words = {"python": sys.executable, "root": ROOT.as_posix(), "here": here.as_posix(), "data": Path(data).as_posix() if data else ""}
        command = [re.sub(r"\{(python|root|here|data)\}", lambda m: words[m[1]], w) for w in fixture["run"]]
        done = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace", env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"))
        return done.returncode, done.stdout + done.stderr


def wrong(want, code, text):
    """Why the outcome is not the one that the fixture names, or an empty string."""
    red, expected = set(RED.findall(text)), set(want.get("red", []))
    if expected or want.get("says"):
        silent = [s for s in want.get("says", []) if not re.search(s, text, re.M)]
        if code != 1:
            return f"exit {code}, not 1: " + (text.strip().split("\n")[-1][:200] if code != 0 else "the check stayed green")
        if red != expected:
            return f"red for {', '.join(sorted(red)) or 'nothing'}, not for {', '.join(sorted(expected))}"
        return f"it never says {silent}" if silent else ""
    if code or red:
        return f"the clean sample is red: exit {code}, {', '.join(sorted(red)) or text.strip()[-200:]}"
    return ""


def check(game, folders, data=None, jobs=2):
    v, tasks, proved = Verdict(), [], {}
    for root in folders:
        for path in sorted(Path(root).glob("*/fixture.json")):
            fixture = json.loads(path.read_text(encoding="utf-8"))
            if fixture["kind"] not in KINDS:
                raise ValueError(f"{path}: kind {fixture['kind']!r}")
            if "{data}" in " ".join(fixture["run"]) and not data:
                v.grey("fixture-not-run", path.parent.name, "it needs --data")
                continue
            if fixture.get("clean") or fixture.get("red") or fixture.get("says"):
                tasks.append((path.parent.name, fixture, path.parent, {}, fixture))
            tasks += [(f"{path.parent.name}/{name}", fixture, path.parent, s, s) for name, s in fixture.get("switches", {}).items()]

    def one(task):
        name, fixture, folder, switch, want = task
        try:
            return task, wrong(want, *play(fixture, folder, switch, data))
        except (OSError, ValueError, subprocess.CalledProcessError) as e:
            return task, f"it did not run: {e}"

    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for (name, fixture, _, _, want), why in pool.map(one, tasks):
            if why:
                v.red("proof-fails", name, why)
            elif want.get("red") or want.get("says"):
                v.green(fixture["kind"].replace(" ", "-"))
                for code in want.get("red", []):
                    proved.setdefault(code, set()).add(fixture["kind"])
            else:
                v.green("clean-sample")
    if not tasks:
        v.red("no-fixtures", ", ".join(map(str, folders)), "no check was shown red")
    for code in sorted(codes(game)):
        if not proved.get(code):
            v.grey("unproved", code, "no kept sample turns it red")
        elif proved[code] == {"reader switch"}:
            v.grey("unproved", code, "reader switch only: it proves the comparer only")
        else:
            v.green("proved-check")
    return v
