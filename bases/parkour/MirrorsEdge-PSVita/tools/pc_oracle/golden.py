"""Trim a PC trace to what the regression test compares.

    python golden.py <pc trace.csv> ../../tests/golden/pc_oracle/<tape name>.csv

Only feed it traces recorded from the PC game, never one of ours. The file
name must match the tape in tapes/.
"""
import csv, sys

KEEP = "label tick loc_x loc_y loc_z vel_x vel_y vel_z physics move_state".split()

source, target = sys.argv[1:3]
rows = list(csv.DictReader(open(source, newline="", encoding="utf-8")))
# Only the recorder counts native calls; our own traces leave the column empty.
if not rows or not rows[0].get("n_perform"):
    sys.exit(f"{source} is not a PC recording")
with open(target, "w", newline="\n", encoding="utf-8") as out:
    out.write(",".join(KEEP) + "\n")
    for row in rows:
        out.write(",".join(row[k] for k in KEEP) + "\n")
print(f"{target}: {len(rows)} ticks")
