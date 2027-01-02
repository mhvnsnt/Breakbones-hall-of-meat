"""Check one run, optionally against a retail run over the same checkpoints."""
import argparse
import csv
import math
import sys
from pathlib import Path


def load(path):
    with path.open(encoding="utf-8", newline="") as file:
        return list(csv.DictReader(file, delimiter="\t"))


def expected(lines, start=None):
    """The checkpoints of a route, or of a run that starts at one of them."""
    points = [s.partition("#")[0].split() for s in lines]
    points = [s for s in points if s[:1] == ["check"]]
    if start:
        points = points[[s[1] for s in points].index(start):]
        # The game does not award it after a resume at the checkpoint before.
        if len(points) > 1 and points[1][3:] == ["resumed"]:
            del points[1]
    return [s[1] for s in points]


def transitions(rows):
    result = []
    for row in rows:
        if row["checkpoint"] and (not result or row["checkpoint"] != result[-1]["checkpoint"]):
            result.append(row)
    return result


def check(rows, expected, reference=None, max_bytes=None):
    if not rows:
        return ["empty run"]
    errors = []
    checkpoints = transitions(rows)
    observed = [r["checkpoint"] for r in checkpoints]
    if observed != expected:
        errors.append(f"checkpoint order {observed}, expected {expected}")
    if rows[-1]["result"] != "pass":
        errors.append(f"no successful end at frame {rows[-1]['frame']}")
    previous = 0
    hz = int(rows[0]["hz"])
    minute = 60*hz
    for row in rows:
        frame = int(row["frame"])
        if hz <= 0 or hz != int(row["hz"]) or frame < previous:
            errors.append(f"invalid simulation clock at {frame}")
        if frame > minute:
            errors.append(f"missing minute at {minute}")
        if frame >= minute and hz > 0:
            minute = (frame//(60*hz)+1)*60*hz
        previous = frame
        for key in ("order_errors", "scripts", "natives", "actions", "streaming"):
            if int(row[key]) != 0:
                errors.append(f"{key}={row[key]} at {frame}")
        for name in ("hull_sinks", "hull_held"):
            if int(row.get(name, -1)) > 0:
                errors.append(f"{name}={row[name]} at {frame}")
        if int(row.get("missing_draws", -1)) > 0:
            errors.append(f"missing_draws={row['missing_draws']} at {frame}")
        if int(row["actors"]) <= 0 or int(row["enemies"]) < 0:
            errors.append(f"missing census at {frame}")
        if int(row["stalled_ms"]) >= 5000:
            errors.append(f"stalled {row['stalled_ms']} ms at {frame}")
        memory = int(row["memory_bytes"])
        if memory <= 0 or (max_bytes is not None and memory > max_bytes):
            errors.append(f"memory {memory} at {frame}")
        if int(row["deaths"]) != int(row["planned"]):
            errors.append(f"unexpected death at {frame}")
    if reference is not None:
        pc = transitions(reference)
        if not reference or reference[-1]["result"] != "pass" or [r["checkpoint"] for r in pc] != expected:
            errors.append("PC reference incomplete")
        for a, b in zip(checkpoints, pc):
            for key in ("actors", "enemies", "doors", "lifts", "deaths"):
                if int(a[key]) != int(b[key]):
                    errors.append(f"{a['checkpoint']} {key} {a[key]} vs PC {b[key]}")
            delta = math.dist([float(a[k]) for k in "xyz"], [float(b[k]) for k in "xyz"])
            if not math.isfinite(delta) or delta > 100:
                errors.append(f"{a['checkpoint']} position delta {delta:.1f}")
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("route", type=Path)
    parser.add_argument("table", type=Path)
    parser.add_argument("--pc", type=Path)
    parser.add_argument("--start")
    parser.add_argument("--max-bytes", type=int)
    args = parser.parse_args()
    points = expected(args.route.read_text(encoding="utf-8").splitlines(), args.start)
    errors = check(load(args.table), points, load(args.pc) if args.pc else None, args.max_bytes)
    for reason in errors:
        print(reason)
    print(f"{len(errors)} failures, PC {'compared' if args.pc else 'not checked'}")
    return int(bool(errors))


if __name__ == "__main__":
    sys.exit(main())
