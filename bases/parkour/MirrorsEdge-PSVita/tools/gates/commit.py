"""Gate of one built commit: what ran is what was planned, and nothing passed by not running."""
import csv
import datetime
import json
import re
from pathlib import Path

from . import plan
from .verdict import Verdict

KNOWN_DAYS = 7
OUTSIDE = re.compile(r"(?:~|\$\{?HOME\}?|/home/\w[\w.-]*|/mnt/\w|(?<![\w$}/.\"'*])/(?:tmp|opt|usr|srv|data))/[\w./*?{},$-]*")


def judge_output(text, case):
    """PASS, PARTIAL, SKIP, FAIL or ABSENT, from what the test program printed for this very case.

    With --no-skip the program calls a skipped case FAIL, without the line of a failed check."""
    block, seen = [], None
    for line in text.replace("\r\n", "\n").split("\n"):
        end = re.match(r"(PASS|PARTIAL|SKIP|FAIL) (\w+)$", line)
        if not end:
            block.append(line)
            continue
        if end[2] == case:
            seen = end[1], block
        block = []
    if not seen:
        return "ABSENT" if re.search(r"^0 cases,", text, re.M) else "FAIL"
    result, block = seen
    if result == "FAIL" and not any(re.match(r"\s+FAIL ", line) for line in block):
        return "SKIP"  # no check failed: all or a part of the case did not run
    return result


def reason(text):
    found = re.search(r"^\s+(?:SKIP|FAIL)[: ].*", text, re.M)
    return found[0].strip()[:160] if found else "it stopped without a result"


def known_failures(path, today, verdict):
    """{case: row}. An entry needs its first day, and after a week also its last one."""
    known = {}
    for line in plan.read(path).split("\n"):
        if not line.strip() or line.startswith(("#", "case\t")):
            continue
        case, since, until, why = (line.split("\t") + ["", "", ""])[:4]
        try:
            first = datetime.date.fromisoformat(since)
            last = datetime.date.fromisoformat(until) if until else None
        except ValueError:
            verdict.red("known-undated", line.split()[0], "a known failure needs the day it was accepted")
            continue
        if last and today > last:
            verdict.red("known-expired", case, f"accepted until {last}")
        elif not last and (today - first).days > KNOWN_DAYS:
            verdict.red("known-expired", case, f"accepted on {first}, no end date")
        else:
            known[case] = why, (today - first).days
    return known


def out_of_scope(game, bodies, verdict):
    """Cases that do not apply to this game: listed one by one, each with its reason and the input that it lacks.
    The prefix accepts nothing. It only refuses an entry whose input belongs to this game."""
    prefix, found = game.get("other_game_prefix", "\0"), {}
    for case, entry in game.get("other_game", {}).items():
        name, why = entry["needs"], entry["why"].strip()
        body = next((b for (_, c), b in bodies.items() if c == case), "")
        if why and name.startswith(prefix) and f'getenv("{name}")' in body:
            found[case] = f"{why} ({name})"
        else:
            verdict.red("scope", case, f"no reason, or the case does not read {name} of another game")
    return found


def outputs(work, game):
    """{(program, case): (result, reason)} from the raw outputs. A work folder of before this gate has one folder."""
    found, folder = {}, work / "cases"
    if folder.is_dir():
        for path in folder.glob("*/*.txt"):
            text = plan.read(path)
            found[path.parent.name, path.stem] = judge_output(text, path.stem), reason(text)
        return found
    for path in (work / "retail").glob("*.txt"):
        text = plan.read(path)
        found[next(iter(game["programs"])), path.stem] = judge_output(text, path.stem), reason(text)
    return found


def check_cases(work, rows, bodies, game, known, verdict):
    done = outputs(work, game)
    planned = [r["id"].split("/")[1:] for r in rows if r["kind"] == "case"]
    results = {}
    for program, case in planned:
        results.setdefault(case, []).append(done.get((program, case), ("ABSENT", f"never ran in {program}")))
    scope = out_of_scope(game, bodies, verdict)
    for case, runs in sorted(results.items()):
        kinds = {kind for kind, _ in runs}
        why = "; ".join(sorted({w for kind, w in runs if kind != "PASS"}))
        if case in scope and kinds <= {"SKIP", "FAIL"}:  # a case may fail, not skip, without its input
            verdict.grey("does-not-apply", case, scope[case])
        elif "FAIL" in kinds:
            again = [plan.read(p) for p in sorted((work / "alone").glob(f"*/{case}.txt"))]
            for text in again:  # printed, never a pardon
                why += f"; alone again: {judge_output(text, case)}" + ("" if judge_output(text, case) == "PASS" else f", {reason(text)}")
            if case in known:
                verdict.grey("known-failure", case, f"{known[case][0]} ({known[case][1]} days)")
            else:
                verdict.red("case-fails", case, why)
        elif kinds != {"PASS"}:
            code = next(k for k in ("ABSENT", "SKIP", "PARTIAL") if k in kinds)
            verdict.red("case-" + code.lower(), case, why)
        else:
            verdict.green("case")
            if case in known:
                verdict.grey("known-but-green", case, "remove it from the known failures")
    for program, case in sorted(set(done) - {tuple(p) for p in planned}):
        if done[program, case][0] != "ABSENT" and case not in results:
            verdict.red("case-unplanned", case, program)
    for path in sorted((work / "first-failures").glob("*/*.txt")):
        if path.stem in known:
            continue
        verdict.red("case-failed-before", path.stem, "a second run does not remove the first failure: " +
                    reason(plan.read(path)))
    return results


