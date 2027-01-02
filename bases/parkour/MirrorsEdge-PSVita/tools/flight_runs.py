"""Prepare Flight variants or drive independent 60 Hz reference legs via launch.py."""
import argparse
import csv
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROUTE = HERE / "routes" / "flight.route"


def split_route(path):
    legs = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        fields = line.partition("#")[0].split()
        if not fields:
            continue
        if fields[0] == "check":
            name = fields[1]
            if name in legs:
                raise ValueError(f"duplicate checkpoint {name}")
            legs[name] = []
        legs[name].append(line)
    return legs


def write(path, lines):
    path.write_text("\n".join(lines)+"\n", encoding="utf-8", newline="\n")


def variants(out, legs):
    roofs = []
    for name, leg in legs.items():
        roofs.append(leg[0])
        if name == "after_intro_flight":
            roofs.append("wait 600")
        roofs.extend(leg[1:])
    write(out / "roofs.route", roofs)

    # A safe position can leave the player alive. Keep the timeout, and
    # generate each stretch separately so a failure cannot hide later zones.
    hazards = {
        "after_intro_flight": (0, "", ["die 16500 -7600 12000 50 20"]),
        "Office": (2, "", ["die 5800 5700 12381 50 40"]),
        "Office_AfterCS": (3, "climb 8388 5985", ["die 8370 4900 12381 50 45"]),
        "After_Office": (4, "wait 2", ["die 3500 1000 12813 50 25"]),
        "Chase": (5, "run 10817 26743", ["die 11800 27850 3500 100 15"]),
        "Chase_SoftLanding": (6, "wait 2", ["die 12500 28000 3100 50 20"]),
        "Avenue": (7, "barge 10160 50310", ["run 10160 50553 4253 32 3",
                                          "fatal_jump 10160 52100 528 120 12"]),
        "01bPlaza_Tunnels": (8, "run 11341 64560", ["die 11341 66370 350 110 30"]),
    }
    deaths = []
    names = list(legs)
    for i, (name, leg) in enumerate(legs.items()):
        if name not in hazards or i+1 == len(legs):
            deaths.extend(leg)
            continue
        zone, anchor, hazard = hazards[name]
        at = next((j+1 for j, step in enumerate(leg) if step.startswith(anchor)), None)
        if at is None:
            raise ValueError(f"{name} has no approach to its planned hazard")
        steps = leg[:at] + hazard + leg[at:]
        deaths.extend(steps)
        write(out / f"death-E{zone}.route", steps + [legs[names[i+1]][0]])
    write(out / "deaths.route", deaths)


def retail(out, legs, data, only):
    names = list(legs)
    if only and only not in names[:-1]:
        raise ValueError("unknown or final checkpoint")
    missing = 0
    with (out / f"{only or 'reference'}.tsv").open("x", encoding="utf-8", newline="") as file:
        summary = csv.writer(file, delimiter="\t")
        summary.writerow(["from", "to", "attempts", "exit", "reference"])
        for begin, end in zip(names, names[1:]):
            if only and only != begin:
                continue
            path = out / (begin+".route")
            write(path, legs[begin]+[legs[end][0]])
            for attempt in (1, 2):
                trace = out / f"{begin}-{attempt}.csv"
                if trace.exists() or trace.with_suffix(".log").exists():
                    raise FileExistsError(f"choose a new output directory to keep {trace}")
                code = subprocess.call([sys.executable, str(HERE / "pc_oracle" / "launch.py"),
                                        "--data", str(data), "--route", str(path), "--out", str(trace),
                                        "--map", "Escape_p", "--checkpoint", begin, "--hz", "60",
                                        "--timeout", "115"])
                table = Path(str(trace)+".tsv")
                if code == 0 and table.exists():
                    with table.open(encoding="utf-8") as rows:
                        entries = list(csv.DictReader(rows, delimiter="\t"))
                    if entries and entries[-1].get("result") == "pass" and entries[-1].get("checkpoint") == end:
                        break
            else:
                missing += 1
                table = "not checked"
            summary.writerow([begin,end,attempt,code,table])
            file.flush()
    return int(bool(missing))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("--route", type=Path, default=ROUTE)
    parser.add_argument("--retail", type=Path, help="private recorder data directory")
    parser.add_argument("--only", help="record just the leg starting here")
    args = parser.parse_args()
    args.out.mkdir(exist_ok=True, parents=True)
    legs = split_route(args.route)
    if args.retail:
        return retail(args.out, legs, args.retail, args.only)
    variants(args.out, legs)


if __name__ == "__main__":
    sys.exit(main())
