#!/usr/bin/env python3
"""Check that MirrorsEdge-PSVita and VitaUE3 hold the same engine.

    python tools/repo_sync.py OTHER_REPO [--ours REF] [--theirs REF]

Compares the git blobs of src, shaders, tools, tests, contracts and the build file, without a
checkout. A file that differs or exists on one side only is red. Exit code 1 when anything is.
"""
import argparse
import subprocess
import sys
from pathlib import Path

SHARED = ("src/", "shaders/", "tools/", "tests/", "contracts/", "third_party/", "docs/", "CMakeLists.txt")


def tree(repo, ref):
    rows = subprocess.run(["git", "-C", str(repo), "ls-tree", "-r", ref], check=True, capture_output=True,
                          text=True, encoding="utf-8").stdout.splitlines()
    cells = (row.split("\t", 1) for row in rows)
    return {path: meta.split()[2] for meta, path in cells if path.startswith(SHARED)}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("other", type=Path)
    parser.add_argument("--ours", default="origin/main")
    parser.add_argument("--theirs", default="origin/main")
    a = parser.parse_args()
    ours, theirs = tree(Path(__file__).resolve().parents[1], a.ours), tree(a.other, a.theirs)
    red = 0
    for path in sorted(ours.keys() | theirs.keys()):
        if ours.get(path) != theirs.get(path):
            red += 1
            print("differs" if path in ours and path in theirs else "only here" if path in ours else "only there", path)
    print(f"{len(ours)} files here, {len(theirs)} there, {red} red")
    return bool(red)


if __name__ == "__main__":
    sys.exit(main())
