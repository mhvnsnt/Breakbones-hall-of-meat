"""Rules of our own under the name of a PC function.

A function of ours that names an address of the PC program says that it does what that function does. A number or a game
field in it that the PC function never uses is a rule of our own. Such a rule needs a row in own-rules.tsv, beside
states.tsv in the private table of needs:
  id      <file>:<function> below src/core, or native/<path> for a native without an address
  hash    of the function as it was judged. When its code changes, the row no longer counts
  state   ok        nothing differs
          harmless  it differs and the player cannot notice: the reason says why
          fault     it differs and that is wrong: the reason says what the player misses
  read    whole, or part: somebody read the PC function to its end, or not
  reason

What was there before the parent commit is the stock: it is counted, never refused. Only a new or changed function is
refused, so the stock can only go down. The check sees what we have and the PC lacks. It cannot see a test that we
forgot: that is what `read` is for, and a new function that nobody read to its end stays grey.

What a PC function uses comes from the executable, so that part is private: own_rules.py in the tools of the table.
"""
import collections
import hashlib
import importlib.util
import re
from pathlib import Path

COLUMNS = "id hash state read reason".split()
STATES = ("ok", "harmless", "fault")
FOLDER = "src/core/"
COMPARED, NATIVE_RED = ("own-rule", "own-rule-unchecked", "own-rule-new-fault"), "native-without-rule"  # red against the parent only

ADDRESS = re.compile(r"\b(?:0x)?(0[01][0-9A-Fa-f]{6})\b")
HEAD = re.compile(r"^( {0,4})(?!(?:namespace|struct|class|enum|if|for|while|switch|else|do|try|return|case)\b|#|//|\}|\{)(\S.*\(.*)$")
NATIVE = re.compile(r'(?:\{|register_native\()\s*"(\w+(?:\.\w+){2,})"\s*,\s*&?([A-Za-z_][\w:]*)?')

Function = collections.namedtuple("Function", "id name line addresses hash text code")


def functions(path, text):
    """The functions of a source file, each with the comment lines just above it."""
    lines, i = text.split("\n"), 0
    where = path.removeprefix(FOLDER)
    while i < len(lines):
        head = HEAD.match(lines[i])
        if head:
            j = i
            while j + 1 < min(len(lines), i + 8) and not lines[j].rstrip().endswith(("{", ";", "}")):
                j += 1
            if lines[j].rstrip().endswith("{") and not re.search(r"=\s*\w*\{$", lines[j].rstrip()):
                end = j
                while end + 1 < len(lines) and not lines[end].startswith(head[1] + "}"):
                    end += 1
                first = i
                while first and re.match(r"\s*//", lines[first - 1]):
                    first -= 1
                name = re.search(r"([\w~]+)\s*\(", lines[i])
                whole, code = "\n".join(lines[first:end + 1]), "\n".join(lines[i:end + 1])
                addresses = frozenset(int(a, 16) for a in ADDRESS.findall(whole))
                bare = re.sub(r"\s+", " ", re.sub(r"//[^\n]*", "", code)).strip()
                mark = hashlib.sha1((" ".join(f"{a:08x}" for a in sorted(addresses)) + "|" + bare).encode()).hexdigest()[:12]
                yield Function(f"{where}:{name[1] if name else '?'}", name[1] if name else "?", i + 1, addresses, mark, whole, code)
                i = end + 1
                continue
        i += 1


def of(sources):
    return [f for path, text in sources.items() if path.startswith(FOLDER) for f in functions(path, text)]


def natives(sources):
    """{path of the native: name of our function, or an empty string}"""
    return {m[1]: (m[2] or "").split("::")[-1] for path, text in sources.items() if path.startswith(FOLDER) for m in NATIVE.finditer(text)}


def program(folder):
    """The private part, or None without it: deviations(code, addresses) -> (numbers, fields) that the PC functions lack."""
    path = Path(folder) / "tools/own_rules.py"
    if not path.is_file():
        return None
    spec = importlib.util.spec_from_file_location("own_rules_of_the_program", path)
    module = importlib.util.module_from_spec(spec)
    try:
        spec.loader.exec_module(module)
    except (ImportError, OSError):
        return None
    return module


