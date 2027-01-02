#!/usr/bin/env python3
"""Two gates of a package against the card it goes to. Nothing here is of one game.

    python lineage.py CONFIG.json COMMIT [REPO]     both gates for a commit of REPO, without a build

Lineage: a package that is green by itself can still lack work that the player has already. The card file (config key
"card", written by install.py after an install) names the commit of the release on the card. Every commit of it that
the new one does not hold, neither itself nor as an equal patch, is red until accepted-lineage.tsv names it with a reason.

Switches: a program does not complain about a .flag file that it never reads. Every switch that the configuration
("switches", the pack step) or the packed files put on the card must be a name that the sources under src/ read.
"""
import json
import re
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gates.verdict import Verdict  # noqa: E402

ACCEPTED = "tools/gates/accepted-lineage.tsv"
TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)+\'', re.S)
LITERAL = re.compile(r'"/?([\w./-]*\.flag)"')
JOINED = re.compile(r'(\w+) \+ "\.flag"')  # a name that the program puts together
PACKED = re.compile(r"\$\{?(?:OUT|O)\}?\"?/([\w./-]+\.flag)")


def git(repo, *args):
    done = subprocess.run(["git", "-C", str(repo), *args], capture_output=True, text=True, encoding="utf-8")
    if done.returncode:
        raise ValueError(done.stderr.strip()[:200] or "git " + args[0] + " failed")
    return done.stdout


def missing(repo, new, card):
    """[(sha, subject)] of the card's release without an equal patch in the new commit, and the merges with own lines."""
    log = git(repo, "log", "--no-merges", "--cherry-pick", "--right-only", "--format=%H%x09%s", f"{new}...{card}")
    merges = [m for m in git(repo, "rev-list", "--merges", f"{new}..{card}").split()
              if git(repo, "diff-tree", "--cc", "--no-commit-id", "--name-only", "-r", m).strip()]
    return [tuple(line.split("\t", 1)) for line in log.splitlines()], merges


def accepted(src):
    """{sha: reason} of the commits that may stay behind."""
    path, rows = Path(src) / ACCEPTED, {}
    for line in path.read_text(encoding="utf-8").splitlines() if path.is_file() else []:
        if line.strip() and not line.startswith("#"):
            sha, _, reason = line.partition("\t")
            rows[sha.strip()] = reason.strip()
    return rows


def check_lineage(config, repo, commit, src, verdict):
    path = Path(config["card"]).expanduser()
    try:
        card = json.loads(path.read_text(encoding="utf-8"))["commit"]
        lost, merges = missing(repo, commit, git(repo, "rev-parse", "--verify", (card or "none") + "^{commit}").strip())
    except (OSError, ValueError, KeyError, TypeError) as e:
        return verdict.red("card-unknown", path.name, f"nothing says which release is on the card: {e}")
    allowed = accepted(src)
    for sha, subject in lost:
        if allowed.get(sha):
            verdict.grey("left-behind", sha[:12], allowed[sha])
        else:
            verdict.red("lineage", sha[:12], f"on the card and not in this commit: {subject}"
                        + (" (accepted without a reason)" if sha in allowed else ""))
    for sha in merges:  # mostly two sides that met in one place; the patches themselves are compared above
        verdict.grey("merge-with-own-lines", sha[:12], "a merge of the card's release that wrote lines itself")
    if "lineage" not in verdict.reds:
        verdict.green("lineage")


def read_switches(src):
    """(names that the sources read, patterns of names that they put together, places that cannot be read)."""
    names, patterns, unclear = set(), [], []
    for path in sorted(p for p in (Path(src) / "src").rglob("*") if p.suffix in (".cpp", ".h", ".c", ".hpp")):
        text = path.read_text(encoding="utf-8", errors="replace")
        if ".flag\"" not in text:
            continue
        text = TOKEN.sub(lambda m: " " if m[0].startswith("/") else m[0], text)
        names.update(n for n in LITERAL.findall(text) if n != ".flag")
        for found in JOINED.finditer(text):
            made = re.findall(rf'\b{found[1]} = "([\w-]+)" \+ std::to_string\(', text[:found.start()])
            if made:
                patterns.append(re.escape(made[-1]) + r"\d+\.flag")
            else:
                unclear.append(f"{path.name}: {found[0]}")
    return names, patterns, unclear


def check_switches(config, src, files, verdict):
    names, patterns, unclear = read_switches(src)
    asked = {name: "the switches of the configuration" for name in config.get("switches", {})}
    asked.update((name, "the pack step") for name in PACKED.findall(config.get("pack", "")))
    asked.update((name, "the package") for name in files if name.endswith(".flag"))
    for place in unclear:
        verdict.grey("switch-unclear", place, "a switch whose name this gate cannot read")
    for name, origin in sorted(asked.items()):
        # A switch of one zone folder: the program puts the folder before a fixed name.
        if name in names or "/" in name and name.rpartition("/")[2] in names or any(re.fullmatch(p, name) for p in patterns):
            verdict.green("switch")
        else:
            verdict.red("switch-unknown", name, f"from {origin}, and no source of this commit reads it")


def check(config, game, repo, commit, src, files=()):
    verdict = Verdict()
    if "card" in config:
        check_lineage(config, repo, commit, src, verdict)
    elif game.get("card"):
        verdict.red("card-unknown", "config", "the configuration names no card file")
    check_switches(config, src, files, verdict)
    return verdict


def main():
    config = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
    repo = sys.argv[3] if len(sys.argv) > 3 else config["repo"]
    commit = git(repo, "rev-parse", "--verify", sys.argv[2] + "^{commit}").strip()
    with tempfile.TemporaryDirectory() as folder:
        archive = Path(folder) / "src.tar"
        git(repo, "archive", "-o", str(archive), commit, "src", *(["tools/gates"] if git(repo, "ls-tree", commit, ACCEPTED) else []),
            *([config["game"]] if config.get("game") else []))
        with tarfile.open(archive) as tar:
            tar.extractall(folder, filter="data")
        game = json.loads((Path(folder) / config["game"]).read_text(encoding="utf-8")) if config.get("game") else {}
        verdict = check(config, game, repo, commit, folder)
    verdict.show()
    return verdict.code


if __name__ == "__main__":
    sys.exit(main())
