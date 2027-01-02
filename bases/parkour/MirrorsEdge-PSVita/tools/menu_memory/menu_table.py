"""menu_table.py RUN STOPS TABLE HEAP_MIB STATIC_BYTES REFERENCE [CHAPTER_PLAY]: the memory that is left on the console in each part of Flight.

RUN           on.out, on.err, on.exit, on.tsv and on.tsv.live.tsv of ONE play with the real menus, from menu_memory.sh
STATIC_BYTES  what the program holds outside the heap more than the program of the reference
REFERENCE     per part: the most bytes that a console play held, and the most that the same release held on the host

most of a part = the highest heap of all its ticks, loading included, + the dearest page of the menus that a stop in it opened
left = heap - console of the reference - 0.844 x (most of the part - host of the reference) - STATIC_BYTES
Nothing is taken off between two plays of the package, so it does not matter where a level is in its loading at a stop.
CHAPTER_PLAY  RUN is a folder of tools/chapter_play.py --menus, for a chapter that no console has played. Its folders pages*
              are the plays that open the pause. Each may stop early, and a part without a pause gets the dearest pages. The parts
              are not in the reference: each one gets the most that a part of the reference holds on the console beyond
              0.844 x its host bytes.
Red under 8 MB, and when a number is missing. MB are 1,000,000 bytes.
"""
import csv
import sys
from pathlib import Path

FACTOR = 0.844  # docs/FLIGHT_HEAP.md: bytes of the console for one byte of the host
FLOOR = 8.0


def rows(path):
    if not path.is_file():
        return []
    with open(path, encoding="utf-8", newline="") as f:
        return list(csv.DictReader((line for line in f if not line.startswith("#")), delimiter="\t"))


def pauses(path):
    """{tick: [(moment, bytes), ...]} in the order of the play."""
    stops = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        row = line.split("\t")
        if row[0] == "pause" and len(row) == 4:
            stops.setdefault(int(row[1]), []).append((row[2], int(row[3])))
    return stops


def part_at(table, tick):
    found = None
    for row in table:
        if int(row["frame"]) <= tick:
            found = row["checkpoint"]
    return found


def measure(run, stops):
    """({part: (samples, most bytes)}, {part: dearest pages in bytes}, refused ticks, stops with pages, [faults])"""
    red = []
    code = (run / "on.exit").read_text().strip() if (run / "on.exit").is_file() else "none"
    route = rows(run / "on.tsv")
    end = route[-1] if route else {}
    if (run / "play.tsv").is_file():
        route, code, end = rows(run / "play.tsv"), "0", dict(result="pass", checkpoint="Plaza")  # judged by chapter_play.py
    if code != "0" or (end.get("result"), end.get("checkpoint")) != ("pass", "Plaza"):
        error = (run / "on.err").read_text(encoding="utf-8", errors="replace").strip().splitlines() if (run / "on.err").is_file() else []
        why = f": {error[-1]}" if error and code != "0" else ""
        return {}, {}, [], 0, [f"the play ended with exit {code} at {end.get('checkpoint') or 'no place'} with {end.get('result') or 'no result'}, not with pass at Plaza{why}"]
    held, opened = {}, 0
    table = run / ("play.tsv" if (run / "play.tsv").is_file() else "on.tsv")
    for row in rows(Path(str(table) + ".live.tsv")):  # a part that is entered twice has two rows
        n, most = held.get(row["checkpoint"], (0, 0))
        held[row["checkpoint"]] = n + int(row["samples"]), max(most, int(row["most_bytes"]))
    if not held:
        red.append("the program wrote no heap per tick: it is older than this gate")
    pages, refused, apart = {}, [], sorted(run.glob("pages*")) if table.name == "play.tsv" else []
    seen, where = pauses(run / ("play.out" if table.name == "play.tsv" else "on.out")) if not apart else {}, {}
    for folder in apart:  # each opens the pause at other stops, on its own way through the chapter
        there = pauses(folder / "play.out")
        seen.update(there)
        where.update(dict.fromkeys(there, rows(folder / "play.tsv")))
    for tick in stops:
        at = seen.get(tick)
        if not at and apart:
            continue
        if not at:
            red.append(f"no figure at tick {tick}")
        elif at[-1][0] == "refused":
            refused.append(tick)
        elif len(at) < 3:
            red.append(f"tick {tick}: the pause has no pages")
        else:
            part = part_at(where.get(tick, route), tick)
            opened += 1
            pages[part] = max(pages.get(part, 0), max(b for _, b in at) - at[0][1])
    if not pages:
        red.append("the pause never opened")
    return held, pages, refused, opened, red


def left(held, page, console, host, heap, static):
    """(bytes of the console that this package holds in the part, bytes left)"""
    holds = console + FACTOR * (held + page - host) + static
    return holds, heap - holds


def main(run, stops, table, heap_mib, static, reference, unmeasured=""):
    held, pages, refused, opened, red = measure(Path(run), [int(s) for s in stops.split(",")])
    known = {r["part"]: (int(r["console_bytes"]), int(r["host_bytes"])) for r in rows(Path(reference))}
    if unmeasured and known:
        beyond = round(max(console - FACTOR * host for console, host in known.values()))
        known = dict.fromkeys(held, (beyond, 0))
        print(f"no console play of this chapter: each part gets {beyond / 1e6:.2f} MB beyond {FACTOR} x its host bytes, the most of the reference")
    if not red:
        red += [f"the reference has no part {p}" for p in held if p not in known]
        red += [f"the play has no part {p}" for p in known if p not in held]
    if red:
        print(*("RED: " + r for r in red), sep="\n")
        return 1
    heap, dearest, lines = int(heap_mib) * 1048576, max(pages.values()), []
    for part, (samples, most) in held.items():
        page = pages.get(part, dearest)
        holds, free = left(most, page, *known[part], heap, int(static))
        lines.append((part, samples, most, page, *known[part], round(holds), round(free)))
    with open(table, "w", encoding="utf-8", newline="\n") as f:
        print("part", "ticks", "host_most", "host_dearest_page", "reference_console", "reference_host", "console_most", "console_left", sep="\t", file=f)
        for line in lines:
            print(*line, sep="\t", file=f)
    print("part                     host most   pages   console most   left, MB (COMPUTED)")
    for part, _, most, page, _, _, holds, free in lines:
        note = "   RED" if free < FLOOR * 1e6 else ""
        print(f"{part:<24} {most / 1e6:9.2f} {page / 1e6:7.2f} {holds / 1e6:14.2f} {free / 1e6:7.2f}{note}{'' if part in pages else '   no pause opened here, dearest pages taken'}")
    if refused:
        print(f"the pause was refused at the ticks {refused}")
    part, *_, free = min(lines, key=lambda x: x[-1])
    print(f"MEASURED on the host: one play of this package, the heap at each of {sum(x[1] for x in lines)} ticks and with each page open at {opened} stops")
    print("MEASURED before: the reference, one play on the console and the same release on the host")
    print(f"COMPUTED: left = heap {heap / 1e6:.1f} MB - console of the reference - {FACTOR} x (host most + pages - host of the reference) - static {int(static) / 1e6:.2f} MB")
    print("NOT INCLUDED: holes in the heap; the largest free block is smaller than the free memory")
    print(f"{'RED' if free < FLOOR * 1e6 else 'GREEN'}: lowest {free / 1e6:.2f} MB free, {part}; the limit is {FLOOR:g} MB; table {table}")
    return 1 if free < FLOOR * 1e6 else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
