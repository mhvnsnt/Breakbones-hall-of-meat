"""Find native writes of an object reference that nobody reports.

The departure of a zone clears references only in the objects on the holder list
(docs/engine/perf-departure-holders.md). A native that stores an object reference in a
property and does not report it leaves a pointer to freed memory. This check compiles
every file of src/core with tools/reference_guard.h, so the compiler names each copy out
of an Object* by its type, and searches the text for the copies that have no such type.
Each site must report the store on the same lines or stand in tools/reference_stores.txt
with a reason.

    python tools/reference_stores.py build           check; about 25 s on 8 cores
    python tools/reference_stores.py build --write   rewrite the list, new sites get "?"
    python tools/reference_stores.py                 no compiler: only the text search

`build` is a host tree made by Ninja; its commands give the compiler and the flags. The case
native_reference_stores_report_their_owner of amr_unit_tests runs the full check.
"""
import argparse
import collections
import concurrent.futures
import json
import os
import re
import shlex
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LIST = "tools/reference_stores.txt"
REASONS = {
    "call": "a parameter buffer or a result of a call in progress; it does not outlive the call",
    "lent": "an address from Vm::get_ref, which reports the owner before the native writes",
    "local": "a buffer or a snapshot that the native itself owns",
    "null": "stores a null reference",
    "same": "moves or restores references that the same object already holds",
    "caller": "a helper; its callers report the owner",
    "later": "reported at the end of the same function",
    "struct": "defaults of a struct type; when one names a leaving object, Linker::remember goes back to the full walk",
    "plain": "the copied type holds no object reference",
    "load": "part of a package load or an object creation, which reports the owner as a whole",
}
REPORT = re.compile(r"\b(note_reference|note_store|remember_references|store_reference|note_lifetime|lend)\(")
COMPILER = re.compile(r"(?:^|/)(src/core/[\w.]+):(\d+):\d+: warning: .*object reference store")
COPY = re.compile(r"\b(prop_copy|prop_copy_elem|struct_copy)\(")
DEFINITION = re.compile(r"^(static |inline )*void (prop_copy|prop_copy_elem|struct_copy)\(")
DIRECT = re.compile(r"Object\*\*>\(.*?\)\[[^=]+\]\s*=(?!=)")
VIEW = re.compile(r"(?:auto|Object) ?\*\*\s*(\w+)\s*=[^;]*Object\*\*>")
BULK = re.compile(r"mem(?:cpy|move)\((?!&)[^;]*(sizeof\(Object ?\*\)|->props,)")


def text_sites(lines):
    views = {m[1] for line in lines for m in VIEW.finditer(line)}
    view = re.compile(r"\b(?:%s)\[[^=]+?\]\s*=(?!=)" % "|".join(sorted(views))) if views else None
    found = set()
    for number, line in enumerate(lines, 1):
        code = line.split("//", 1)[0]
        if DEFINITION.match(code):
            continue
        # A statement may put the size on its second line.
        whole = code if ";" in code else code + " " + (lines[number] if number < len(lines) else "").strip()
        if COPY.search(code) or DIRECT.search(code) or (view and view.search(code)):
            found.add(number)
        elif re.search(r"mem(?:cpy|move)\(", code) and BULK.search(whole):
            found.add(number)
    return found


def compile_commands(build):
    """{file: command} of src/core, with the outputs left out and the guard put first."""
    database = json.loads(subprocess.check_output(["ninja", "-C", str(build), "-t", "compdb"], encoding="utf-8"))
    commands = {}
    for entry in database:
        source = Path(entry["file"])
        if source.suffix != ".cpp" or source.parts[-3:-1] != ("src", "core") or source.name in commands:
            continue
        words, keep, skip = shlex.split(entry["command"]), [], False
        for word in words:
            if skip:
                skip = False
            elif word in ("-o", "-c", "-MT", "-MF"):
                skip = True
            elif word != "-MD":
                keep.append(word)
        guard = source.parents[2] / "tools/reference_guard.h"
        commands[source.name] = ([*keep, "-fsyntax-only", "-Wno-all", "-Wdeprecated-declarations",
                                  "-include", str(guard), str(source)], entry["directory"])
    return commands


