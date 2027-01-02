#!/usr/bin/env python3
"""Compare staged streaming replays against a capture from another revision.

Run from the repository root with a built GCC/Ninja host tree and the usual
staged replay environment. This only instruments copies in the build tree.
Do not collect timings with the instrumented executable.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from difflib import unified_diff
from pathlib import Path
import shlex
import subprocess
import sys


CASES = (
    ("me_flight_lift_arrival_accounting", [579, 581]),
    ("me_sp01_vita_flight_pope_exit_and_direct_restore", [4198, 4200, 0, 4418, 4420]),
    ("me_flight_story_streams_each_zone_from_the_one_before",
     [96, 98, 393, 395, 423, 425, 1023, 1055, 1057, 1083, 1445, 1447, 1449, 1623, 1625,
      96, 98, 393, 395, 423, 425, 723, 755, 757, 1145, 1147, 1149, 1323, 1325]),
)


def instrument(path):
    code = path.read_text(encoding="utf-8")
    if path.name == "vm.cpp":
        for name in ("call", "call_function"):
            start = code.index(f"void Vm::{name}(")
            at = code.index("    ++stats_.calls;", start)
            code = code[:at] + "    verify::dispatch(self, fn);\n" + code[at:]
    else:
        at = code.index("\n", code.index("streaming->record_arrival("))
        code = (code[:at] + "\n    if (changes.size() > first_change) verify::checkpoint(*this);"
                + code[at:])
    return '#include "stream_identity.h"\n' + code


def build(root, instrument=instrument, stems=("vm", "me_sp01"), directory="stream_identity"):
    here = Path(__file__).resolve().parent
    probe = root / directory
    probe.mkdir(exist_ok=True)
    lines = subprocess.check_output(
        ["ninja", "-C", root, "-t", "commands", "amr_unit_tests"], text=True
    ).splitlines()
    objects = []
    for stem in stems:
        name = f"src/core/{stem}.cpp"
        command, = (shlex.split(line) for line in lines if line.endswith("/" + name))
        source = Path(command[-1])
        copy = probe / source.name
        copy.write_text(instrument(source), encoding="utf-8")
        # Give just this test access to the private VM creation order, package
        # bindings and recycled slot stack. Keep production class layouts intact.
        flags = command[:command.index("-MD")]
        obj = probe / f"{stem}.o"
        subprocess.run([*flags, "-fno-access-control", "-I", source.parent, "-I", here,
                        "-c", copy, "-o", obj], cwd=root, check=True)
        objects.append(obj)
    command, = (line for line in lines if " -o amr_unit_tests " in line)
    link = shlex.split(command.split(" && ")[1])
    link[link.index("-o") + 1] = probe / "capture"
    at = link.index("libamr_core.a")
    subprocess.run([*link[:at], *objects, *link[at:]], cwd=root, check=True)
    return probe / "capture"


def capture(exe):
    rows = []
    # The cases share nothing but the executable, so replay them side by side.
    with ThreadPoolExecutor(len(CASES)) as pool:
        runs = list(pool.map(lambda case: subprocess.run(
            [exe, case[0]], stdout=subprocess.PIPE, text=True, check=True), CASES))
    for (case, frames), run in zip(CASES, runs):
        values = [line for line in run.stdout.splitlines() if line.startswith("identity ")]
        if [int(v.split()[1]) for v in values] != frames:
            raise RuntimeError(f"Unexpected or missing membership ticks in {case}: {values}")
        rows.extend(values)
    return "\n".join(rows) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", type=Path)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--save", type=Path)
    target.add_argument("--compare", type=Path)
    args = parser.parse_args()
    result = capture(build(args.build_dir.resolve()))
    if args.save:
        args.save.write_text(result, encoding="utf-8")
        return 0
    before = args.compare.read_text(encoding="utf-8")
    if before != result:
        sys.stderr.writelines(unified_diff(before.splitlines(True), result.splitlines(True),
                                           str(args.compare), "current"))
        return 1
    print(f"All {len(result.splitlines())} streaming checkpoints match.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