def check(v, rows, sources, before, packages, deviations, named=()):
    """before: the sources of the parent, or None. packages: those of this game's natives. deviations: see program().
    named: the red items that a person accepted in the parent. They are no stock, so each is asked again. One that meets
    nothing in the parent would be asked by nobody, so it is red (parent-receipt)."""
    judged = {}
    for r in rows:
        if r["state"] not in STATES or r["read"] not in ("whole", "part"):
            v.red("own-rule-row", r["id"], f"state {r['state']!r}, read {r['read']!r}")
        elif r["state"] != "ok" and not r["reason"].strip():
            v.red("own-rule-row", r["id"], "without a reason")
        else:
            judged[r["id"], r["hash"]] = r

    now = of(sources)
    present = {(f.id, f.hash) for f in now}
    for key, r in judged.items():
        if not key[0].startswith("native/") and key not in present:
            v.grey("own-rule-row-old", key[0], "its function is gone or has changed since")
        elif r["state"] == "fault":
            v.grey("own-rule-fault", key[0], r["reason"])
    naming = [f for f in now if f.addresses]
    whole = sum(judged.get((f.id, f.hash), {}).get("read") == "whole" for f in naming)
    if naming:
        v.grey("pc-not-read-whole-stock", FOLDER, f"{len(naming)} functions name a PC address, {whole} have a row that says it was read to its end")
    if before is None:
        return

    parent, there, accepted = of(before), natives(before), set()
    for e in named:
        found = {(e["item"], mark) for mark in re.findall(r"\bhash (\w+):", e["detail"])} if e["code"] in COMPARED else ()
        if e["code"] in COMPARED and (not found or found - {(f.id, f.hash) for f in parent}):
            v.red("parent-receipt", e["item"], f"{e['code']}: no such function in the parent, {e['detail']}")
        elif e["code"] == NATIVE_RED and e["item"] not in there:
            v.red("parent-receipt", e["item"], f"{e['code']}: no such native in the parent")
        accepted |= set(found)
    parent = [f for f in parent if (f.id, f.hash) not in accepted]
    wrong_before = {i for i, _ in accepted}  # another function of the same name in the file does not make its fault an old one
    old, same = {f.hash for f in parent}, collections.defaultdict(list)
    for f in parent:
        same[f.id].append(f)
    for f in naming:
        if f.hash in old:
            continue
        row, place = judged.get((f.id, f.hash)), f"line {f.line}, hash {f.hash}"
        if deviations is None:
            if not row:
                v.red("own-rule-unchecked", f.id, f"{place}: the program of the PC is not here, and no row judges it")
                continue
            numbers = fields = ()
        else:
            numbers, fields = deviations(f.code, f.addresses)
        if numbers or fields:
            what = f"{place}: the PC function does not use {' '.join([*numbers, *fields])}"
            if not row or row["state"] == "ok":
                v.red("own-rule", f.id, what)
                continue
            if row["state"] == "fault" and (f.id in wrong_before or not any(any(deviations(g.code, g.addresses)) for g in same[f.id] if g.addresses)):
                v.red("own-rule-new-fault", f.id, what)
                continue
        if row and row["read"] == "whole":
            v.green("own-rule")
        else:
            v.grey("pc-not-read-whole", f.id, place)

    by_name, known = collections.defaultdict(list), there.keys() - {e["item"] for e in named if e["code"] == NATIVE_RED}
    for f in now:
        by_name[f.name].append(f)
    reasons = {r["id"] for r in judged.values() if r["state"] == "harmless"}
    for path, name in sorted(natives(sources).items()):
        if path in known or path.split(".")[0] not in packages:
            continue
        if any(f.addresses for f in by_name[name]) or "native/" + path in reasons:
            v.green("native")
        else:
            v.red(NATIVE_RED, path, f"{name or 'its function'} names no PC address, and no row gives a reason")
