#!/usr/bin/env python3
"""Build a native registry from the host census, VM logs, and checked-in sources.

Run from the worktree root with the run directory and an output directory.
"""

from __future__ import annotations

import argparse
import csv
import hashlib
import json
import re
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIELDS = (
    "path", "package", "class", "native_index", "static_refs",
    "calls_london", "calls_w1", "us_london", "us_w1", "implemented",
    "impl_file", "status", "status_evidence", "notes_text", "levels",
)
STATUSES = ("missing", "stub", "partial", "implemented", "validated", "not_hit")
SYSTEMS = (
    "animation", "materials", "UI/Scaleform", "checkpoint/save", "physics/fracture",
    "AI/Kynapse", "particles/emitters", "camera", "audio", "other",
)
PATH = r"[\w]+(?:\.[\w]+){2,}"
REGISTRATION = re.compile(
    rf'(?:^\s*\{{|\bNATIVE_CASE\(|\bregister_native\()\s*"({PATH})",\s*(\w+)', re.MULTILINE
)
ERROR = re.compile(r"^\s+(\d+)  (.+)$")
MISSING = re.compile(rf"native not implemented: ({PATH}|\d+)\b")


@dataclass(frozen=True)
class InventoryEntry:
    path: str
    native_index: int | None
    references: int


@dataclass(frozen=True)
class Binding:
    location: str
    handler: str


@dataclass
class Run:
    name: str
    spellings: dict = field(default_factory=dict)
    calls: Counter = field(default_factory=Counter)
    time: Counter = field(default_factory=Counter)
    missing: set = field(default_factory=set)
    failures: Counter = field(default_factory=Counter)
    notes: list = field(default_factory=list)
    errors: list = field(default_factory=list)
    error_groups: int = 0


def load_inventory():
    inventory = {}
    file = ROOT / "tests/golden/native_inventory.csv"
    with file.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            path = f"{row['class']}.{row['function']}"
            counts = ("index_calls", "final_calls", "virtual_name_calls")
            key = path.casefold()
            if key in inventory:
                raise ValueError(f"Duplicate inventory entry: {path}")
            inventory[key] = InventoryEntry(
                path, int(row["inative"]) or None, sum(int(row[column]) for column in counts)
            )
    return inventory


def load_bindings(inventory):
    # Scenario registration order matters where multiple handlers share a path.
    sources = (
        "natives_core", "world", "natives_engine", "kismet", "streaming",
        "natives_anim", "natives_gfx", "natives_audio", "live_camera",
    )
    bindings = defaultdict(list)
    streaming = {}
    for stem in sources:
        file = Path("src/core") / f"{stem}.cpp"
        source = (ROOT / file).read_text(encoding="utf-8")
        pattern = REGISTRATION
        if stem == "natives_core":
            pattern = re.compile(r"\bE\((\w+)\)")
            start = source.index("void Vm::register_core_natives")
            first_line = source.count("\n", 0, start) + 1
            source = source[start:]
        else:
            first_line = 1

        for match in pattern.finditer(source):
            line = first_line + source.count("\n", 0, match.start(1))
            if stem == "natives_core":
                handler = match[1]
                if handler == "n":  # The macro definition.
                    continue
                path = f"Core.Object.{handler}"
            else:
                path, handler = match.groups()
            bindings[path.casefold()].append((path, Binding(f"{file}:{line}", handler)))
            if stem == "streaming":
                streaming[path.rsplit(".", 1)[1]] = handler

        if stem == "streaming":
            # Streaming also registers every non-indexed FUNC_Native of the same
            # name in the linked packages. Inventory supplies those declarations.
            alias_line = next(
                i for i, line in enumerate(source.splitlines(), 1)
                if "vm.register_native(o->path(), e.fn)" in line
            )
            for key, entry in inventory.items():
                handler = streaming.get(entry.path.rsplit(".", 1)[1])
                if entry.native_index is None and handler and not any(
                    binding.location.startswith(str(file)) for _, binding in bindings[key]
                ):
                    bindings[key].append((entry.path, Binding(f"{file}:{alias_line}", handler)))
    # The audio shim renames a registered spare export after binding it.
    spare = bindings["engine.seqact_playsound.getobjclassversion"][-1][1]
    audio_path = "Engine.SeqAct_PlaySound.Activated"
    bindings[audio_path.casefold()].append((audio_path, spare))
    return bindings


