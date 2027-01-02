"""Non-interactive CLI for the Skate 3 ABIN <-> Blender workflow."""

from __future__ import annotations

import argparse
from contextlib import redirect_stdout
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import tomllib
from typing import Any, Iterable

from . import __version__


PACKAGE_DIR = Path(__file__).resolve().parent
SCRIPT_DIR = PACKAGE_DIR / "scripts"
DEFAULT_CONFIG = Path("skate3-anim.toml")
BLENDER_ENV = "BLENDER_EXECUTABLE"


class CliError(RuntimeError):
    """A concise user-facing command failure."""


def _absolute(path: str | Path) -> Path:
    return Path(path).expanduser().resolve()


def _require_file(path: str | Path, label: str) -> Path:
    result = _absolute(path)
    if not result.is_file():
        raise CliError(f"{label} was not found: {result}")
    return result


def _require_dir(path: str | Path, label: str) -> Path:
    result = _absolute(path)
    if not result.is_dir():
        raise CliError(f"{label} was not found: {result}")
    return result


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest().upper()


def _load_config(path: str | None) -> tuple[dict[str, Any], Path | None]:
    candidate = _absolute(path) if path else DEFAULT_CONFIG.resolve()
    if not candidate.is_file():
        if path:
            raise CliError(f"config file was not found: {candidate}")
        return {}, None
    with candidate.open("rb") as stream:
        data = tomllib.load(stream)
    if not isinstance(data, dict):
        raise CliError(f"config root must be a TOML table: {candidate}")
    return data, candidate


def _config_path(
    cli_value: str | None,
    config: dict[str, Any],
    key: str,
) -> str | None:
    if cli_value:
        return cli_value
    paths = config.get("paths", {})
    value = paths.get(key) if isinstance(paths, dict) else None
    return str(value) if value else None


def _find_blender(explicit: str | None, config: dict[str, Any]) -> Path | None:
    configured = (
        explicit
        or os.environ.get(BLENDER_ENV)
        or _config_path(None, config, "blender")
    )
    if configured:
        candidate = _absolute(configured)
        return candidate if candidate.is_file() else None

    found = shutil.which("blender")
    if found:
        return Path(found).resolve()

    if os.name == "nt":
        roots = [
            Path(os.environ.get("ProgramFiles", r"C:\Program Files"))
            / "Blender Foundation",
            Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
            / "Blender Foundation",
        ]
        candidates: list[Path] = []
        for root in roots:
            if root.is_dir():
                candidates.extend(root.glob("Blender */blender.exe"))
        if candidates:
            return sorted(candidates, reverse=True)[0].resolve()
    return None


def _run(command: list[str], *, dry_run: bool = False) -> dict[str, Any]:
    printable = subprocess.list2cmdline(command)
    if dry_run:
        return {"command": command, "command_line": printable, "ran": False}
    process = subprocess.run(command, text=True, capture_output=True)
    if process.returncode:
        details = (process.stderr or process.stdout).strip()
        if len(details) > 4000:
            details = details[-4000:]
        raise CliError(
            f"command failed with exit code {process.returncode}: "
            f"{printable}\n{details}"
        )
    return {
        "command": command,
        "command_line": printable,
        "ran": True,
        "return_code": process.returncode,
    }


def _blender_command(
    blender: Path,
    script: str,
    script_args: Iterable[str],
    *,
    blend: Path | None = None,
) -> list[str]:
    command = [str(blender), "--background"]
    if blend is not None:
        command.append(str(blend))
    command.extend(
        ["--python", str(SCRIPT_DIR / script), "--", *map(str, script_args)]
    )
    return command


def _python_command(script: str, args: Iterable[str]) -> list[str]:
    return [sys.executable, str(SCRIPT_DIR / script), *map(str, args)]


def _clip_rows(bank: Path) -> list[dict[str, Any]]:
    # The research importer reports its version and recoverable parse warnings
    # to stdout. Keep the high-level CLI's --json contract to exactly one JSON
    # document by capturing that low-level diagnostic stream.
    diagnostics = io.StringIO()
    with redirect_stdout(diagnostics):
        sys.path.insert(0, str(SCRIPT_DIR))
        try:
            from abin_importer import AbinFile, _is_raw, _is_vbr
        finally:
            sys.path.pop(0)
        abin = AbinFile(bank.read_bytes())
    rows = []
    for clip in abin.clips:
        codec = (
            "VBR"
            if _is_vbr(clip.header)
            else "RAW"
            if _is_raw(clip.header)
            else f"0x{clip.header.codec:08X}"
        )
        rows.append(
            {
                "name": clip.header.name,
                "codec": codec,
                "fps": clip.fps,
                "frames": clip.num_frames,
                "parts": len(clip.parts),
            }
        )
    return rows


