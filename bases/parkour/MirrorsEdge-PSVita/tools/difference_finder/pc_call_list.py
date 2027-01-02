"""List the virtual table entries to count on the PC, so a run tells which hidden functions the game really calls.

    python pc_call_list.py GAME.exe CLASSES.json hidden.tsv --out calls.txt [--package TdGame]

One line per entry: `<entry> <function> <class> <slot>`. A class that inherits a hidden function has the
same address in its own table; each table gets its own counter, so the count names the class of the object.
The recorder (tools/pc_oracle, calls.inl) puts a small counter in front of each entry.
"""
import argparse, csv
from pathlib import Path

from pc_classes import Game


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe", type=Path)
    ap.add_argument("classes", type=Path)
    ap.add_argument("hidden", type=Path)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--package", default="", help="only functions that a class of this package redefines")
    a = ap.parse_args()
    game = Game(a.exe, a.classes)
    with open(a.hidden, encoding="utf-8") as f:
        wanted = {int(r["address"], 16) for r in csv.DictReader(f, delimiter="\t")
                  if r["use"] in ("play", "type") and r["body"] == "real" and (not a.package or r["package"] == a.package)}
    lines, seen = [], set()
    for name, c in game.classes.items():
        for slot, address in enumerate(game.table(name)):
            entry = c["vtable"] + 4 * slot
            if address in wanted and entry not in seen:
                seen.add(entry)
                lines.append(f"{entry:08x} {address:08x} {name[1:]} {slot:#04x}\n")
    a.out.write_text("".join(lines), encoding="utf-8", newline="\n")
    print(f"{len(lines)} entries, {len(wanted)} functions")


if __name__ == "__main__":
    main()