def load_run(directory, name, indexed_paths):
    run = Run(name)

    def missing_key(identifier):
        path = indexed_paths.get(identifier, f"#{identifier}") if identifier.isdecimal() else identifier
        key = path.casefold()
        run.spellings[key] = path
        return key

    with (directory / f"{name}.csv").open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            key = row["path"].casefold()
            run.spellings[key] = row["path"]
            run.calls[key] += int(row["calls"])
            run.time[key] += int(row["exclusive_us"])

    block = None
    for line in (directory / f"{name}.log").read_text(encoding="utf-8").splitlines():
        if line.startswith("script error groups "):
            block = "errors"
            run.error_groups = int(line.rsplit(" ", 1)[1])
        elif line.startswith("unimplemented natives "):
            block = "missing"
        elif line.startswith(("runtime notes ", "vm log lines ")):
            block = "notes"
        elif block == "errors" and (match := ERROR.match(line)):
            count, error = int(match[1]), match[2]
            run.errors.append((count, error))
            if match := MISSING.search(error):
                key = missing_key(match[1])
                run.missing.add(key)
                run.failures[key] += count
        elif block == "missing" and line.startswith("  ! "):
            run.missing.add(missing_key(line[4:]))
        elif block == "notes" and line.startswith("  | "):
            run.notes.append(line[4:])
            if match := MISSING.search(line):
                run.missing.add(missing_key(match[1]))
        else:
            block = None
    return run


# Runtime notes are the evidence for a native's status, so classification
# reads their wording instead of a reviewed name list. A note is one line:
#
#   Pkg.Class.Function: text
#
# Two wording families cover the notes the host runs print:
#
#   SKIPPED   the behaviour did not happen: not simulated/implemented/evaluated/
#             instantiated/rendered/projected/rotated/traced/resolved/rebuilt/
#             loaded/recorded/mounted/activated, dropped, ignored, skipped,
#             nothing written, no subsystem exists, a constant or None result.
#   WRITTEN   some state still changed: written, stored, cleared, set, kept,
#             notified, or an "only ..." limitation.
SKIPPED = re.compile(
    "|".join((
        r"\bnot (?:simulated|implemented|evaluated|instantiated|rendered|projected|"
        r"rotated|traced|resolved|rebuilt|reattached|recorded|mounted|activated|"
        r"loaded|built|supported|assigned)\b",
        r"\b(?:is|are) dropped\b",
        r"\b(?:is|are) ignored\b",
        r"\bis skipped\b",
        r"\bdoes not advance\b",
        r"\b(?:do|does) not exist\b",
        r"\bthere is no\b",
        r"\bnothing\b",
        r"\bno [\w'./ ]+ exists?\b",
        r"\bno [\w' ]+ (?:is|are) (?:simulated|implemented|supported|configured|refreshed)\b",
        r"\breturn(?:s|ing)?\b[^;.]*\b(?:none|false|int|constant|empty|default|0)\b",
        r"\breports (?:false|status 0)\b",
    )),
    re.IGNORECASE,
)
WRITTEN = re.compile(
    "|".join((
        r"\b(?:is|are) written\b",
        r"\b(?:is|are) stored\b",
        r"\b(?:is|are) set\b",
        r"(?<!nothing )\b(?:is|are) cleared\b",
        r"\bkeeps\b",
        r"\bonly (?:change|components|when|the)\b",
    )),
    re.IGNORECASE,
)