def _parse_mapping(value: str) -> tuple[str, str, str]:
    fields = [field.strip() for field in value.split(",")]
    if len(fields) not in (2, 3) or not all(fields):
        raise argparse.ArgumentTypeError(
            "mapping must be ACTION,SOURCE_CLIP[,OUTPUT_NAME]"
        )
    action, source = fields[:2]
    output = fields[2] if len(fields) == 3 else action
    return action, source, output


def _parse_replacement(value: str) -> tuple[str, str]:
    source, separator, target = value.partition("=")
    if not separator or not source.strip() or not target.strip():
        raise argparse.ArgumentTypeError(
            "replacement must be SOURCE_ANIMATION=TARGET_ANIMATION"
        )
    return source.strip(), target.strip()


def _toml_string(value: str) -> str:
    return json.dumps(value, ensure_ascii=False)


def render_fixture(
    *,
    asset_name: str,
    database_name: str,
    animation: str,
    relative_bank_path: str,
    replacements: list[tuple[str, str]],
) -> str:
    lines = [
        "# Generated by skate3-anim. The referenced ABIN is user-supplied.",
        "",
        "[[animation_assets]]",
        f"name = {_toml_string(asset_name)}",
        f"animation = {_toml_string(animation)}",
        f"database_name = {_toml_string(database_name)}",
        f"path = {_toml_string(relative_bank_path.replace(os.sep, '/'))}",
        'playback_data = "SKATER"',
        "memory_group = 3",
        "load_only = false",
    ]
    for index, (source, target) in enumerate(replacements, start=1):
        lines.extend(
            [
                "",
                "[[animation_leaf_replacements]]",
                f"name = {_toml_string(f'{asset_name}-{index}')}",
                f"source_animation = {_toml_string(source)}",
                f"target_animation = {_toml_string(target)}",
                f"asset = {_toml_string(asset_name)}",
            ]
        )
    return "\n".join(lines) + "\n"


def _cmd_doctor(args: argparse.Namespace, config: dict[str, Any]) -> dict[str, Any]:
    blender = _find_blender(args.blender, config)
    configured = {
        key: _config_path(None, config, key)
        for key in ("game_data", "reference_bank", "rx2")
    }
    checks = {
        "python": {
            "ok": sys.version_info >= (3, 11),
            "path": sys.executable,
            "version": sys.version.split()[0],
        },
        "blender": {
            "ok": blender is not None,
            "path": str(blender) if blender else None,
        },
        "scripts": {
            "ok": SCRIPT_DIR.is_dir(),
            "path": str(SCRIPT_DIR),
        },
    }
    for key, value in configured.items():
        checks[key] = {
            "ok": bool(value and _absolute(value).exists()),
            "path": str(_absolute(value)) if value else None,
            "configured": bool(value),
        }
    required_ok = all(checks[key]["ok"] for key in ("python", "blender", "scripts"))
    return {"ok": required_ok, "checks": checks}


def _cmd_clips(args: argparse.Namespace, _: dict[str, Any]) -> dict[str, Any]:
    bank = _require_file(args.bank, "ABIN bank")
    rows = _clip_rows(bank)
    return {
        "ok": True,
        "bank": str(bank),
        "sha256": _sha256(bank),
        "clip_count": len(rows),
        "clips": rows,
    }


def _cmd_to_blender(
    args: argparse.Namespace, config: dict[str, Any]
) -> dict[str, Any]:
    blender = _find_blender(args.blender, config)
    if blender is None:
        raise CliError(
            f"Blender was not found; pass --blender, set {BLENDER_ENV}, "
            "or configure paths.blender"
        )
    bank_value = _config_path(args.bank, config, "reference_bank")
    rx2_value = _config_path(args.rx2, config, "rx2")
    if not bank_value or not rx2_value:
        raise CliError("--bank and --rx2 are required (or configure their paths)")
    bank = _require_file(bank_value, "ABIN bank")
    reference = (
        _require_file(args.reference_bank, "reference ABIN bank")
        if args.reference_bank
        else None
    )
    rx2 = _require_dir(rx2_value, "RX2 directory")
    output = _absolute(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)

    script_args = ["--abin", str(bank), "--rx2", str(rx2)]
    if reference:
        script_args.extend(["--reference-abin", str(reference)])
    for clip in args.clip:
        script_args.extend(["--clip", clip])
    script_args.extend(
        ["--output", str(output), "--preview-fps", str(args.preview_fps)]
    )
    run = _run(
        _blender_command(
            blender, "blender_rx2_abin_export.py", script_args
        ),
        dry_run=args.dry_run,
    )
    if not args.dry_run and not output.is_file():
        raise CliError(f"Blender did not create the expected file: {output}")
    return {
        "ok": True,
        "operation": "to-blender",
        "output": str(output),
        "clips": args.clip,
        "sha256": _sha256(output) if output.is_file() else None,
        "run": run,
    }


