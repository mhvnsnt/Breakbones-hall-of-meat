"""The table of needs: everything that the game asks of the engine, one row each, with a state.

states.tsv is the only table that a hand edits. It holds names recovered from the executable, so it lives with
the game data, in a private git of its own (NEEDS below), never in this repository. The rest is read and joined on
the identity of a need, and an identity that one side lacks stays a row:
  pc/<address>        a function of the PC executable        hidden.tsv (all), calls.tsv (calls per second)
  native/<function>   a native that a script calls           natives.tsv, gaps.tsv
  action/<class>      a Kismet action without a handler      gaps.tsv
  note/<text>         a string of note_once( or stop( in src: the engine says itself what it lacks
  divergence/<topic>  a row of the tables of docs/KNOWN_DIVERGENCES.md
  register/<file>     an entry of docs/engine, state from its front matter
  vita/<file>         conditionals on __vita__ that were accepted; `note` holds their number
  group/<name>, case/<name>   written by hand

States, from worst to best: open, unread, opaque / absent / part / named, answered / accepted / compared, not-needed.
`touches` lists what a function reads, writes and fires (pc_states.py). With it the state of a function is worked out
again from src each time, so a state falls when the code that earned it goes.
"""
import csv
import datetime
import json
import re
import subprocess
from pathlib import Path

from gates import own_rules
from gates.verdict import Verdict

COLUMNS = "id name state reason proof touches note".split()
RANK = {"open": 0, "unread": 0, "opaque": 0, "absent": 1, "part": 2, "named": 3, "answered": 3, "accepted": 4, "compared": 5, "not-needed": 5}
DERIVED = ("absent", "part", "named", "answered")
LACKING = ("open", "unread", "opaque", "absent", "part")
REASONS = ("empty-body", "editor", "stripped")
SOURCES = (".cpp", ".h", ".inl")
# What this check asks each time, whatever the parent had. An accepted item of another kind must be found in the parent.
ASKED_ANYWAY = ("needs-remote", "id-twice", "state-unknown", "note-without-row", "reason-not-verified", "proof-unknown", "not-needed-but-called",
                "state-without-proof", "host-checks-header", "own-rule-row", "no-parent")
CALL = re.compile(r"(?<![\w:])(note_once|stop)\(")


def table(text):
    return list(csv.DictReader(text.splitlines(), delimiter="\t", quoting=csv.QUOTE_NONE))


