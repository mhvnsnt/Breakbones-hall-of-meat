#!/usr/bin/env python3
"""Refuse a console run whose scenery was drawn without its material or its base texture.

    python tools/scene_materials_check.py boot.log [--zones E0,E2,E3]

Reads the `scene_materials` lines of the boot log. A log without them is refused too. With --zones, each
of these zones must have been counted.
"""
import argparse
from pathlib import Path
import re
import sys

LINE = re.compile(r"scene_materials zone=(\S+) frames=(\d+) draws=(\d+) no_material=(\d+) no_texture=(\d+) first=(.*)")


def check(text, zones=()):
    """The totals per zone, and what is wrong."""
    totals, faults = {}, []
    for zone, *counts, first in LINE.findall(text):
        row = totals.setdefault(zone, [0, 0, 0, 0])
        for i, n in enumerate(counts):
            row[i] += int(n)
        if int(counts[2]) or int(counts[3]):
            faults.append(f"{zone}: {counts[2]} draws without material, {counts[3]} without texture, first {first.strip()}")
    if not totals:
        faults.append("no scene_materials line: this program does not count its draws")
    faults += [f"{z}: never counted" for z in zones if z not in totals]
    faults += [f"{z}: no draw at all" for z, row in totals.items() if row[0] and not row[1]]
    faults += re.findall(r"scene_materials LACK .*", text)
    return totals, faults


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("log", type=Path)
    parser.add_argument("--zones", default="")
    args = parser.parse_args()
    totals, faults = check(args.log.read_text(encoding="utf-8", errors="replace"), [z for z in args.zones.split(",") if z])
    for zone, (frames, draws, material, texture) in sorted(totals.items()):
        print(f"{zone}: {frames} frames, {draws} draws, {material} without material, {texture} without texture")
    for fault in faults[:12]:
        print("REFUSED", fault)
    sys.exit(bool(faults))