def _cmd_from_blender(
    args: argparse.Namespace, config: dict[str, Any]
) -> dict[str, Any]:
    blender = _find_blender(args.blender, config)
    if blender is None:
        raise CliError(
            f"Blender was not found; pass --blender, set {BLENDER_ENV}, "
            "or configure paths.blender"
        )
    reference_value = _config_path(
        args.reference_bank, config, "reference_bank"
    )
    rx2_value = _config_path(args.rx2, config, "rx2")
    if not reference_value or not rx2_value:
        raise CliError(
            "--reference-bank and --rx2 are required "
            "(or configure their paths)"
        )
    blend = _require_file(args.blend, "Blender file")
    reference = _require_file(reference_value, "reference ABIN bank")
    rx2 = _require_dir(rx2_value, "RX2 directory")
    output = _absolute(args.output)
    if output == reference:
        raise CliError("output must not overwrite the reference ABIN")
    output.parent.mkdir(parents=True, exist_ok=True)

    source_names = [source for _, source, _ in args.mapping]
    output_names = [target for _, _, target in args.mapping]
    if len(source_names) != len(set(source_names)):
        raise CliError("each source clip may be mapped only once per command")
    if len(output_names) != len(set(output_names)):
        raise CliError("each output clip name must be unique")
    collisions = (set(output_names) & set(source_names)) - {
        source
        for source, target in zip(source_names, output_names)
        if source == target
    }
    if collisions:
        raise CliError(
            "an output name collides with another source clip: "
            + ", ".join(sorted(collisions))
        )
    available = {row["name"]: row for row in _clip_rows(reference)}
    missing = sorted(set(source_names) - set(available))
    if missing:
        raise CliError(
            "source clips were not found in the reference bank: "
            + ", ".join(missing)
        )
    non_vbr = sorted(
        name for name in set(source_names) if available[name]["codec"] != "VBR"
    )
    if non_vbr:
        raise CliError(
            "only native VBR source clips are supported: " + ", ".join(non_vbr)
        )

    with tempfile.TemporaryDirectory(prefix="skate3-anim-") as temp_name:
        temp = Path(temp_name)
        frame_files = [
            temp / f"frames-{index:03d}.json"
            for index in range(len(args.mapping))
        ]
        blender_args = [
            "--reference-abin",
            str(reference),
            "--rx2",
            str(rx2),
            "--armature",
            args.armature,
        ]
        for (action, source, _), frame_file in zip(
            args.mapping, frame_files
        ):
            blender_args.extend(["--action", action])
            blender_args.extend(["--source-clip", source])
            blender_args.extend(["--output", str(frame_file)])
        if args.board_only:
            blender_args.append("--board-channel-only")
        if args.board_with_foot_targets:
            blender_args.append("--board-with-foot-targets")
        for bone in args.include_bone:
            blender_args.extend(["--include-bone", bone])
        for bone in args.continuous_quaternion_bone:
            blender_args.extend(["--continuous-quaternion-bone", bone])

        runs = [
            _run(
                _blender_command(
                    blender,
                    "blender_abin_action_export.py",
                    blender_args,
                    blend=blend,
                ),
                dry_run=args.dry_run,
            )
        ]
        if args.dry_run:
            return {
                "ok": True,
                "operation": "from-blender",
                "output": str(output),
                "mappings": [
                    {"action": a, "source": s, "output": o}
                    for a, s, o in args.mapping
                ],
                "runs": runs,
                "dry_run": True,
            }
        missing_frames = [str(path) for path in frame_files if not path.is_file()]
        if missing_frames:
            raise CliError(
                "Blender did not create frame data: " + ", ".join(missing_frames)
            )

        minimal = temp / "minimal.abin"
        extract_args = ["--input", str(reference), "--output", str(minimal)]
        for source, frame_file in zip(source_names, frame_files):
            extract_args.extend(["--target", source])
            extract_args.extend(["--verify-json", str(frame_file)])
        runs.append(_run(_python_command("abin_extract_minimal.py", extract_args)))

        current = minimal
        reports: list[dict[str, Any]] = []
        for index, ((_, source, target), frame_file) in enumerate(
            zip(args.mapping, frame_files)
        ):
            stage = temp / f"stage-{index:03d}.abin"
            report = temp / f"report-{index:03d}.json"
            replace_args = [
                "--input",
                str(current),
                "--output",
                str(stage),
                "--target",
                source,
                "--frames-json",
                str(frame_file),
                "--output-name",
                target,
                "--report",
                str(report),
                "--verify-tolerance",
                str(args.verify_tolerance),
                "--quantization-tolerance",
                str(args.quantization_tolerance),
            ]
            if args.no_auto_expand:
                replace_args.append("--no-auto-expand")
            runs.append(
                _run(_python_command("abin_vbr_replacer.py", replace_args))
            )
            if report.is_file():
                reports.append(json.loads(report.read_text(encoding="utf-8")))
            current = stage

        shutil.copy2(current, output)
        receipt_path = (
            _absolute(args.receipt)
            if args.receipt
            else output.with_suffix(output.suffix + ".receipt.json")
        )
        portable_reports = []
        for report in reports:
            portable = dict(report)
            portable.pop("input", None)
            portable.pop("output", None)
            portable_reports.append(portable)
        receipt = {
            "schema": 1,
            "operation": "from-blender",
            "output": str(output),
            "sha256": _sha256(output),
            "reference_sha256": _sha256(reference),
            "mappings": [
                {"action": a, "source": s, "output": o}
                for a, s, o in args.mapping
            ],
            "reports": portable_reports,
        }
        receipt_path.parent.mkdir(parents=True, exist_ok=True)
        receipt_path.write_text(
            json.dumps(receipt, indent=2) + "\n", encoding="utf-8"
        )
        report_summary = [
            {
                "target": report.get("target"),
                "output_name": report.get("output_name"),
                "passed": report.get("passed"),
                "maximum_sqt_component_error": report.get(
                    "maximum_sqt_component_error"
                ),
                "expansion_per_part": report.get("expansion_per_part"),
                "selected_quantization_tolerance": report.get(
                    "selected_quantization_tolerance"
                ),
            }
            for report in portable_reports
        ]
        return {
            "ok": True,
            "schema": receipt["schema"],
            "operation": receipt["operation"],
            "output": receipt["output"],
            "sha256": receipt["sha256"],
            "reference_sha256": receipt["reference_sha256"],
            "mappings": receipt["mappings"],
            "report_summary": report_summary,
            "receipt": str(receipt_path),
            "steps_completed": len(runs),
        }


