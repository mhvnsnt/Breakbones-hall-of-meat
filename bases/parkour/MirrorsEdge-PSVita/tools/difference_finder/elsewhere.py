"""Find work on a topic that waits on another branch.

    python elsewhere.py [--days 14] [--base HEAD]

For each topic: the names in its keys that no file under src or tools of the base has, and the branch
tips that have them. A topic with a hit is not free to give to somebody. Same tips are read once.
"""
import argparse, subprocess, time
from concurrent.futures import ThreadPoolExecutor
from collections import defaultdict
from pathlib import Path

import rank

SKIP = {"Tick", "TickSpecial", "Activated", "TickMove", "UpdateOp"}


def git(*args):
    r = subprocess.run(["git", "-C", str(Path(__file__).parent), *args], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode > 1 or r.stderr:  # 1: grep found nothing
        raise SystemExit(f"git {args[0]}: {r.stderr[:300]}")
    return r.stdout


def names(topic):
    for key in topic["keys"].split():
        kind, name = key.split(":", 1)
        if kind in ("class", "kin", "action"):
            yield name
        elif kind in ("native", "hidden"):
            cls, function = name.split(".")
            yield f"{cls}.{function}" if function in SKIP else function if not function.startswith("vf_") else cls


def found(tree, words):
    """Which words stand in src or tools of the tree, the register itself left out."""
    args = [a for w in words for a in ("-e", w)]
    text = git("grep", "-h", "-o", "-w", "-F", *args, tree, "--", ":(top)src", ":(top)tools", ":(top,exclude)tools/difference_finder")
    return {line.strip() for line in text.splitlines()}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--days", type=float, default=14)
    ap.add_argument("--base", default="HEAD")
    a = ap.parse_args()
    topics = rank.table(rank.HERE / "topics.tsv")
    words = {w for t in topics for w in names(t)}
    new = words - found(a.base, words)
    tips = defaultdict(list)
    for line in git("for-each-ref", "--format=%(committerdate:unix) %(objectname) %(refname:short)", "refs/heads").splitlines():
        when, sha, ref = line.split(" ", 2)
        if time.time() - int(when) < a.days * 86400:
            tips[sha].append(ref)
    where = defaultdict(set)
    with ThreadPoolExecutor(2) as pool:
        for refs, hits in zip(tips.values(), pool.map(lambda sha: found(sha, new), tips)):
            for w in hits:
                where[w].add(refs[0])
    for t in topics:
        hits = {w: where[w] for w in names(t) if w in where}
        if hits:
            print(f"{t['topic']} ({t['state']}): " + "; ".join(f"{w} on {', '.join(sorted(b)[:4])}{' ...' if len(b) > 4 else ''}" for w, b in hits.items()))
    print(len(tips), "tips read,", len(new), "names that the base does not have")


if __name__ == "__main__":
    main()
