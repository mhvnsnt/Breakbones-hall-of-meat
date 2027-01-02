#!/usr/bin/env python3
"""Build a console release from one commit and write its receipt.

    python release.py CONFIG.json COMMIT [--mepak]

CONFIG.json holds the recipe and the paths of this machine; docs/DEPLOYMENT.md describes it.
The tree comes from `git archive COMMIT`, never from a working copy. The steps run in order and
the first failure stops everything, so files of an earlier build cannot be packed by mistake.
The list of what the build must prove (tools/gate.py) is written before the first step. What needs no build
is judged first: lineage, switches, needs and the gates that the recipe marks with "early". After the
other gates, gate.py compares it with what ran: a skipped or missing case refuses the receipt.
The receipt is written last, in <work>/receipt.json, and only when every gate is green.
install.py refuses files without it.
"""
import argparse
import concurrent.futures
import hashlib
import io
import json
import os
import subprocess
import sys
import tarfile
import time
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import level_pack  # noqa: E402
import mepak  # noqa: E402
from gates import commit as commit_gate, lineage, needs as needs_gate, opened, plan  # noqa: E402

RECEIPT, MANIFEST = "build.receipt", "build.manifest"
LEVEL_PACK = "/levels.vlp"  # in the folder of a chapter
EBOOT = "eboot.bin"


class Refused(Exception):
    pass


