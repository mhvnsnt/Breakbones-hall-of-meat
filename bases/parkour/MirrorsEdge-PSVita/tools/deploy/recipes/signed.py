"""Bodies and collision files are made for one exact program. Take none from another build.

    signed.py note HOST STAGE SINCE    the last line of cook.sh: which collision files this cook made, into STAGE/collision.made
    signed.py check HOST STAGE OUT     in presence.sh: every file of the package belongs to the program in HOST

An .amb file and each row of an alc3.sources hold the revision of the program, and the game refuses another one. An .alc file holds only
the hashes of its packages and the name of the algorithm: the game takes a file of an older cook when that name did not change. So the
cook notes the hashes of the ones it made (newer than SINCE, a file that it wrote at its start), and the package may hold no other.
"""
import collections
import hashlib
import re
import sys
from pathlib import Path


def digest(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def revision(host):
    return re.search(r'AMR_COLLISION_REVISION "([0-9a-f]{64})"', (host / "generated/collision_revision.h").read_text())[1]


def note(host, stage, since):
    start = since.stat().st_mtime_ns
    made = sorted({digest(p) for p in stage.rglob("*.alc") if p.is_file() and p.stat().st_mtime_ns >= start})
    if not made:
        raise SystemExit("this cook made no collision file")
    (stage / "collision.made").write_text("\n".join([revision(host), *made]) + "\n")
    print(f"collision: {len(made)} files made")


def check(host, stage, out):
    """The files that do not belong to this program, each with its reason."""
    rev, count = revision(host), collections.Counter()
    noted = stage / "collision.made"
    first, *made = noted.read_text().split() if noted.is_file() else [""]
    if first != rev:
        yield "collision.made is not of this program: cook again"
    indexed = set()
    for p in sorted(out.rglob("*")):
        if p.suffix == ".amb":
            count["bodies"] += 1
            with open(p, "rb") as f:
                head = f.read(136)
            if head[:4] != b"AMB1" or head[8:72] != rev.encode():
                yield f"{p.relative_to(out)}: the bodies are of another program"
        elif p.name == "alc3.sources":
            count["indices"] += 1
            indexed.add(p.parent)
            lines = p.read_text().splitlines()
            header = lines.pop(0) if lines and lines[0][:1] == "@" else "@" + rev
            if not lines or header != "@" + rev or any(
                    hashlib.sha256(("ME-ALC-SAMPLES-1:" + rev + row[:128]).encode()).hexdigest() != row[128:] for row in lines):
                yield f"{p.relative_to(out)}: signed by another program"
        elif p.suffix == ".alc":
            count["collision"] += 1
            if digest(p) not in made:
                yield f"{p.relative_to(out)}: not made by this cook"
    for p in sorted({p.parent for p in out.rglob("*.alc")}):
        if not indexed & {p, p.parent}:
            yield f"{p.relative_to(out)}: no alc3.sources for its collision"
    for kind in ("bodies", "indices", "collision"):
        if not count[kind]:
            yield f"no {kind} at all"


def main(argv):
    if len(argv) != 5 or argv[1] not in ("note", "check"):
        print(__doc__, file=sys.stderr)
        return 2
    paths = [Path(p) for p in argv[2:]]
    if argv[1] == "note":
        return note(*paths)
    red = list(check(*paths))
    for line in red[:20]:
        print("RED    ", line)
    print(f"signed files: {len(red)} wrong, program {revision(paths[0])[:12]}")
    return 1 if red else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