def classify_note(text):
    """The status one runtime note text implies: "stub", "partial" or None.

    "stub" when the note only reports skipped behaviour, "partial" when it
    reports that next to state the call still wrote, None when the note says
    neither (a script error or a plain trace line). NAMED_STATUS overrides the
    notes this cannot settle.
    """
    if not SKIPPED.search(text):
        return None
    return "partial" if WRITTEN.search(text) else "stub"


# System grouping for the W1 stub list in the summary; the status itself comes
# from the notes, this only names the subsystem a stub belongs to.
STUB_SYSTEMS = {
    "AliceGame.AliceCheckPointManager.RegisterWhenPostBeginPlay": "checkpoint/save",
    "AliceGame.AliceGamePawn.AutoSetMaterialsForAllSkelComponents": "materials",
    "AliceGame.AliceGamePawn.SetMeshTranslationOffset": "animation",
    "AliceGame.AlicePawn.AttachToEvent": "other",
    "AliceGame.AlicePawn.GetCurCameraPreset": "camera",
    "AliceGame.AlicePawn.GetUserWonderlandDress": "other",
    "AliceGame.AlicePawn.SetCurAbilityCamera": "camera",
    "AliceGame.AlicePawn.SetCurCameraPresetNull": "camera",
    "AliceGame.AlicePlayerController.DLCGetStatus": "other",
    "AliceGame.AlicePlayerController.DoesAliceGameSupportSecondController": "other",
    "AliceGame.ContextActor.TransformParticleOffset": "particles/emitters",
    "Engine.Actor.GetLanguage": "other",
    "Engine.DecalManager.AreDynamicDecalsEnabled": "materials",
    "Engine.FaceFXAsset.MountFaceFXAnimSet": "animation",
    "Engine.FractureManager.CreateFSMParts": "physics/fracture",
    "Engine.GameEngine.GetOnlineSubsystem": "other",
    "Engine.HUD.GetConfigSettings": "other",
    "Engine.InterpActor.SetShadowParentOnAllAttachedComponents": "materials",
    "Engine.MaterialInstanceConstant.SetScalarParameterValue": "materials",
    "Engine.MaterialInstanceConstant.SetTextureParameterValue": "materials",
    "Engine.MaterialInstanceConstant.SetVectorParameterValue": "materials",
    "Engine.MaterialInstanceTimeVarying.ClearRenderingThreadParameterMaps": "materials",
    "Engine.MaterialInterface.GetScalarParameterValue": "materials",
    "Engine.MaterialInterface.GetTextureParameterValue": "materials",
    "Engine.MaterialInterface.GetVectorParameterValue": "materials",
    "Engine.MeshComponent.GetNumElements": "materials",
    "Engine.Pawn.ClearPathStep": "AI/Kynapse",
    "Engine.PlayerController.SetControllerTiltActive": "other",
    "Engine.PlayerController.SetOnlyUseControllerTiltInput": "other",
    "Engine.PlayerController.SetUseTiltForwardAndBack": "other",
    "Engine.SkeletalMeshComponent.SaveAnimSets": "animation",
    "Engine.Terrain.CalcLayerBounds": "physics/fracture",
    "Engine.UIInteraction.GetDataStoreClient": "UI/Scaleform",
}

# Explicit overrides for notes whose wording classify_note cannot settle. Each
# entry needs the reason; anything the notes do decide belongs in the wording.
NAMED_STATUS = {
    # "rotation interpolation needs the physics tick; the target rotator and
    # flags are written" names a dependency rather than a skip, so the wording
    # has no SKIPPED marker, but the interpolation is skipped.
    "engine.pawn.setdesiredrotation": "partial",
    # The note logs a name that linked; the handler returns None for a name it
    # cannot link (src/core/natives_core.cpp), which callers depend on, so the
    # native is partial rather than complete.
    "core.object.dynamicloadobject": "partial",
}
MISSING_SYSTEMS = {"engine.skeletalmeshcomponent.findmorphnode": "animation"}

