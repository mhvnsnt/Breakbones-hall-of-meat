#!/usr/bin/env python3
"""A gate of a package: every file that the program opens beside its saves, switches and logs is in the package.

    python opened.py SRC GAME.json OUT

A program goes on without a file that it can do without, and one line in a log says so. On the card of the person who
builds it, an old copy of the file can hide that for ever. This reads the names from the sources of the console, two ways:

- a path that stands behind the folder of the data (key "root" under "opens" in the game file): that file, a folder with that
  name, or a file whose name goes on after it, is in the package;
- the bare name of a data file ("me_ui.pak"): some folder of the package has a file of that name.

What is not for the package has a line under "not_packed" with its reason: a save, a log, a switch without .flag, a file of a
trial, of another game or of the tools. A line that no source needs any more is red too. Names that the program puts together
from parts cannot be read here. Switches (.flag) have their own gate, lineage.py.
"""
import json
import re
import sys
from pathlib import Path

if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gates.verdict import Verdict  # noqa: E402

TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)+\'', re.S)
INCLUDE = re.compile(r'^\s*#\s*include.*$', re.M)


def opened(src, rule):
    """{name: the first source that names it}; a path from the folder of the data starts with "/"."""
    behind = re.compile(r'(?:%s)\s*(?:\+\s*)?"/([^"\n]+)"' % "|".join(rule["root"]))
    bare = re.compile(r'"/?([\w-]+\.(?:%s))"' % "|".join(rule["kinds"]))
    other, names = set(rule.get("other_sources", [])), {}
    for folder in rule["sources"]:
        for path in sorted(p for p in (Path(src) / folder).rglob("*") if p.suffix in (".cpp", ".h")):
            where = path.relative_to(src).as_posix()
            if where in other:
                continue
            text = TOKEN.sub(lambda m: " " if m[0].startswith("/") else m[0], path.read_text(encoding="utf-8", errors="replace"))
            text = INCLUDE.sub("", text)
            for name in behind.findall(text):
                names.setdefault("/" + name.rstrip("/"), where)
            for name in bare.findall(text):
                names.setdefault(name, where)
    return {n: w for n, w in names.items() if not n.endswith(".flag")}


def check(game, src, files):
    verdict, rule = Verdict(), game.get("opens")
    if not rule:
        return verdict
    allowed, used = rule.get("not_packed", {}), set()
    bases = {f.rpartition("/")[2] for f in files}
    names = opened(src, rule)
    for name, where in sorted(names.items()):
        if any(f == name[1:] or f.startswith((name[1:] + "/", name[1:] + ".")) for f in files) if name.startswith("/") else name in bases:
            verdict.green("opened")
        elif allowed.get(name):
            used.add(name)
            verdict.grey("not-packed", name, allowed[name])
        else:
            verdict.red("opened-not-packed", name, f"{where} opens it, and the package does not hold it")
    for name in sorted(set(allowed) - used):
        verdict.red("not-packed-unused", name, "the package holds it, or no source names it: take the line out")
    return verdict


def main():
    src, out = Path(sys.argv[1]), Path(sys.argv[3])
    verdict = check(json.loads(Path(sys.argv[2]).read_text(encoding="utf-8")), src,
                    {p.relative_to(out).as_posix() for p in out.rglob("*") if p.is_file()})
    verdict.show()
    return verdict.code


if __name__ == "__main__":
    sys.exit(main())