def _cmd_install(args: argparse.Namespace, config: dict[str, Any]) -> dict[str, Any]:
    bank = _require_file(args.bank, "custom ABIN bank")
    game_value = _config_path(args.game_data, config, "game_data")
    if not game_value:
        raise CliError("--game-data is required (or configure paths.game_data)")
    game = _require_dir(game_value, "game data directory")
    clips = _clip_rows(bank)
    clip_names = {row["name"] for row in clips}
    missing_targets = sorted(
        target for _, target in args.replace if target not in clip_names
    )
    if missing_targets:
        raise CliError(
            "replacement targets are absent from the custom bank: "
            + ", ".join(missing_targets)
        )

    destination_dir = game / "data" / "anim"
    destination = destination_dir / (
        args.asset_file_name or bank.name
    )
    fixture = _absolute(args.fixture)
    if not args.force:
        conflicts = [path for path in (destination, fixture) if path.exists()]
        if conflicts:
            raise CliError(
                "refusing to overwrite existing files without --force: "
                + ", ".join(map(str, conflicts))
            )
    animation = args.animation or args.replace[0][1]
    relative = destination.relative_to(game).as_posix()
    fixture_text = render_fixture(
        asset_name=args.asset_name,
        database_name=args.database_name,
        animation=animation,
        relative_bank_path=relative,
        replacements=args.replace,
    )
    if not args.dry_run:
        destination_dir.mkdir(parents=True, exist_ok=True)
        fixture.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(bank, destination)
        fixture.write_text(fixture_text, encoding="utf-8")
    return {
        "ok": True,
        "operation": "install",
        "bank": str(destination),
        "fixture": str(fixture),
        "sha256": _sha256(bank),
        "launch_argument": f"--skate3_trick_override_file={fixture}",
        "dry_run": args.dry_run,
        "fixture_text": fixture_text if args.dry_run else None,
    }