def digest(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def digests(root, skip=()):
    """sha256 of every file under root, by relative path."""
    root = Path(root)
    paths = sorted(p for p in root.rglob("*") if p.is_file() and p.relative_to(root).as_posix() not in skip)
    with concurrent.futures.ThreadPoolExecutor(min(8, int(os.environ.get("JOBS", "8")))) as pool:
        return dict(zip((p.relative_to(root).as_posix() for p in paths), pool.map(digest, paths)))


def manifest_text(files):
    return "".join(f"{files[k]}  {k}\n" for k in sorted(files))


TRIAL_MARKER = b"ME_TRIAL_ONLY_V1 trial installed="


def app_payload(config, out, files):
    app = read_app(config, out, files)
    if TRIAL_MARKER in app.get(EBOOT, b""):
        raise Refused("trial program cannot receive a release receipt")
    return app


def read_app(config, out, files):
    """App-relative bytes from the staged VPK. Never extract archive paths to disk."""
    packages = [name for name in files if name.lower().endswith(".vpk")]
    if not packages and not any(p.lower().endswith(".vpk") for p in config.get("makes", [])):
        # Standalone executable recipes have no VPK.
        return {EBOOT: (out / EBOOT).read_bytes()} if EBOOT in files else {}
    if len(packages) != 1:
        raise Refused("expected one staged .vpk, found " + str(len(packages)))
    app = {}
    try:
        with zipfile.ZipFile(out / packages[0]) as package:
            for entry in package.infolist():
                name = entry.filename
                if entry.is_dir() or name.lower().startswith("sce_sys/"):
                    continue
                if (any(part in ("", ".", "..") for part in name.split("/"))
                        or any(c in name for c in "\\:\r\n") or name in app):
                    raise Refused(f"unsafe or duplicate VPK path: {name!r}")
                app[name] = package.read(entry)
    except zipfile.BadZipFile as e:
        raise Refused(f"{packages[0]}: {e}") from e
    if EBOOT not in app:
        raise Refused("missing eboot.bin in " + packages[0])
    if EBOOT in files and hashlib.sha256(app[EBOOT]).hexdigest() != files[EBOOT]:
        raise Refused("staged eboot.bin differs from " + packages[0])
    return app


def app_inventory(app):
    return {name: dict(size=len(data), sha256=hashlib.sha256(data).hexdigest()) for name, data in app.items()}


def parse_manifest(text):
    return {k: h for h, k in (line.split("  ", 1) for line in text.splitlines())}


def identity(receipt):
    body = {k: v for k, v in receipt.items() if k != "id"}
    return hashlib.sha256(json.dumps(body, sort_keys=True).encode()).hexdigest()[:16]


def export(repo, commit, src):
    """Make src the tree of the commit. Unchanged files keep their date for the build."""
    full = subprocess.run(["git", "-C", repo, "rev-parse", "--verify", commit + "^{commit}"],
                          check=True, capture_output=True, text=True).stdout.strip()
    data = subprocess.run(["git", "-C", repo, "-c", "core.autocrlf=false", "archive", full], check=True,
                          capture_output=True).stdout
    src, wanted = Path(src), set()
    with tarfile.open(fileobj=io.BytesIO(data)) as tar:
        for item in tar:
            if not item.isfile():
                continue
            wanted.add(item.name)
            content, path = tar.extractfile(item).read(), src / item.name
            if not path.is_file() or path.read_bytes() != content:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(content)
            path.chmod(0o755 if item.mode & 0o100 else 0o644)
    for path in list(src.rglob("*")):
        if path.is_file() and path.relative_to(src).as_posix() not in wanted:
            path.unlink()
    return full


def run(name, command, env, log_dir):
    """One step. Its output goes to a log; the tail is shown when it fails."""
    started, log = time.monotonic(), Path(log_dir) / (name + ".log")
    with open(log, "wb") as f:
        code = subprocess.run(["bash", "-euo", "pipefail", "-c", command], env=env, stdout=f,
                              stderr=subprocess.STDOUT).returncode
    seconds = round(time.monotonic() - started)
    print(f"{'ok ' if code == 0 else 'RED'} {name} {seconds} s", flush=True)
    if code:
        print(log.read_text(encoding="utf-8", errors="replace")[-1500:])
        raise Refused(f"step {name} failed with code {code}, see {log}")
    return dict(name=name, command=command, seconds=seconds, log_sha256=digest(log))


def check_level_pack(config, files, receipt):
    """Check the final scene files even on a cached cook or a receipt override."""
    packed = [name for name in files if name.count("/") == 1 and name.endswith(LEVEL_PACK)]
    if not packed:
        return
    tools = [Path(p).expanduser() for p in config["cook"]["tools"] if Path(p).name == "me_stream_pack"]
    if len(tools) != 1 or not tools[0].is_file():
        raise Refused("a level pack requires me_stream_pack in cook.tools")
    tool = tools[0]
    if not receipt.get("override") and receipt.get("tools", {}).get(tool.name) != digest(tool):
        raise Refused("me_stream_pack differs from the release tool")
    # install.py --files-at: the files are read from Windows, the tool runs in the Linux that holds them.
    at, linux = config.get("files_at"), config.get("linux", [])
    named = (lambda p: "/" + p.relative_to(at).as_posix()) if at else str
    game = Path(config["work"]).expanduser() / "src" / config.get("game", "")
    known = level_pack.packs(json.loads(game.read_text(encoding="utf-8")) if game.is_file() else {})
    for name in packed:
        pack, chapter = Path(config["out"]).expanduser() / name, name.partition("/")[0]
        if chapter not in known:
            raise Refused(f"{name}: the game file describes no level pack of this chapter")
        command = level_pack.check_command([*linux, named(tool if at else tool.resolve())], pack, pack.parent, known[chapter], named)
        try:
            result = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace")
        except OSError as e:
            raise Refused(f"cannot check {pack}: {e}") from e
        if result.returncode:
            said = (result.stderr + result.stdout).replace("\0", "").strip()  # wsl.exe itself answers in UTF-16
            raise Refused(f"level pack check of {chapter} failed, code {result.returncode}: {said}")
        print(f"ok  level pack of {chapter} matches its staged scenes", flush=True)


def refuse_early(config, game, commit, src, work):
    """Before the build: the recipe is the one of the commit and reads no path that nobody declared, no work of the card
    is left behind, and the program reads the switches."""
    verdict = commit_gate.Verdict()
    commit_gate.check_recipe(config, src, work, verdict)
    verdict.merge(lineage.check(config, game, Path(config["repo"]).expanduser(), commit, src))
    if verdict.reds:
        raise Refused("; ".join(f"{code} {item}: {detail}" for code, items in verdict.reds.items()
                                for item, detail in items.items()))


def run_gates(gates, workers, env, logs, receipt):
    """Every gate runs to its end, also after a red one: the list of all that is red comes at once."""
    red = []
    with concurrent.futures.ThreadPoolExecutor(workers) as pool:
        for job in [pool.submit(run, g["name"], g["run"], env, logs) for g in gates]:
            try:
                receipt["gates"].append(job.result())
            except Refused as e:
                red.append(str(e))
    return red


def judge_needs(config, game, src, commit):
    """The table of needs. It reads the sources and the records of the PC, nothing of the build."""
    if "needs" in config:
        return needs_gate.from_config(config, game, src, commit)
    verdict = commit_gate.Verdict()
    if game.get("needs"):
        verdict.red("needs-absent", "config", "the configuration names no table of needs")
    return verdict


# What the program of the console is made of. src/host is for the tools of the PC.
PROGRAM = ("src", "shaders", "third_party", "CMakeLists.txt", ":(exclude)src/host")


def same_program(repo, a, b):
    """No file of the program differs between two commits. A commit that the repository does not know has another one."""
    return a == b or subprocess.run(["git", "-C", repo, "diff", "--quiet", a, b, "--", *PROGRAM],
                                    stderr=subprocess.DEVNULL).returncode == 0


def read_base(config, game, commit):
    """{"base": id} for a package that goes on top of a release with the same program, such as one more chapter.

    The commit can be a later one that changed only the tools: the release of the base does not have to be made again.
    """
    if len({"base" in config, "package" in config, bool(game.get("on_top"))}) != 1:
        raise Refused("a package that goes on top of a release has \"package\" and \"base\", and \"on_top\" in its game file")
    if "base" not in config:
        return {}
    path = Path(config["base"]).expanduser() / "receipt.json"
    receipt = json.loads(path.read_text(encoding="utf-8")) if path.is_file() else {}
    if not receipt or receipt["id"] != identity(receipt) or "override" in receipt or not same_program(
            str(Path(config["repo"]).expanduser()), receipt["commit"], commit):
        raise Refused(f"{path} is no green receipt of the program of {commit[:12]}")
    return {"base": receipt["id"]}


def replay_base(work, expected_id):
    """Select the archive of the exact base release named by the chapter."""
    receipt = json.loads((work / "receipt.json").read_text(encoding="utf-8"))
    if receipt.get("id") != expected_id or identity(receipt) != expected_id:
        raise Refused("the base release changed during the chapter cook")
    if "mepak" not in receipt:
        return None  # a previous packed output may still be beside this loose release
    manifest = work / "mepak" / MANIFEST
    archive = manifest.parent / "base.mepak"
    raw = manifest.read_bytes() if manifest.is_file() else b""
    if not raw or hashlib.sha256(raw).hexdigest() != receipt.get("manifest_sha256"):
        raise Refused("the packed base manifest differs from its receipt")
    files = parse_manifest(raw.decode("utf-8"))
    if not archive.is_file() or digest(archive) != files.get(archive.name):
        raise Refused("base.mepak missing or different from its manifest")
    return archive


def release(config, commit, *, packed=False):
    work = Path(config["work"]).expanduser()
    out, logs, receipt_path = Path(config["out"]).expanduser(), work / "logs", work / "receipt.json"
    logs.mkdir(parents=True, exist_ok=True)
    receipt_path.unlink(missing_ok=True)  # an interrupted run leaves no receipt
    (work / "tests.json").unlink(missing_ok=True)
    for name in (RECEIPT, MANIFEST):
        (out / name).unlink(missing_ok=True)
    full = export(str(Path(config["repo"]).expanduser()), commit, work / "src")
    src = work / "src"
    if not config.get("game"):
        raise Refused("the configuration names no game file: nothing says what this build must prove")
    game = json.loads((src / config["game"]).read_text(encoding="utf-8"))
    env = dict(os.environ, SRC=str(src), WORK=str(work), OUT=str(out), COMMIT=full,
               REPO=str(Path(config["repo"]).expanduser()), RECIPE=str(src / "tools/deploy/recipes"),
               **{e["name"]: e["path"] for e in config.get("external", [])}, **config.get("env", {}))
    if packed:
        # Legacy per-step exports must not race the final, post-gate pass.
        env.pop("ME_MEPAK_OUT", None)
    refuse_early(config, game, full, src, work)
    base = read_base(config, game, full)
    plan.write(work / "expected.tsv", plan.make(src, game), full)
    receipt = dict(version=2, commit=full, **base, steps=[], tools={}, cook_key="", gates=[])
    workers = config.get("parallel_gates", 2)
    red = run_gates([g for g in config["gates"] if g.get("early")], workers, env, logs, receipt)
    needs = judge_needs(config, game, src, full)
    if needs.reds:
        needs.show(lambda line: print(line, flush=True), limit=20)
        red += [f"{code}: {len(items)}" for code, items in sorted(needs.reds.items())]
    if red:
        raise Refused("before the build: " + "; ".join(red))
    # A build system keeps an output that is newer than its sources, even one copied from another
    # build. Remove the cook tools, so that the ones that run are always linked from this commit.
    # The same for the executable: a step that hides a failed compiler would leave the previous one.
    products = [Path(p).expanduser() for p in config["cook"]["tools"] + config.get("makes", [])]
    if packed:
        targets = (*mepak.TOOLS, "me_auto_player")
        pack_tools = [work / "host" / name for name in targets]
        products.extend(pack_tools)
    for path in products:
        path.unlink(missing_ok=True)
    for step in config["build"]:
        receipt["steps"].append(run(step["name"], step["run"], env, logs))
    if packed and not all(p.is_file() for p in pack_tools):
        receipt["steps"].append(run("mepak-tools", 'cmake --build "$WORK/host" --parallel 2 --target '
                                    + " ".join(targets), env, logs))
    missing = [str(p) for p in products if not p.is_file()]
    if missing:
        raise Refused("the build does not make " + " ".join(missing))
    receipt["tools"] = {Path(p).name: digest(Path(p).expanduser()) for p in config["cook"]["tools"]}

    # The cook takes minutes and depends only on its tools, its recipe and its inputs.
    cook = config["cook"]
    inputs = {p: digests(Path(p).expanduser()) if Path(p).expanduser().is_dir() else digest(Path(p).expanduser())
              for p in cook.get("inputs", [])}
    cook_inputs = [receipt["tools"], cook["run"], inputs, env.get("SCENE_OPTIONS", "")]
    key = hashlib.sha256(json.dumps(cook_inputs, sort_keys=True).encode()).hexdigest()
    receipt["cook_key"], cooked = key, work / "cook.json"
    done = json.loads(cooked.read_text(encoding="utf-8")) if cooked.is_file() else {}
    # The files must also be the ones that cook left: something else may have written there since.
    before = digests(out) if out.is_dir() else {}
    if done.get("key") == key and all(before.get(k) == h for k, h in done["files"].items()):
        print("ok  cook unchanged")
    else:
        cooked.unlink(missing_ok=True)
        receipt["steps"].append(run("cook", cook["run"], env, logs))
        cooked.write_text(json.dumps(dict(key=key, files=digests(out))), encoding="utf-8")
    receipt["steps"].append(run("pack", config["pack"], env, logs))

    files = digests(out)
    receipt["app_files"] = app_inventory(app_payload(config, out, files))
    check_level_pack(config, files, receipt)
    red = run_gates([g for g in config["gates"] if not g.get("early")], workers, env, logs, receipt)
    tests = work / "tests.json"  # the programs that ran the cases, linked by the recipe from this commit
    if tests.is_file():
        receipt["tests"] = json.loads(tests.read_text(encoding="utf-8"))
        if receipt["tests"]["commit"] != full:
            red.append(f"the test programs are of {receipt['tests']['commit'][:12]}")
    # The verdict also names what each red gate hides, so it comes before the refusal.
    verdict = commit_gate.check(game, work, src, config, gates=[g["name"] for g in receipt["gates"]])
    verdict.merge(needs)
    verdict.merge(lineage.check(config, game, Path(config["repo"]).expanduser(), full, src, files))
    # Judged on what the install sends: a file that it keeps back is as good as absent.
    from install import shipped
    verdict.merge(opened.check(game, src, shipped(files, dict(config, once=[]))))
    verdict.show(lambda line: print(line, flush=True), limit=20)
    red += [f"{code}: {len(items)}" for code, items in sorted(verdict.reds.items())]
    if red:
        raise Refused("; ".join(red))
    receipt["grey"] = {code: sorted(items) for code, items in verdict.greys.items()}
    receipt["switches"] = sorted(lineage.read_switches(src)[0])
    if verdict.accepted:
        receipt["accepted_by_name"] = verdict.accepted
    if digests(out) != files:
        raise Refused("a gate changed the files it checked")
    if packed:
        # All existing presence, signature and scene gates see the loose cook.
        # Only the files below work/mepak enter the installation manifest.
        receipt["tools"].update({p.name: digest(p) for p in pack_tools})
        settings = {k: config[k] for k in ("chapters", "package", "protect", "once", "host_only") if k in config}
        env["ME_PACK_CONFIG"] = json.dumps(settings)
        receipt["steps"].append(run("mepak", 'python3 "$SRC/tools/deploy/mepak.py"', env, logs))
        receipt["mepak"] = dict(format=mepak.FORMAT, source_sha256=hashlib.sha256(manifest_text(files).encode()).hexdigest())
        if digests(out) != files:
            raise Refused("the loose inputs changed during packaging")
        files = digests(work / "mepak", skip=(MANIFEST,))
        if app_inventory(app_payload(config, work / "mepak", files)) != receipt["app_files"]:
            raise Refused("packing changed the app files")
        env["ME_PACK_GAME"] = config["game"]
        if "base" in config:
            archive = replay_base(Path(config["base"]).expanduser(), receipt["base"])
            env["ME_PACK_BASE"] = str(archive) if archive else ""
        receipt["gates"].append(run("mepak-play", 'python3 "$SRC/tools/deploy/mepak_play.py"', env, logs))
        if digests(work / "mepak", skip=(MANIFEST,)) != files:
            raise Refused("the packed files changed during the route")
        (work / "mepak" / MANIFEST).write_bytes(manifest_text(files).encode())
    text = manifest_text(files)
    receipt.update(files=len(files), manifest_sha256=hashlib.sha256(text.encode()).hexdigest())
    receipt["id"] = identity(receipt)
    (out / MANIFEST).write_bytes(text.encode())
    receipt_path.write_text(json.dumps(receipt, indent=1), encoding="utf-8")
    print(f"receipt {receipt['id']} commit {full[:12]} files {len(files)}")
    for line in verdict.names():
        print("accepted by name, not green:", line)
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", type=Path)
    parser.add_argument("commit")
    parser.add_argument("--mepak", action="store_true", help="publish verified MPK1 archives after loose validation")
    args = parser.parse_args()
    config = json.loads(args.config.read_text(encoding="utf-8"))
    try:
        release(config, args.commit, packed=args.mepak)
    except Refused as e:
        print("no receipt:", e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