def read_table(path):
    return table(Path(path).read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n"))


def write_states(path, rows):
    lines = ["\t".join(COLUMNS)] + ["\t".join(re.sub(r"\s+", " ", r.get(c) or "").strip() for c in COLUMNS)
                                    for r in sorted(rows, key=lambda r: r["id"])]
    Path(path).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


def git(folder, *words):
    return subprocess.run(["git", "-C", str(folder), *words], capture_output=True, text=True, encoding="utf-8", errors="replace")


# ---------------------------------------------------------------- what the source says


def tree(src, rev=None):
    """{path: text} of the sources below src/, from the folder or from a commit."""
    if rev is None:
        return {p.relative_to(src).as_posix(): p.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")
                for p in sorted((Path(src) / "src").rglob("*")) if p.suffix in SOURCES}
    names = git(src, "ls-tree", "-r", "--name-only", rev, "--", "src")
    if names.returncode:
        raise ValueError(names.stderr.strip())
    wanted = [n for n in names.stdout.split("\n") if n.endswith(SOURCES)]
    batch = subprocess.run(["git", "-C", str(src), "cat-file", "--batch"], input="".join(f"{rev}:{n}\n" for n in wanted).encode(),
                           capture_output=True, check=True).stdout
    out, at = {}, 0
    for name in wanted:
        end = batch.index(b"\n", at)
        size = int(batch[at:end].split()[2])
        out[name] = batch[end + 1:end + 1 + size].decode("utf-8", "replace").replace("\r\n", "\n")
        at = end + size + 2
    return out


def arguments(text, at):
    """The text between the parenthesis at `at` and the one that closes it."""
    depth, i = 0, at
    while i < len(text):
        if text[i] == '"':
            i = re.compile(r'"(?:\\.|[^"\\])*"').match(text, i).end() if re.compile(r'"(?:\\.|[^"\\])*"').match(text, i) else i + 1
            continue
        depth += (text[i] == "(") - (text[i] == ")")
        i += 1
        if not depth:
            break
    return text[at + 1:i - 1]


def notes(sources):
    """{identity: place} of what the engine says it lacks. A part that is worked out at run time becomes `*`."""
    found = {}
    for path, text in sources.items():
        for m in CALL.finditer(text):
            inside = arguments(text, m.end() - 1)
            parts = re.split(r'((?:"(?:\\.|[^"\\])*"\s*)+)', inside)
            words = ["".join(re.findall(r'"((?:\\.|[^"\\])*)"', p)) if p.startswith('"') else "*" if p.strip(" +,\n\t") else "" for p in parts]
            said = re.sub(r"\s+", " ", re.sub(r"\*+", "*", "".join(words))).strip()
            if re.search(r"\w", said):
                if m[1] == "stop":  # its first argument is the action
                    said = said.lstrip("* ")
                found.setdefault("note/" + said, f"{path}:{text.count(chr(10), 0, m.start()) + 1}")
    return found


HOST_CHECKS = "src/core/host_checks.h"  # defines ME_HOST_CHECKS, 0 on the console


def vita_conditionals(sources):
    counts = {p: len(re.findall(r"^[ \t]*#[ \t]*(?:ifdef|ifndef|if|elif)\b[^\n]*__vita__", t, re.M)) for p, t in sources.items()}
    return {p: n for p, n in counts.items() if n and p != HOST_CHECKS}


def without_checks_header(sources):
    """Files that ask for ME_HOST_CHECKS without the header that defines it: the name would count as 0 and the check would be gone."""
    return [p for p, t in sources.items() if re.search(r"^[ \t]*#[ \t]*(?:if|elif)\b[^\n]*\bME_HOST_CHECKS\b", t, re.M)
            and p != HOST_CHECKS and not re.search(r'^#include "(?:core/)?host_checks\.h"', t, re.M)]


def derive(row, words):
    """The state of a function now, from the names that it touches, or None when they are not known."""
    names = row["touches"].split()
    if not names or row["state"] == "answered":
        return None
    here = sum(n.rstrip("()") in words for n in names)
    return "named" if here == len(names) else "part" if here else "absent"


def divergences(src):
    text = (Path(src) / "docs/KNOWN_DIVERGENCES.md").read_text(encoding="utf-8")
    out, head = {}, True
    for line in text.replace("\r\n", "\n").split("\n"):
        if not line.startswith("|"):
            head = True
        elif head or re.fullmatch(r"[|\s:-]+", line):
            head = False
        else:
            out["divergence/" + re.sub(r"[*`]", "", line.split("|")[1]).strip()] = "docs/KNOWN_DIVERGENCES.md"
    return out


def register(src):
    out = {}
    for path in sorted((Path(src) / "docs/engine").glob("*.md")):
        front = path.read_text(encoding="utf-8").replace("\r\n", "\n").split("---\n")
        if len(front) > 2:
            keys = dict(re.findall(r"^(\w+): *(.*)$", front[1], re.M))
            out["register/" + path.stem] = keys.get("title", ""), keys.get("status", "")
    return out


# ---------------------------------------------------------------- the join


class Data:
    """The tables that programs write, in the folder of the difference finder and of the campaign scan."""

    def __init__(self, finder, scan):
        self.hidden = {r["address"].lower(): r for r in read_table(Path(finder) / "hidden.tsv")}
        self.calls = {r["address"].lower(): r for r in read_table(Path(finder) / "calls.tsv")}
        self.natives = {r["native"]: r for r in read_table(Path(scan) / "natives.tsv")}
        self.gaps = {}
        for line in (Path(finder) / "gaps.tsv").read_text(encoding="utf-8", errors="replace").splitlines():
            f = line.split("\t")
            if f[0] in ("native", "action") and len(f) > 2:
                self.gaps.setdefault(f"{f[0]}/{f[2]}", set()).add(f[1])


def called(identity, data):
    row = data.calls.get(identity[3:].lower()) if identity.startswith("pc/") else None
    return row if row and int(row["starts"] or 0) else None


def join(states, data, src, sources):
    """{identity: (row of states.tsv or None, name, calls per second)}"""
    out = {r["id"]: (r, r["name"], 0.) for r in states}

    def add(identity, name, rate=0.):
        row = out.get(identity, (None, name, 0.))
        out[identity] = row[0], row[1] or name, max(rate, row[2])

    for address, r in data.hidden.items():
        add("pc/" + address, f"{r['class']}.{r['name']}")
    for address, r in data.calls.items():
        add("pc/" + address, r["function"], float(r["per_second"] or 0) if int(r["starts"] or 0) else 0.)
    for identity in list(data.gaps) + ["native/" + n for n in data.natives]:
        add(identity, identity.partition("/")[2])
    for identity, place in {**notes(sources), **divergences(src)}.items():
        add(identity, place)
    for identity, (title, _) in register(src).items():
        add(identity, title)
    return out


def verified(row, data):
    """Why a reason code does not hold, or an empty string."""
    reason, address = row["reason"], row["id"][3:].lower()
    body = data.hidden.get(address, {}) if row["id"].startswith("pc/") else {}
    if reason == "empty-body":
        return "" if body.get("body") == "empty" else "its body is " + (body.get("body") or "not known")
    if reason == "editor":
        return "" if body.get("use") == "edit" else "its use is " + (body.get("use") or "not known")
    if reason == "stripped":
        # The table of virtual functions covers the whole program: what it lacks is not in it.
        return "" if row["id"].startswith("pc/") and not body and address not in data.calls else "it is in the executable, or its place there is not known"
    return f"unknown reason {reason!r}, one of {', '.join(REASONS)}"


def parent_states(folder):
    """The states before the last change: the committed table when the file differs from it, else the one before."""
    now = (folder / "states.tsv").read_text(encoding="utf-8").replace("\r\n", "\n")
    for rev in ("HEAD", "HEAD~1"):
        old = git(folder, "show", rev + ":states.tsv")
        if not old.returncode and old.stdout.replace("\r\n", "\n") != now:
            return table(old.stdout)
    return []


def check(folder, data, src, parent=None, scenes=(), out=None, repo=None, named=()):
    """folder: the private table. parent: the commit of the code that this one goes on top of, or None. repo: its git.
    named: the red items that a person accepted for the parent. What compares with the parent does not count them as
    settled, so each is red again until it is repaired, also when nothing of it changed."""
    v, folder = Verdict(), Path(folder)
    if git(folder, "remote").stdout.strip():
        v.red("needs-remote", folder.name, "the private table must have no remote")
    states = read_table(folder / "states.tsv")
    seen = set()
    for r in states:
        if r["id"] in seen:
            v.red("id-twice", r["id"])
        seen.add(r["id"])
        if r["state"] not in RANK:
            v.red("state-unknown", r["id"], r["state"])
            r["state"] = "open"
    sources = tree(src)
    words = set(re.findall(r"\w+", "\n".join(t for p, t in sources.items() if p.startswith("src/core/") and not p.endswith("me_native_gaps.cpp"))))
    rows = join(states, data, src, sources)

    for identity, place in notes(sources).items():
        if rows[identity][0] is None:
            v.red("note-without-row", identity, place)
    for r in parent_states(folder):
        if r["id"] not in seen:
            v.red("id-gone", r["id"], f"{r['name']}: {r['state']} to gone")
        elif RANK.get(rows[r["id"]][0]["state"], 0) < RANK.get(r["state"], 0):
            v.red("state-falls", r["id"], f"{r['name']}: {r['state']} to {rows[r['id']][0]['state']}")
    for r in states:
        now = derive(r, words) if r["state"] in DERIVED else None
        if now and RANK[now] < RANK[r["state"]]:
            gone = [n for n in r["touches"].split() if n.rstrip("()") not in words]
            v.red("state-falls", r["id"], f"{r['name']}: {r['state']} to {now}, src no longer names {' '.join(gone[:6])}")
        elif now and RANK[now] > RANK[r["state"]]:
            v.grey("state-may-rise", r["id"], f"{r['name']}: {r['state']} to {now}")
        if r["state"] == "not-needed":
            why = verified(r, data)
            if why:
                v.red("reason-not-verified", r["id"], f"{r['name']}: {why}")
        call, proof = called(r["id"], data), re.fullmatch(r"(compare|knock-out|owner):(\S.*)", r["proof"])
        if proof and proof[1] == "compare" and proof[2] not in scenes:
            v.red("proof-unknown", r["id"], f"no scene {proof[2]!r}")
            proof = None
        if r["state"] == "not-needed" and call and not proof:
            v.red("not-needed-but-called", r["id"], f"{r['name']}: the PC calls it {call['per_second']} times a second")
        if r["state"] in ("accepted", "compared") and not proof:
            v.red("state-without-proof", r["id"], f"{r['name']}: {r['state']}")

    for e in named:  # the table was committed since: its own last change no longer shows what fell before
        if e["code"] in ("id-gone", "state-falls"):
            falls = re.findall(rf"(?:^|; )(.*?): ({'|'.join(RANK)}) to (?:gone|{'|'.join(RANK)})\b", e["detail"])
            if not falls:
                v.red("parent-receipt", e["item"], f"{e['code']}: from which state did it fall? {e['detail']}")
                continue
            name, best = max(((n, state) for n, state in falls), key=lambda fall: RANK[fall[1]])
            if e["item"] not in seen:
                v.red("id-gone", e["item"], f"{name}: {best} to gone")
            elif RANK[rows[e["item"]][0]["state"]] < RANK[best]:
                v.red("state-falls", e["item"], f"{name}: {best} to {rows[e['item']][0]['state']}")
        elif e["code"] not in (*ASKED_ANYWAY, *own_rules.COMPARED, own_rules.NATIVE_RED, "vita-conditionals"):
            v.red("parent-receipt", e["item"], f"{e['code']}: this check does not know how to ask it again")

    counts = vita_conditionals(sources)
    old = tree(repo or src, parent) if parent else None
    before = vita_conditionals(old) if parent else {}
    for e in named:
        if e["code"] == "vita-conditionals":
            count = re.match(r"(\d+) before, ", e["detail"])
            if count and e["item"] in before:
                before[e["item"]] = int(count[1])
            else:
                v.red("parent-receipt", e["item"], f"{e['code']}: no such file in the parent, or no number in {e['detail']!r}")
    if not parent:
        v.grey("no-parent", "vita-conditionals", "without the commit before this one, their number was not compared")
    for path, count in sorted(counts.items()) if parent else ():
        row = rows.get("vita/" + path, (None,))[0]
        accepted = int(row["note"]) if row and row["note"].isdigit() else 0
        if count > max(before.get(path, 0), accepted):
            v.red("vita-conditionals", path, f"{before.get(path, 0)} before, {count} now. A check of the host goes under ME_HOST_CHECKS")
    for path in without_checks_header(sources):
        v.red("host-checks-header", path, "does not include host_checks.h")

    if (folder / "own-rules.tsv").is_file():
        program = own_rules.program(folder)
        own_rules.check(v, read_table(folder / "own-rules.tsv"), sources, old, {n.split(".")[0] for n in data.natives},
                        program and program.deviations, named)
    elif lost := [e for e in named if e["code"] in (*own_rules.COMPARED, own_rules.NATIVE_RED)]:
        v.red("parent-receipt", "own-rules.tsv", f"the table is not there, so {len(lost)} accepted items are not asked again")

    order = []
    for identity, (row, name, rate) in rows.items():
        body = data.hidden.get(identity[3:].lower(), {}) if identity.startswith("pc/") else {}
        state = row["state"] if row else None
        if identity.startswith("register/"):
            kind = "register"
        elif state == "not-needed" or not row and (body.get("body") == "empty" or body.get("use") == "edit"):
            kind = "not-needed"
        elif state in ("accepted", "compared"):
            kind = state
        elif rate and (state is None or state in LACKING):
            kind = "called-and-lacking"
        elif rate:
            kind = "called-not-compared"
        elif identity.startswith("pc/"):
            kind = "never-called-in-our-runs"
        else:
            kind = "open"
        order.append((GREY.index(kind) if kind in GREY else len(GREY), -rate, identity, kind, state or "no row", name))
        if kind in GREY:
            v.grey(kind, identity, f"{name}, {state or 'no row'}" + (f", {rate:g} a second" if rate else ""))
        else:
            v.green(kind)
    if out:
        lines = ["rank\tkind\tid\tstate\tper_second\tname"]
        lines += [f"{n}\t{kind}\t{identity}\t{state}\t{-rate:g}\t{name}" for n, (_, rate, identity, kind, state, name) in enumerate(sorted(order), 1)]
        Path(out).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    return v


NAMED = ("commit", "code", "item", "detail", "reason", "repair", "by", "date")


def accept(v, entries, commit):
    """Takes red items that a person accepted by name out of the reds, for one commit and nothing else. An entry that is
    not whole, that is for another commit or that meets no red item is red itself, and then its item stays red too.
    `detail` is the text of the gate: a second fault of the same name, or another one in its place, does not match it."""
    found, taken = {code: dict(items) for code, items in v.reds.items()}, set()
    for n, entry in enumerate(entries, 1):
        entry = entry if isinstance(entry, dict) else {}
        where = f"{n} {entry.get('code', '?')} {entry.get('item', '?')}"
        wrong = [k for k in NAMED if not isinstance(entry.get(k), str) or not entry[k].strip()] + sorted(set(entry) - set(NAMED))
        try:
            day = datetime.datetime.strptime(entry.get("date") or "", "%Y-%m-%d").date()
            if day.isoformat() != entry["date"] or day > datetime.date.today():
                raise ValueError
        except (TypeError, ValueError):
            wrong.append("date is not a past YYYY-MM-DD")
        if not re.fullmatch(r"[0-9a-f]{40}", str(entry.get("commit"))):
            wrong.append("commit is not a full hash")
        if wrong:
            v.red("acceptance-not-whole", where, ", ".join(dict.fromkeys(wrong)))
        elif entry["commit"] != commit:
            v.red("acceptance-other-commit", where, f"for {entry['commit'][:12]}, this is {(commit or 'no known commit')[:15]}")
        elif (entry["code"], entry["item"]) in taken:
            v.red("acceptance-twice", where)
        elif entry["item"] not in found.get(entry["code"], {}):
            v.red("acceptance-unused", where, "no such red item, take the entry away")
        elif entry["detail"] != found[entry["code"]][entry["item"]]:
            v.red("acceptance-other-detail", where, "the gate says something else about this item than what was accepted")
        else:
            taken.add((entry["code"], entry["item"]))
            v.accepted.append({k: entry[k] for k in NAMED})
            del v.reds[entry["code"]][entry["item"]]
            if not v.reds[entry["code"]]:
                del v.reds[entry["code"]]


def named_in_parent(path, parent, repo):
    """(the red items that a person accepted for the parent, None), or ((), why its receipt does not say so)."""
    if not path:
        return (), "no parent_receipt: nobody knows what was accepted by name in the parent"
    full = git(repo, "rev-parse", "--verify", "--quiet", parent + "^{commit}").stdout.strip()
    try:
        receipt = json.loads(Path(path).expanduser().read_text(encoding="utf-8"))
        if not full or receipt["commit"] != full:
            return (), f"{path} is of {receipt['commit'][:12]}, the parent is {full[:12] or 'unknown'}"
        entries = receipt.get("accepted_by_name", [])
        if any(not isinstance(e[k], str) for e in entries for k in NAMED):
            raise TypeError("an accepted item is not whole")
        return entries, None
    except (OSError, ValueError, KeyError, TypeError) as e:
        return (), f"{path}: {type(e).__name__} {e}"


def from_config(config, game, src, commit=None):
    """The check that a release configuration asks for: "needs": {"data": MirrorsEdge-Data, "parent": REV,
    "parent_receipt": its receipt.json}. Its list "accepted" names red items of this check that a person took for one
    commit; see accept(). Those of the parent do not pass on. A release (it gives its commit) must have that receipt, and
    nobody can accept that it is missing or that it does not fit."""
    c = config["needs"]
    root, repo = Path(c["data"]).expanduser(), config.get("repo")
    named, why = named_in_parent(c.get("parent_receipt"), c["parent"], Path(repo).expanduser() if repo else src) if c.get("parent") else ((), None)
    v = check(root / "needs", Data(root / "reports/difference-finder", root / "reports/campaign-scan"), src, c.get("parent"),
              [s["name"] for s in game.get("night", {}).get("scenes", [])], root / "needs/joined.tsv", repo and Path(repo).expanduser(), named)
    if commit and not c.get("parent"):
        v.red("no-parent", "config", "a release names the commit that it goes on top of")
    unfit = v.reds.pop("parent-receipt", {})
    accept(v, c.get("accepted", []), commit)
    for item, detail in unfit.items():
        v.red("parent-receipt", item, detail)
    if why:
        (v.red if commit else v.grey)("parent-receipt", c["parent"], why)
    return v


GREY = ("called-and-lacking", "called-not-compared", "open", "never-called-in-our-runs")  # the last is never "not needed"