# These tests invoke the named native or drive it through a bytecode dispatch.
# Registration-only assertions and tests replacing the native are excluded.
NAMED_TESTS = {
    "test_game": """
        Engine.GameInfo.GetNextPlayerID Engine.GameEngine.GetOnlineSubsystem
        Engine.GameInfo.GetGameEngine AliceGame.AliceGameInfo.getAliceGameEngine
        Engine.WorldInfo.IsInSeamlessTravel Engine.PlayerController.HasClientLoadedCurrentWorld
        Engine.PlayerController.GetPlayerNetworkAddress Engine.WorldInfo.GetGameSequence
        Engine.UIInteraction.GetDataStoreClient Engine.Pawn.SetAnchor Engine.Pawn.SetDesiredRotation
        AliceGame.AlicePawn.GetVorpalBlade AliceGame.AlicePawn.GetHobbyHorse
        AliceGame.AlicePawn.GetUserWonderlandDress Engine.Actor.AttachComponent
        Engine.PrimitiveComponent.SetLightEnvironment Engine.PrimitiveComponent.SetShadowParent
        Engine.PrimitiveComponent.SetTranslation Engine.MeshComponent.SetMaterial
        Engine.SkeletalMeshComponent.AttachComponent AliceGame.AttackActorInfo.Reset
        Engine.Actor.Trace AliceGame.AlicePlayerController.DLCGetStatus
        Engine.Actor.EnableForceTranslucency
    """,
    "test_gfx": """
        GFxUI.GFxMovie.Start GFxUI.GFxMovie.Close GFxUI.GFxMovie.ActionScriptVoid
        GFxUI.GFxMovie.SetVariableString GFxUI.GFxMovie.GetVariableString GFxUI.GFxMovie.Invoke
    """,
    "test_player": "Engine.Pawn.SetRemoteViewPitch Engine.Pawn.IsDoingASpecialMove",
    "test_scene_binding": "Engine.Actor.SetHidden Engine.Actor.SetLocation",
    "test_w1_natives": """
        Engine.Actor.BasedActors Core.Object.Add_IntInt Engine.Actor.SetBase
        Engine.Actor.DetachComponent Engine.PrimitiveComponent.SetNotifyRigidBodyCollision
        Engine.ParticleSystemComponent.ActivateSystem Engine.ParticleSystemComponent.SetActive
        Engine.ParticleSystemComponent.DeactivateSystem Engine.Emitter.SetTemplate
        Engine.ParticleSystemComponent.SetTemplate Engine.MaterialInstanceConstant.SetParent
        Engine.MaterialInstanceTimeVarying.SetParent Engine.MaterialInstance.SetParent
        Engine.MaterialInstanceConstant.SetScalarParameterValue
        Engine.MaterialInterface.GetScalarParameterValue Engine.DecalManager.AreDynamicDecalsEnabled
        AliceGame.AlicePlayerCamera.Project AliceGame.MorphSkeletalMeshActor.InitDuplicatedMaterial
        Engine.MeshComponent.GetMaterial Engine.StaticMeshComponent.SetStaticMesh
        Engine.DecalComponent.SetDecalMaterial Engine.KActor.GetKActorPhysMaterial
    """,
    "test_world_data": """
        Engine.Actor.SetLocation Engine.Actor.SetRotation Engine.Actor.SetHidden
        Engine.Actor.SetPhysics Engine.Actor.SetCollision Engine.Actor.SetDrawScale
        Engine.Actor.SetTickIsDisabled Engine.Actor.AllActors Engine.Actor.DynamicActors
        Engine.Actor.LocalPlayerControllers Engine.WorldInfo.IsConsoleBuild
    """,
}


def find_line(file, predicate):
    for line, text in enumerate((ROOT / file).read_text(encoding="utf-8").splitlines(), 1):
        if predicate(text):
            return f"{file}:{line}"
    raise ValueError(f"Evidence no longer found in {file}")