def compiler_sites(command, directory):
    run = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace", cwd=directory)
    if run.returncode:
        first = [line for line in run.stderr.splitlines() if "error" in line]
        raise SystemExit("reference_stores: a file does not compile\n" + "\n".join(first[:5]))
    return {(m[1], int(m[2])) for line in run.stderr.splitlines() if (m := COMPILER.search(line))}


def sites(root, build, jobs):
    """{(file, text of the line): [line numbers]} of the stores that report nothing."""
    files = sorted((root / "src/core").glob("*.cpp")) + sorted((root / "src/core").glob("*.h"))
    lines = {f"src/core/{f.name}": f.read_text(encoding="utf-8").splitlines() for f in files}
    found = {(name, number) for name, body in lines.items() for number in text_sites(body)}
    if build:
        with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
            for places in pool.map(lambda c: compiler_sites(*c), compile_commands(build).values()):
                found |= places
    silent = collections.defaultdict(list)
    for name, number in sorted(found):
        if name == "src/core/departures.h":
            continue
        if not REPORT.search("\n".join(lines[name][number - 1:number + 5])):
            silent[name[len("src/core/"):], lines[name][number - 1].strip()].append(number)
    return silent


def read_list(path):
    listed = {}
    if path.exists():
        for line in path.read_text(encoding="utf-8").splitlines():
            if line and not line.startswith("#"):
                name, count, reason, text = line.split(" | ", 3)
                listed[name, text] = (int(count), reason)
    return listed


def write_list(path, silent, listed):
    out = ["# Native stores of an object reference that need no report of their own.",
           "# file | how many times | reason | text of the line. Read by tools/reference_stores.py."]
    out += [f"#   {code:<7}{text}" for code, text in REASONS.items()]
    for (name, text), numbers in sorted(silent.items()):
        out.append(f"{name} | {len(numbers)} | {listed.get((name, text), (0, '?'))[1]} | {text}")
    path.write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")


def check(silent, listed, complete):
    problems = []
    for (name, text), numbers in sorted(silent.items()):
        count, reason = listed.get((name, text), (0, ""))
        if len(numbers) > count:
            problems.append(f"src/core/{name}:{numbers[-1]}: stores an object reference and reports nothing: {text}")
        elif reason not in REASONS:
            problems.append(f"{LIST}: no reason for src/core/{name}:{numbers[0]}: {text}")
    if complete:
        problems += [f"{LIST}: src/core/{name} no longer has {count} of: {text}"
                     for (name, text), (count, _) in sorted(listed.items())
                     if len(silent.get((name, text), ())) < count]
    return problems


def main(argv=None, root=ROOT):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("build", type=Path, nargs="?", help="host build tree made by Ninja")
    parser.add_argument("--write", action="store_true", help="rewrite the list")
    parser.add_argument("-j", "--jobs", type=int, default=min(8, os.cpu_count() or 1))
    args = parser.parse_args(argv)
    if args.write and not args.build:
        parser.error("--write needs a build tree, or it would drop the sites that only the compiler sees")
    silent = sites(root, args.build and args.build.resolve(), args.jobs)
    listed = read_list(root / LIST)
    if args.write:
        write_list(root / LIST, silent, listed)
        listed = read_list(root / LIST)
    problems = check(silent, listed, complete=args.build is not None)
    for line in problems:
        print(line)
    if problems:
        print("Report the store with store_reference() or note_reference() from src/core/departures.h,\n"
              f"or add the line to {LIST} with a reason (--write, then replace the ?).")
        return 1
    print(f"{sum(map(len, silent.values()))} stores without a report, each with a reason.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
