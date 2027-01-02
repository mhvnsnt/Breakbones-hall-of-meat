#!/usr/bin/env python3
"""Validate the engine register (docs/engine) and generate its index.

    python tools/engine_register.py                 validate, write docs/engine/README.md
    python tools/engine_register.py --check BASE    write nothing; also fail when the index is
                                                    out of date, or when a commit since BASE
                                                    changes the engine and records nothing

An engine change is one under src/core or in the shared part of src/vita. Such
a commit touches an entry of docs/engine or says "Register: none, <reason>". An entry
written later repairs an omission when its `commits` name the commit.
Merge commits are not checked: the commits they bring in are.
Exit code 0 is good, 1 lists what to fix.
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PLACE = "docs/engine"
KINDS = {
    "perf": "Optimisations",
    "rule": "Behaviour of the original engine",
    "format": "File formats",
    "platform": "Vita constraints",
    "rejected": "Tried or studied, not kept",
}
SCOPES = {
    "engine": "any UE3 game",
    "engine-in-game-file": "any UE3 game, but the code still sits in a file of one game",
    "game": "one game only",
}
STATUSES = ("proposed", "host-proven", "vita-measured", "reverted", "rejected")
SECTIONS = ("Problem", "Cause", "Change", "Why it is safe", "Proof", "Gain", "Limits and reuse")
KEYS = {"title", "kind", "scope", "status", "commits", "files", "games"}
# What to read first before porting another UE3 game, in this order.
START = ("format-package-versions", "platform-deterministic-floats", "platform-threads-and-tls",
         "perf-property-lookup-table", "perf-vm-call-caches", "perf-package-body-blob",
         "perf-instanced-level-collision", "perf-frame-pipeline", "perf-opaque-hidden-surface",
         "rule-begin-play-per-level")
# Files of one game inside src/vita. Everything else there is shared.
GAME_VITA = re.compile(r"src/vita/(me_|alice_|w1_|game_|combat_visual)")
NONE = re.compile(r"^Register: none, *\S", re.M)


def git(root, *args):
    return subprocess.run(["git", "-C", str(root), *args], capture_output=True, text=True, encoding="utf-8")


def parse(text):
    """Front matter as a dict, sections as a list of (heading, body)."""
    head = re.match(r"---\n(.*?)\n---\n", text, re.S)
    if not head:
        raise ValueError("no front matter")
    meta = {}
    for line in head[1].splitlines():
        key, colon, value = line.partition(":")
        value = re.sub(r"(^|\s+)#.*", "", value).strip()
        if not colon or key in meta:
            raise ValueError(f"bad front matter line: {line}")
        if value.startswith("[") and value.endswith("]"):
            value = [v.strip() for v in value[1:-1].split(",") if v.strip()]
        meta[key] = value
    parts = re.split(r"^## +(.+?) *$", text[head.end():], flags=re.M)
    return meta, list(zip(parts[1::2], (p.strip() for p in parts[2::2])))


def problems(root, path, meta, sections):
    if set(meta) != KEYS:
        return ["front matter keys differ: " + ", ".join(sorted(set(meta) ^ KEYS))]
    out, kind, status = [], meta["kind"], meta["status"]
    for key, allowed in (("kind", KINDS), ("scope", SCOPES), ("status", STATUSES)):
        if meta[key] not in allowed:
            out.append(f"{key} is {meta[key]!r}, not one of {', '.join(allowed)}")
    if not re.fullmatch(rf"{re.escape(str(kind))}-[a-z0-9]+(-[a-z0-9]+)*\.md", path.name):
        out.append("file name is not <kind>-<slug>.md")
    if (kind == "rejected") != (status in ("rejected", "reverted")):
        out.append(f"kind {kind} does not go with status {status}")
    if not meta["title"]:
        out.append("no title")
    for key in ("commits", "files", "games"):
        if not isinstance(meta[key], list):
            out.append(f"{key} is not a [list]")
        # An idea can be studied, or proposed, without any code.
        elif not meta[key] and (key == "games" or status not in ("proposed", "rejected", "reverted")):
            out.append(f"{key} is empty")
        elif key == "files":
            out += [f"no such file: {f}" for f in meta[key] if not (root / f).is_file()]
        elif key == "commits":
            out += [f"no such commit: {c}" for c in meta[key]
                    if git(root, "cat-file", "-e", c + "^{commit}").returncode]
    # A rule or a file format is not faster or slower than anything.
    expected = [s for s in SECTIONS if s != "Gain" or kind not in ("rule", "format")]
    found = [name for name, _ in sections]
    if [s for s in found if s != "Gain"] != [s for s in expected if s != "Gain"] or not set(expected) <= set(found):
        out.append("sections are not: " + ", ".join(expected))
    out += [f"section is empty: {name}" for name, body in sections if not body]
    links = [link for _, body in sections for link in re.findall(r"\]\(([^)#:]+)\)", body)]
    out += [f"broken link: {link}" for link in links if not (path.parent / link).exists()]
    gain = dict(sections).get("Gain", "")
    if kind == "perf" and not ("Host" in gain and "Vita" in gain):
        out.append("Gain does not state Host and Vita separately")
    return out


def load(root):
    """Every entry as (file name, meta, sections), and every problem found."""
    entries, errors = [], []
    for path in sorted((root / PLACE).glob("*.md")):
        if path.name == "README.md":
            continue
        try:
            meta, sections = parse(path.read_text(encoding="utf-8"))
            found = problems(root, path, meta, sections)
        except ValueError as error:
            found = [str(error)]
        errors += [f"{PLACE}/{path.name}: {p}" for p in found]
        if not found:
            entries.append((path.name, meta, sections))
    return entries, errors


def index(entries):
    out = ["# Engine register", "",
           "Generated by `python tools/engine_register.py`. Do not edit: change an entry and run it again.", "",
           "Each entry says what was done to the engine, why, how to do it again, and what proves it.",
           "Inside a kind, what any UE3 game can use comes first.", "",
           "| Scope | Meaning |", "|---|---|"]
    out += [f"| {scope} | {meaning} |" for scope, meaning in SCOPES.items()]
    titles = {name[:-3]: meta["title"] for name, meta, _ in entries}
    first = [f"[{titles[slug]}]({slug}.md)" for slug in START if slug in titles]
    if first:
        out += ["", "## Read first for another UE3 game", ""]
        out += [f"{n}. {link}" for n, link in enumerate(first, 1)]
    for kind, heading in KINDS.items():
        rows = sorted((e for e in entries if e[1]["kind"] == kind),
                      key=lambda e: (list(SCOPES).index(e[1]["scope"]), e[1]["title"].lower()))
        if not rows:
            continue
        out += ["", f"## {heading} (`{kind}`, {len(rows)})", "",
                "| Entry | Scope | Status | In one line |", "|---|---|---|---|"]
        for name, meta, sections in rows:
            first = re.split(r"(?<=[.!?])\s", " ".join(sections[0][1].split()), maxsplit=1)[0]
            out.append(f"| [{meta['title']}]({name}) | {meta['scope']} | {meta['status']} | "
                       + first.replace("|", "\\|") + " |")
    return "\n".join(out) + "\n"


def is_engine(path):
    return path.startswith("src/core/") or path.startswith("src/vita/") and not GAME_VITA.match(path)


def unrecorded(root, base, named):
    """Commits since base that change the engine, say nothing about it and that no entry names."""
    log = git(root, "rev-list", "--no-merges", "--reverse", base + "..HEAD")
    if log.returncode:
        return [f"cannot list the commits since {base}: {log.stderr.strip()}"]
    out = []
    for commit in log.stdout.split():
        files = git(root, "diff-tree", "--root", "--no-commit-id", "--name-only", "-r", commit).stdout.splitlines()
        engine = [f for f in files if is_engine(f)]
        entry = any(f.startswith(PLACE + "/") and f != PLACE + "/README.md" for f in files)
        if engine and not entry and not any(commit.startswith(sha) for sha in named):
            subject, _, message = git(root, "log", "-1", "--format=%s%n%B", commit).stdout.partition("\n")
            if not NONE.search(message):
                out.append(f"{commit[:8]} {subject}: changes {engine[0]} but no entry of {PLACE}, "
                           'and does not say "Register: none, <reason>"')
    return out


def main(argv=None, root=ROOT):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", metavar="BASE")
    base = parser.parse_args(argv).check
    entries, errors = load(root)
    readme = root / PLACE / "README.md"
    if base:
        if not errors and (not readme.is_file() or readme.read_text(encoding="utf-8") != index(entries)):
            errors.append(f"{PLACE}/README.md is out of date: run python tools/engine_register.py")
        errors += unrecorded(root, base, {sha for _, meta, _ in entries for sha in meta["commits"]})
    elif not errors:
        readme.write_text(index(entries), encoding="utf-8", newline="\n")
    print("\n".join(errors) if errors else f"engine register: {len(entries)} entries, good")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