def test_evidence():
    tests = defaultdict(list)
    for name, paths in NAMED_TESTS.items():
        file = f"tests/unit/{name}.cpp"
        for path in paths.split():
            location = find_line(
                file, lambda line: f'"{path}"' in line and "native_of(" not in line
            )
            tests[path.casefold()].append(location)
    return tests


def runtime_notes(run, path, binding):
    override = NAMED_STATUS.get(path.casefold())
    for note in run.notes:
        prefix, _, body = note.partition(": ")
        if prefix.casefold() == path.casefold():
            yield body, override or classify_note(body)
        if binding.handler == "n_ComponentNoop":
            # The note identifies the receiver class. The profile and binding
            # identify the called native sharing this implementation.
            owner = path.rsplit(".", 1)[0]
            if note == f"stream component native on {owner} is not simulated":
                yield note, override or classify_note(note)
        if path == "Engine.SeqAct_PlaySound.Activated" and note.startswith(
            "audio: SeqAct_PlaySound instances"
        ):
            # Records the mixer ordering only, so it decides no status.
            yield note, None
        if path == "Core.Object.DynamicLoadObject" and note.startswith("DynamicLoadObject("):
            # Records a name that linked; the note states no skipped
            # behaviour, so it belongs in the row and decides no status.
            yield note, None


def handler_location(binding):
    file = binding.location.rsplit(":", 1)[0]
    name = re.escape(binding.handler)
    declaration = re.compile(rf"^(?:void {name}\(|NATIVE\({name}\))")
    return find_line(file, declaration.match)


def observed(run, key):
    return key in run.calls or key in run.missing


def build_rows(runs_by_level, inventory, bindings):
    runs = [run for level_runs in runs_by_level.values() for run in level_runs]
    keys = set(bindings)
    for run in runs:
        keys.update(run.missing)
        # perf::CallScope puts script bodies in the same CSV as native calls.
        keys.update(run.calls.keys() & inventory.keys())
    tests = test_evidence()
    rows = []
    for key in sorted(keys):
        registrations = bindings.get(key)
        entry = inventory.get(key)
        binding = None
        if registrations:
            # Live camera overrides only install with live input, which the
            # recorded commands do not enable.
            active = [pair for pair in registrations if "live_camera.cpp" not in pair[1].location]
            path, binding = (active or registrations)[-1]
        else:
            path = next((run.spellings[key] for run in runs if key in run.spellings), key)
        if entry:
            path = entry.path

        levels = [level for level, rr in runs_by_level.items() if any(observed(r, key) for r in rr)]
        notes = {}
        limitations = set()
        if binding:
            for run in runs:
                if key not in run.calls:
                    continue
                for note, status in runtime_notes(run, path, binding):
                    notes.setdefault(note, set()).add(run.name)
                    if status:
                        limitations.add(status)
        # A partial note reports the skipped part next to the state it wrote,
        # so it decides the status when two runs word the same native differently.
        status_from_notes = "partial" if "partial" in limitations else (
            "stub" if limitations else None
        )
        # NAMED_STATUS wins whenever the row has note evidence, including notes
        # that are not prefixed with the native's own path.
        override = NAMED_STATUS.get(path.casefold())
        if override and notes:
            status_from_notes = override

        failed = [run for run in runs if key in run.missing]
        if failed:
            if binding:
                raise ValueError(f"{path} was registered in source but reported missing")
            status = "missing"
            evidence = "; ".join(
                f"{run.name}.log VM missing native"
                + (f" ({run.failures[key]} grouped failures)" if key in run.failures else "")
                for run in failed
            )
        elif not levels:
            status = "not_hit"
            evidence = "Registration in source; no call in the recorded profiles"
        elif not binding:
            status = "missing"
            evidence = "Profile and inventory identify native; no registration in source"
        elif status_from_notes:
            status = status_from_notes
            logged_by = sorted(set.union(*notes.values()))
            evidence = f"{', '.join(run + '.log' for run in logged_by)}; {handler_location(binding)}"
        elif key in tests:
            status = "validated"
            evidence = "Named native exercised by " + ", ".join(tests[key])
        else:
            status = "implemented"
            evidence = "Registration in source and " + ", ".join(
                f"{run.name}.csv" for run in runs if key in run.calls
            )

        if status in {"stub", "partial"} and key in tests:
            evidence += "; covered behavior: " + ", ".join(tests[key])
        package, _, tail = path.partition(".")
        owner, _, _ = tail.partition(".")
        row = dict(
            path=path, package=package or None, **{"class": owner or None},
            native_index=entry.native_index if entry else (int(path[1:]) if path.startswith("#") else None),
            static_refs=entry.references if entry else None,
            implemented="yes" if binding else "no",
            impl_file=binding.location if binding else "",
            status=status, status_evidence=evidence, notes_text="\n".join(notes),
            levels=",".join(levels),
        )
        for level, suffix in (("L1", "london"), ("W1", "w1")):
            level_runs = runs_by_level[level]
            count = sum(run.calls[key] + run.failures[key] for run in level_runs)
            unknown_count = any(key in run.missing and key not in run.failures for run in level_runs)
            row[f"calls_{suffix}"] = None if unknown_count and not count else count
            row[f"us_{suffix}"] = sum(run.time[key] for run in level_runs)
        rows.append(row)
    return rows