def check_public(work, scripts, results, verdict):
    """The run without game data. Its skips only count when the same case passed with the data."""
    text = scripts.get("units.sh", "")
    calls = [line for line in text.split("\n") if "unit_tests" in line and not line.lstrip().startswith("#")]
    if not calls or any("--no-skip" not in line for line in calls):
        verdict.red("units-no-skip", "units.sh", "the run without game data hides its skips")
    path = work / "units.txt"
    log = plan.read(path if path.is_file() else work / "logs/units.log")
    total = re.search(r"^(\d+) cases, .* (\d+) skipped$", log, re.M)
    if not total:
        verdict.red("units-cut", "units.sh", "the run did not reach its end")
        return
    names = re.findall(r"^(?:PASS|PARTIAL|SKIP|FAIL) (\w+)$", log, re.M)
    if len(names) != int(total[1]):
        verdict.red("units-unnamed", "units.sh", f"{total[1]} cases, {total[2]} skipped, {len(names)} named in the log")
        return
    for case in names:
        result = judge_output(log, case)
        if result == "FAIL":
            verdict.red("units-fail", case)
        elif result == "PASS" or {k for k, _ in results.get(case, [])} == {"PASS"}:
            verdict.green("units")
        # A case that did not pass with the data either is already red or grey above.


def check_images(work, rows, verdict):
    seen, bad = {}, {}
    for path in sorted(work.glob("image*.tsv")):
        for r in csv.DictReader(plan.read(path).splitlines(), delimiter="\t"):
            if r["camera"].startswith("#") or r.get("state") is None:
                continue
            seen[r["camera"]] = seen.get(r["camera"], 0) + 1
            if r["state"].strip() == "RED":
                bad.setdefault(r["camera"], []).append(r["material"])
    for r in rows:
        if r["kind"] != "image":
            continue
        camera = r["id"].rsplit("/", 1)[1]
        if camera not in seen:
            verdict.red("image-absent", r["id"], "this camera was not compared with the PC")
        elif camera in bad:
            verdict.red("image-red", r["id"], ", ".join(bad[camera][:4]))
        else:
            verdict.green("image")


def outside(text, inside, declared):
    """Paths of a recipe that are neither in the work folder nor declared."""
    for line in text.replace("\r\n", "\n").split("\n"):
        code = re.sub(r"(^|\s)#.*", "", line)
        for path in OUTSIDE.findall(code):
            if not any(path == p or path.startswith(p.rstrip("/") + "/") for p in (*inside, *declared)):
                yield path


def recipe(config, src, work):
    """(folder, {name: text}). The recipe is the one the configuration ran."""
    folder = Path(config.get("env", {}).get("RECIPE", str(src / "tools/deploy/recipes")).replace("$SRC", str(src)))
    return folder, {p.name: plan.read(p) for p in sorted(folder.glob("*")) if p.is_file()}


def check_recipe(config, src, work, verdict):
    folder, scripts = recipe(config, src, work)
    inside = [Path(p).as_posix() for p in (src, work, config.get("out", work))]
    if not any(folder.as_posix().startswith(p.rstrip("/") + "/") for p in inside):
        verdict.red("recipe-outside", folder, "the recipe is not the one of the commit")
    declared = [str(e["path"]) for e in config.get("external", [])]
    texts = {"config": "\n".join([*(s["run"] for s in config["build"]), config["cook"]["run"], config["pack"],
                                  *(g["run"] for g in config["gates"]), *config["cook"].get("inputs", [])]),
             **{n: t for n, t in scripts.items() if n.endswith((".sh", ".py"))}}
    found = {}
    for name, text in texts.items():
        for path in outside(text, inside, declared):
            found.setdefault(path, set()).add(name)
    for path, names in found.items():
        verdict.red("path-outside", path, "read by " + ", ".join(sorted(names)))
    for name, text in scripts.items():
        for path in re.findall(r"--reports\s+(\S+)", text):
            if not path.strip('"').startswith(("$O/", "$OUT/", "$WORK/", "$SRC/")):
                verdict.red("cast-of-another-cook", name, f"reads the cast of {path}")
    return scripts


def check(game, work, src, config, today=None, gates=None):
    """The verdict on a work folder. `gates` holds the names that ran, when no receipt exists yet."""
    work, src, verdict = Path(work), Path(src), Verdict()
    bodies, _ = plan.planned_cases(src, game)
    rows, listed = plan.make(src, game), work / "expected.tsv"
    if not listed.is_file():
        verdict.red("no-list", "expected.tsv", "nothing was planned before the run")
    else:
        try:
            _, before = plan.load(listed)
        except ValueError as e:
            verdict.red("no-list", "expected.tsv", str(e))
        else:
            if before != rows:
                verdict.red("list-changed", "expected.tsv", "the list is not the one of these sources")
            first = min((p.stat().st_mtime for p in (work / "cases").glob("*/*.txt")), default=None)
            if first is not None and listed.stat().st_mtime > first:
                verdict.red("list-late", "expected.tsv", "written after the first case ran")
    scripts = check_recipe(config, src, work, verdict)
    names = [n for n in ("known-failures.tsv", "known-failures.txt") if n in scripts]
    folder, _ = recipe(config, src, work)
    known = known_failures(folder / names[0], today or datetime.date.today(), verdict) if names else {}
    results = check_cases(work, rows, bodies, game, known, verdict)
    if "units" in game["gates"]:
        check_public(work, scripts, results, verdict)
    check_images(work, rows, verdict)
    if gates is None:
        receipt = work / "receipt.json"
        gates = [g["name"] for g in json.loads(plan.read(receipt))["gates"]] if receipt.is_file() else []
    for r in rows:
        if r["kind"] == "gate":
            if r["id"][5:] in gates:
                verdict.green("gate")
            else:
                verdict.red("gate-absent", r["id"][5:], "planned, and it did not run")
    return verdict