def _add_common_blender(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--blender", help="path to the Blender executable")
    parser.add_argument(
        "--dry-run", action="store_true", help="print commands without running them"
    )


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="skate3-anim",
        description="Skate 3 ABIN <-> Blender pipeline for legal local assets.",
    )
    parser.add_argument("--version", action="version", version=__version__)
    parser.add_argument("--config", help="path to skate3-anim.toml")
    parser.add_argument(
        "--json", action="store_true", help="emit one machine-readable JSON result"
    )
    commands = parser.add_subparsers(dest="command", required=True)

    doctor = commands.add_parser("doctor", help="check local dependencies")
    doctor.add_argument("--blender")
    doctor.set_defaults(handler=_cmd_doctor)

    clips = commands.add_parser("clips", help="list clips in an ABIN bank")
    clips.add_argument("--bank", required=True)
    clips.set_defaults(handler=_cmd_clips)

    to_blender = commands.add_parser(
        "to-blender", help="export one or more ABIN clips to a Blender file"
    )
    _add_common_blender(to_blender)
    to_blender.add_argument("--bank")
    to_blender.add_argument("--reference-bank")
    to_blender.add_argument("--rx2")
    to_blender.add_argument("--clip", action="append", required=True)
    to_blender.add_argument("--output", required=True)
    to_blender.add_argument("--preview-fps", type=int, default=0)
    to_blender.set_defaults(handler=_cmd_to_blender)

    from_blender = commands.add_parser(
        "from-blender",
        help="encode Blender actions into a minimal native-VBR ABIN bank",
    )
    _add_common_blender(from_blender)
    from_blender.add_argument("--blend", required=True)
    from_blender.add_argument("--reference-bank")
    from_blender.add_argument("--rx2")
    from_blender.add_argument(
        "--map",
        dest="mapping",
        type=_parse_mapping,
        action="append",
        required=True,
        metavar="ACTION,SOURCE[,OUTPUT]",
    )
    from_blender.add_argument("--output", required=True)
    from_blender.add_argument("--receipt")
    from_blender.add_argument("--armature", default="Skate3_RX2_Rig")
    mode = from_blender.add_mutually_exclusive_group()
    mode.add_argument("--board-only", action="store_true")
    mode.add_argument("--board-with-foot-targets", action="store_true")
    from_blender.add_argument("--include-bone", action="append", default=[])
    from_blender.add_argument(
        "--continuous-quaternion-bone", action="append", default=[]
    )
    from_blender.add_argument("--verify-tolerance", type=float, default=0.005)
    from_blender.add_argument(
        "--quantization-tolerance", type=float, default=0.001
    )
    from_blender.add_argument("--no-auto-expand", action="store_true")
    from_blender.set_defaults(handler=_cmd_from_blender)

    install = commands.add_parser(
        "install",
        help="copy a loose custom ABIN and generate a recomp replacement fixture",
    )
    install.add_argument("--bank", required=True)
    install.add_argument("--game-data")
    install.add_argument("--fixture", required=True)
    install.add_argument("--asset-name", required=True)
    install.add_argument("--database-name", required=True)
    install.add_argument("--animation")
    install.add_argument("--asset-file-name")
    install.add_argument(
        "--replace",
        action="append",
        type=_parse_replacement,
        required=True,
        metavar="SOURCE=TARGET",
    )
    install.add_argument("--force", action="store_true")
    install.add_argument("--dry-run", action="store_true")
    install.set_defaults(handler=_cmd_install)
    return parser


def _print_human(result: dict[str, Any]) -> None:
    operation = result.get("operation")
    if operation == "to-blender":
        print(f"Created Blender file: {result['output']}")
    elif operation == "from-blender":
        print(f"Created native-VBR ABIN: {result['output']}")
        if result.get("receipt"):
            print(f"Receipt: {result['receipt']}")
    elif operation == "install":
        print(f"Staged ABIN: {result['bank']}")
        print(f"Fixture: {result['fixture']}")
        print(f"Launch with: {result['launch_argument']}")
    elif "clips" in result:
        for clip in result["clips"]:
            print(
                f"{clip['name']}\t{clip['codec']}\t"
                f"{clip['frames']} frames\t{clip['fps']:.3f} fps"
            )
    elif "checks" in result:
        for name, check in result["checks"].items():
            state = "ok" if check["ok"] else "missing"
            print(f"{name}: {state} ({check.get('path') or 'not configured'})")
    else:
        print(json.dumps(result, indent=2))


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        config, config_path = _load_config(args.config)
        result = args.handler(args, config)
        result["config"] = str(config_path) if config_path else None
        if args.json:
            print(json.dumps(result, indent=2))
        else:
            _print_human(result)
        return 0 if result.get("ok", True) else 1
    except (CliError, OSError, ValueError, KeyError) as error:
        if getattr(args, "json", False):
            print(
                json.dumps(
                    {"ok": False, "error": str(error), "type": type(error).__name__},
                    indent=2,
                )
            )
        else:
            print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
