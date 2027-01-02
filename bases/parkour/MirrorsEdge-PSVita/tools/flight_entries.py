"""Write 20 pad-only variants of the vent of Flight, or report how they entered it.

Every variant stops in the vent at another distance from the first step of the
passage over the lip, so it reaches that step at another place and speed. Five
different drops into the zone take turns. The world is never touched. Run each
file with ME_ROUTE_TICKS=1, then give the tables to --report.
"""
import argparse
import csv
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
ROUTE = HERE / "routes" / "flight.route"
DROP = "run 3500 945 13190 120 4"
CORRIDOR = "run 2850 2140 13283 50 4"
DROPS = [[DROP], ["run 3500 915 13190 120 4"], ["run 3500 975 13190 120 4"],
         ["wait 0.3", DROP], ["run 3560 960 13190 120 4"]]
STOPS = [None, *range(2915, 3150, 13)]


def variants(lines, first, last):
    names = [" ".join(line.split()[:2]) for line in lines]
    lines = lines[names.index(f"check {first}"):names.index(f"check {last}")+1]
    if lines.count(CORRIDOR) != 1 or lines.count(DROP) > 1:
        raise ValueError("the route has no single approach to the vent")
    for i, stop in enumerate(STOPS):
        run_up = [f"run {stop} 2140 13283 50 4", "wait 0.4"] if stop else []
        out = []
        for line in lines:
            out += DROPS[i % len(DROPS)] if line == DROP else run_up + [line] if line == CORRIDOR else [line]
        yield f"entry-{i:02}", out


def report(tables):
    failed = 0
    print("| Entry | Drop x, y | Speed | Lens | Corridor x | Speed | Result |\n| --- | --- | ---: | ---: | ---: | ---: | --- |")
    lips = []
    for table in tables:
        with open(table, encoding="utf-8", newline="") as file:
            result = list(csv.DictReader(file, delimiter="\t"))[-1]
        with open(str(table)+".ticks.csv", encoding="utf-8", newline="") as file:
            ticks = list(csv.DictReader(file))
        drop = next((r for r in ticks if r["zone"] == "4"), None)
        lip = previous = None
        for r in ticks:
            # The step after CORRIDOR starts within its radius.
            if (previous and r["zone"] == "4" and r["tick"] != previous["tick"] and
                    abs(float(r["loc_x"])-2850) < 51 and abs(float(r["loc_z"])-13277) < 1 and float(r["vel_x"]) < 0):
                lip = r
                break
            previous = r
        good = result["result"] == "pass"
        failed += not good
        if lip:
            lips.append(float(lip["loc_x"]))
        def cell(row, *names):
            return ", ".join(f"{float(row[n]):.1f}" for n in names) if row else "-"
        def speed(row):
            return f"{(float(row['vel_x'])**2+float(row['vel_y'])**2)**.5:.0f}" if row else "-"
        print(f"| {Path(table).stem} | {cell(drop,'loc_x','loc_y')} | {speed(drop)} | {cell(lip,'fov')} | "
              f"{cell(lip,'loc_x')} | {speed(lip)} | {'pass' if good else 'line '+result['line']} f{result['frame']} |")
    if lips:
        print(f"\n{len(tables)-failed} of {len(tables)} pass, corridor x {min(lips):.1f} to {max(lips):.1f}")
    return int(bool(failed))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out", type=Path, nargs="+", help="output directory, or the tables with --report")
    parser.add_argument("--route", type=Path, default=ROUTE)
    parser.add_argument("--first", default="Office_AfterCS", help="checkpoint of the start")
    parser.add_argument("--last", default="Chase", help="checkpoint of the end")
    parser.add_argument("--report", action="store_true")
    args = parser.parse_args()
    if args.report:
        return report(args.out)
    out = args.out[0]
    out.mkdir(parents=True, exist_ok=True)
    for name, lines in variants(args.route.read_text(encoding="utf-8").splitlines(), args.first, args.last):
        (out / f"{name}.route").write_text("\n".join(lines)+"\n", encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
