"""Run each planned case alone and keep its output.

    cases.py EXPECTED.tsv WORK PROGRAM_FOLDER...

Outputs go to WORK/cases/<program>/<case>.txt. The first program folder that holds a program is used, and it must be
the program that WORK/tests.json names (relink.py --tests): a program of another commit runs nothing. When the same
program of the same commit runs again, the output of a case that failed before moves to WORK/first-failures: a retry
that passes does not hide it. Notes about another program say nothing about this one: they go, and their names are printed. A case that fails runs once more at the end, with nothing beside it, into WORK/alone: some
runs depend on how fast a streamed level arrives. The gate prints both results and stays red. TEST_JOBS is the number of processes, TEST_TIMEOUT the seconds for one case.
"""
import concurrent.futures
import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from gates import commit, plan  # noqa: E402


def keep_failures(work, tests):
    done, notes, mark = work / "cases", work / "first-failures", work / "cases.commit"
    try:
        before = json.loads(mark.read_text())
    except (OSError, ValueError):  # no run before, or one that noted its commit only
        before = {}
    same = {p for p, sha in tests["programs"].items()
            if before.get("commit") == tests["commit"] and before["programs"].get(p) == sha}
    for path in done.glob("*/*.txt"):
        first = notes / path.parent.name / path.name
        if path.parent.name in same and commit.judge_output(plan.read(path), path.stem) == "FAIL" and not first.exists():
            first.parent.mkdir(parents=True, exist_ok=True)
            path.replace(first)
    for path in sorted(notes.glob("*/*.txt")):
        if path.parent.name not in same:
            print(f"{path.parent.name}/{path.stem}: the first failure was of another program or commit, note removed")
            path.unlink()
    shutil.rmtree(done, ignore_errors=True)
    mark.write_text(json.dumps(tests))


def programs(work, sha, rows, folders):
    """{program: path} of the test programs of this commit. Another program ends the run."""
    tests = json.loads((work / "tests.json").read_text())
    if tests["commit"] != sha:
        sys.exit(f"the test programs are of {tests['commit'][:12]}, the plan is of {sha[:12]}")
    found = {}
    for name in sorted({r["id"].split("/")[1] for r in rows if r["kind"] == "case"}):
        path = next((f / name for f in folders if (f / name).is_file()), None)
        if path and hashlib.sha256(path.read_bytes()).hexdigest() != tests["programs"].get(name):
            sys.exit(f"{path} is not the program that was linked from {sha[:12]}")
        found[name] = path
    return tests, found


def main():
    work, folders = Path(sys.argv[2]), [Path(p) for p in sys.argv[3:]]
    sha, rows = plan.load(sys.argv[1])
    tests, paths = programs(work, sha, rows, folders)
    keep_failures(work, tests)
    limit = float(os.environ.get("TEST_TIMEOUT", 1500))

    def one(row, folder="cases"):
        _, program, case = row["id"].split("/")
        path = paths[program]
        if not path:
            return "no program"
        out = work / folder / program / (case + ".txt")
        out.parent.mkdir(parents=True, exist_ok=True)
        with open(out, "wb") as f:
            try:
                code = subprocess.run([str(path), "--no-skip", case], cwd=folders[-1], stdout=f,
                                      stderr=subprocess.STDOUT, timeout=limit).returncode
            except subprocess.TimeoutExpired:
                code = f"timeout after {limit:.0f} s"
        if code not in (0, 1, 2):
            with open(out, "ab") as f:
                f.write(f"\n    FAIL the program stopped: {code}\nFAIL {case}\n".encode())
        return commit.judge_output(plan.read(out), case)

    count, planned, failed = {}, [r for r in rows if r["kind"] == "case"], []
    shutil.rmtree(work / "alone", ignore_errors=True)
    with concurrent.futures.ThreadPoolExecutor(int(os.environ.get("TEST_JOBS", 2))) as pool:
        for row, result in zip(planned, pool.map(one, planned)):
            count[result] = count.get(result, 0) + 1
            failed += [row] if result == "FAIL" else []
    for row in failed:
        print(row["id"], "FAIL, alone again:", one(row, "alone"))
    print(" ".join(f"{k} {v}" for k, v in sorted(count.items())))


if __name__ == "__main__":
    main()
