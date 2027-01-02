"""The list of what a build must prove, made from its sources before anything runs."""
import csv
import re
from pathlib import Path

COLUMNS = ("id", "side", "kind", "chapter", "trigger", "branch", "window", "expected")
TESTS = "tests/unit"


def read(path):
    return Path(path).read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")


def row(id, side, kind, chapter="-", trigger="-", branch="-", window="-", expected="PASS"):
    return dict(zip(COLUMNS, (id, side, kind, chapter, trigger, branch, window, expected)))


def cases(text, defines=()):
    """Name and body of each TEST that a program with these macros holds.

    Only #ifdef and #ifndef can hide a case. Other conditions count as true, so that a case behind one is
    planned, and is red when it does not run."""
    found, stack, lines = {}, [], text.split("\n")
    for n, line in enumerate(lines):
        word = re.match(r"\s*#\s*(ifdef|ifndef|if|elif|else|endif)\b\s*(\w*)", line)
        if word:
            kind, name = word.groups()
            if kind in ("ifdef", "ifndef"):
                stack.append((name in defines) == (kind == "ifdef"))
            elif kind == "if":
                stack.append(None)
            elif kind == "else" and stack:
                stack[-1] = None if stack[-1] is None else not stack[-1]
            elif kind == "endif" and stack:
                stack.pop()
        case = re.match(r"TEST\((\w+)\)", line)
        if case and False not in stack:
            end = next((i for i in range(n, len(lines)) if lines[i].startswith("}")), len(lines))
            found[case[1]] = "\n".join(lines[n:end + 1])
    return found


def helpers(text):
    """{name: body} of the functions at the top level of a test source."""
    found, name, start = {}, None, 0
    lines = text.split("\n")
    for n, line in enumerate(lines):
        head = re.match(r"[A-Za-z][\w:<>*& ]* \*?&?(\w+)\(", line)
        if head and not line.rstrip().endswith(";"):
            name, start = head[1], n
        elif line.startswith("}") and name:
            found[name], name = "\n".join(lines[start:n + 1]), None
    return found


def program_sources(cmake, program):
    """Test sources that CMake gives to a program, in all its add_executable and target_sources calls."""
    names = set()
    for call in re.finditer(r"(?:add_executable|target_sources)\(\s*(\w+)\s([^)]*)\)", cmake):
        if call[1] == program:
            names.update(re.findall(TESTS + r"/(\w+\.cpp)", call[2]))
    return names


def planned_cases(src, game):
    """{(program, case): body with the helpers that it calls}, and the cases that no program of the list builds.

    `not_built` of the game file names the cases that a macro removes, with the macro. The entry only counts
    when the case would be there without it. A package with `on_top` adds files to a release of the same commit: the
    cases are those of that release (release.py asks for its receipt)."""
    if game.get("on_top"):
        return {}, set()
    src, plan, everything, removed = Path(src), {}, set(), set()
    texts = {p.name: read(p) for p in sorted((src / TESTS).glob("*.cpp"))}
    cmake = read(src / "CMakeLists.txt") if game["programs"] else ""
    for text in texts.values():
        everything.update(re.findall(r"^TEST\((\w+)\)", text, re.M))
    for program, defines in game["programs"].items():
        for name in sorted(program_sources(cmake, program) & set(texts)):
            found = cases(texts[name], defines)
            # Only the check of another game's cases reads the helpers.
            help = helpers(texts[name]) if set(found) & set(game.get("other_game", {})) else {}
            for case, body in found.items():
                called = [b for h, b in help.items() if re.search(rf"\b{h}\(", body)]
                plan[program, case] = "\n".join([body, *called])
            for case, macro in game.get("not_built", {}).items():
                if macro in defines and case in cases(texts[name], set(defines) - {macro}):
                    removed.add(case)
    return plan, everything - removed - {case for _, case in plan}


def camera_rows(src, game):
    for image in game["images"]:
        for line in read(Path(src) / image["cameras"]).split("\n"):
            if line and not line.startswith("#"):
                zone, camera = line.split("\t")[:2]
                yield row(f"image/{image['name']}/{camera}", "host", "image", image["chapter"], zone, expected="0 red")


def make(src, game):
    """Rows of expected.tsv for the commit gate."""
    plan, left = planned_cases(src, game)
    rows = [row(f"case/{program}/{case}", "host", "case", trigger=program) for program, case in plan]
    rows += [row(f"case/-/{case}", "host", "case", trigger="no program builds it") for case in left]
    rows += camera_rows(src, game)
    rows += [row(f"gate/{name}", "host", "gate") for name in game["gates"]]
    return sorted(rows, key=lambda r: r["id"])


def write(path, rows, commit):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(f"# commit {commit}\n")
        out = csv.DictWriter(f, COLUMNS, delimiter="\t", lineterminator="\n")
        out.writeheader()
        out.writerows(rows)


def load(path):
    """(commit, rows)"""
    first, _, rest = read(path).partition("\n")
    if not first.startswith("# commit "):
        raise ValueError(f"{path}: no commit line")
    rows = list(csv.DictReader(rest.splitlines(), delimiter="\t"))
    if not rows or tuple(rows[0]) != COLUMNS:
        raise ValueError(f"{path}: wrong columns")
    return first[9:].strip(), rows
