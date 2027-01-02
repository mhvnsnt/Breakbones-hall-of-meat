"""Compare the world after a forced death or restart with the world after an ordinary restart at the same checkpoint.

world_after_break.py REFERENCE.world... -- RUN.world...
The files come from me_auto_player with ME_ROUTE_BREAK. Each picture of a run is compared with the picture of the same
moment and checkpoint of a reference. Exit code 1 when a picture differs, when it has no reference, or when a run never
lets the player go although its reference does. Numbered actors that the game made (Name_12) are compared as a group.
"""
import re
import sys
from collections import Counter


def pictures(path):
    found = {}
    for line in open(path, encoding="utf-8", errors="replace"):
        frame, moment, kind, rest = line.rstrip("\n").split(" ", 3)
        if kind == "player":
            now = found[moment, re.search(r"checkpoint=(\S*)", rest)[1]] = Counter()
        if kind == "actor" and re.match(r"(Transient|\S*TheWorld\.PersistentLevel\.Td\w+)", rest):
            rest = re.sub(r"_\d+ hidden", " hidden", rest)
        now[kind + " " + rest] += 1
    return found


def main(args):
    if "--" not in args:
        sys.exit(__doc__)
    cut = args.index("--")
    references = {}
    for path in args[:cut]:
        for key, rows in pictures(path).items():
            references.setdefault(key, (path, rows))
    bad = 0
    for path in args[cut + 1:]:
        seen = pictures(path)
        if not seen:
            print(f"{path}: no picture, she never came back")
            bad += 1
        for (moment, checkpoint), rows in seen.items():
            if (moment, checkpoint) not in references:
                print(f"{path}: no reference for {moment} at {checkpoint}")
                bad += 1
                continue
            other = references[moment, checkpoint][1]
            more, less = rows - other, other - rows
            print(f"{path}: {moment} at {checkpoint}: {sum(rows.values())} rows, {sum(more.values())} only here, {sum(less.values())} missing")
            bad += bool(more or less)
            for sign, part in (("+", more), ("-", less)):
                for row in list(part)[:6]:
                    print(f"  {sign} {row}")
        last = [checkpoint for moment, checkpoint in seen if moment == "respawn"]
        if last and ("free", last[-1]) in references and not any(moment == "free" for moment, _ in seen):
            print(f"{path}: the script never lets her go after {last[-1]}")
            bad += 1
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