def summarize(rows, runs_by_level, run_dir):
    lines = [
        "# Native registry",
        "",
        "L1 covers the London 900-tick baseline. W1 sums the 1,800-tick exit tape and the 720-tick walk A tape. Statuses use evidence from either level. Per-level `not_hit` counts source registrations absent in that level.",
        "",
        "| Status | L1 | W1 | Registry |",
        "|---|---:|---:|---:|",
    ]
    total = Counter(row["status"] for row in rows)
    per_level = {}
    for level in runs_by_level:
        counts = Counter()
        for row in rows:
            if level in row["levels"].split(","):
                counts[row["status"]] += 1
            elif row["implemented"] == "yes":
                counts["not_hit"] += 1
        per_level[level] = counts
    for status in STATUSES:
        lines.append(
            f"| {status} | {per_level['L1'][status]} | {per_level['W1'][status]} | {total[status]} |"
        )

    profile_hash = (run_dir / "london-profile.hash").read_bytes()
    clean_hash = (run_dir / "london-clean.hash").read_bytes()
    for data in (profile_hash, clean_hash):
        frames = [int(line.split()[0]) for line in data.splitlines()]
        if frames != list(range(1, 901)):
            raise ValueError("London state hash must contain frames 1 through 900")
    if profile_hash == clean_hash:
        digest = hashlib.sha256(profile_hash).hexdigest()
        parity = f"London state matched byte for byte across all 900 frames. SHA-256 `{digest}`."
    else:
        first = next(
            i for i, (a, b) in enumerate(zip(profile_hash.splitlines(), clean_hash.splitlines()), 1)
            if a != b
        )
        parity = f"London state differed. The first different per-frame hash was at frame {first}."
    lines.extend([
        "", parity,
        "Call counts come from the native census after filtering script bodies. Missing calls use grouped VM failures as a lower bound. Blank inventory fields indicate unavailable data.",
        "These runs pass `--vm-log-lines`, which prints every distinct VM log line once (60 without the option). Stub and partial labels come from the wording of those notes (`classify_note`); `NAMED_STATUS` overrides the notes it cannot settle. An exception through a timed native can leave an unmatched timing frame in `Vm::run_native`.",
        "", "## W1 top 30 by exclusive time", "",
        "| Native | Calls | µs |", "|---|---:|---:|",
    ])
    hits = [row for row in rows if "W1" in row["levels"].split(",")]
    top = sorted(hits, key=lambda row: (-row["us_w1"], row["path"]))[:30]
    for row in top:
        lines.append(f"| `{row['path']}` | {row['calls_w1']:,} | {row['us_w1']:,} |")

    lines.extend(["", "## W1 missing and stubs by system", ""])
    by_system = defaultdict(list)
    stub_systems = {path.casefold(): system for path, system in STUB_SYSTEMS.items()}
    for row in hits:
        key = row["path"].casefold()
        if row["status"] == "missing":
            system = MISSING_SYSTEMS.get(key, "other")
        elif row["status"] == "stub":
            system = stub_systems.get(key, "other")
        else:
            continue
        count = "unknown" if row["calls_w1"] is None else f"{row['calls_w1']:,}"
        if row["status"] == "missing":
            count = f"≥{count} missing" if count != "unknown" else "missing, unknown count"
        by_system[system].append(f"`{row['path']}` ({count})")
    for system in SYSTEMS:
        if by_system[system]:
            lines.append(f"- **{system}** — {', '.join(by_system[system])}.")
    empty_systems = [system for system in SYSTEMS if not by_system[system]]
    if empty_systems:
        lines[-1] += f" Zero in {', '.join(empty_systems)}."

    lines.extend(["", "## W1 top script error groups", ""])
    for run in runs_by_level["W1"]:
        groups = [f"{count:,} × `{error}`" for count, error in run.errors[:3]]
        detail = f" — {', '.join(groups)}" if groups else ""
        noun = "group" if run.error_groups == 1 else "groups"
        lines.append(f"- `{run.name}.log` reported {run.error_groups} {noun}{detail}.")
    commands = (run_dir / "commands.log").read_text(encoding="utf-8").splitlines()
    # The runs may have been built in build-host or build/host; report that one.
    build_dir = "build-host"
    for line in commands:
        fields = line.split()
        if len(fields) > 4 and fields[0] == "+" and fields[4].endswith("/amr_world"):
            build_dir = fields[4].rsplit("/", 1)[0]
            break
    lines.extend([
        "", "## Commands from the worktree root", "",
        "```bash",
        f"{{ cmake -S . -B {build_dir} -G Ninja -DCMAKE_BUILD_TYPE=Release && "
        f"nice -n 10 cmake --build {build_dir} --target amr_world --parallel 3; }} "
        f"> ../runs/{build_dir.replace('/', '-')}.log 2>&1",
    ])
    for line in commands:
        if line.startswith(f"+ nice -n 10 {build_dir}/amr_world "):
            name = Path(line.split()[-1]).stem
            lines.append(f"{line[2:]} > ../runs/{name}.log 2>&1")
        elif line.startswith(("+ wc -l ", "+ cmp ", "+ shasum -a 256 ")):
            lines.append(line[2:])
    lines.append("```")
    if len(lines) > 80:
        raise ValueError(f"Summary exceeds 80 lines: {len(lines)}")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run_dir", type=Path, help="directory with the profiled runs and logs")
    parser.add_argument("output_dir", type=Path, help="destination for the registry and summary")
    args = parser.parse_args()
    inventory = load_inventory()
    bindings = load_bindings(inventory)
    indexed_paths = {
        str(entry.native_index): entry.path for entry in inventory.values() if entry.native_index
    }
    runs = {
        "L1": [load_run(args.run_dir, "london-profile", indexed_paths)],
        "W1": [load_run(args.run_dir, name, indexed_paths) for name in ("w1-exit", "w1-walk")],
    }
    rows = build_rows(runs, inventory, bindings)
    summary = summarize(rows, runs, args.run_dir)

    args.output_dir.mkdir(parents=True, exist_ok=True)
    with (args.output_dir / "native-registry.csv").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, FIELDS)
        writer.writeheader()
        writer.writerows(rows)

    ordered_rows = [{key: row[key] for key in FIELDS} for row in rows]
    (args.output_dir / "native-registry.json").write_text(
        json.dumps(ordered_rows, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    (args.output_dir / "native-registry-summary.md").write_text(summary, encoding="utf-8")


if __name__ == "__main__":
    main()
