#!/usr/bin/env python3
"""Remove one chapter from a mounted card. The base release and unlisted files stay.

    python take-off-package.py CONFIG plan|remove --drive FOLDER [--files-at WSL_ROOT]

Run install.py with the base configuration to verify and eject afterwards.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

import install
import mepak
from release import MANIFEST, RECEIPT, Refused, identity, parse_manifest


def remove(console, config, *, plan):
    chapter = config.get("package", "")
    if "base" not in config or not mepak.STORY.fullmatch(chapter) or config.get("chapters") != [chapter]:
        raise Refused("expected one chapter package on top of a release")
    receipt, manifest = install.on_card(config)
    base = console.get(MANIFEST)
    green = console.get(RECEIPT)
    metadata = json.loads(green or b"{}")
    if (not base or metadata.get("id") != identity(metadata)
            or metadata.get("manifest_sha256") != hashlib.sha256(base).hexdigest()):
        raise Refused("no whole base release on the card")
    here, _ = install.console_state(console)
    source = Path(config["out"]).expanduser() / MANIFEST
    local = parse_manifest(source.read_text(encoding="utf-8")) if source.is_file() else {}
    names = set(here) | set(local)
    archive = chapter + ".mepak"
    if archive in names:
        names.add(archive + ".part")
    shared = {n.casefold() for n in parse_manifest(base.decode())}
    protected = tuple(p.rstrip("/").casefold() + "/" for p in config.get("protect", []))
    data = console.real(config["data"]).resolve()
    if data != console.real(config["data"]):
        raise Refused("linked data root")
    targets = []
    for name in sorted(names):
        if (not (name.startswith(chapter + "/") or name in (archive, archive + ".part"))
                or any(c in name for c in "\\:\r\n\0") or any(p in ("", ".", "..") for p in name.split("/"))
                or name.casefold() in shared or name.casefold().startswith(protected)):
            raise Refused("not exclusively owned by this chapter: " + name)
        path = data / name
        if path.resolve() != path:
            raise Refused("linked path in chapter: " + name)
        if console.size(name) is not None and not name.lower().endswith(".flag"):
            # Check every target before deleting even the receipt. The on-card
            # manifest describes the installed version if a newer cook exists.
            if name != archive + ".part" and console.sha256(name) != here.get(name, local.get(name)):
                raise Refused("modified chapter file, leaving package installed: " + name)
            targets.append(name)
    print(f"{chapter}: {len(targets)} files, {sum(console.size(n) for n in targets)} bytes")
    if plan:
        return
    before = install.protected(console, config)
    console.delete(receipt)
    for name in targets:
        console.delete(name)
    console.delete(manifest)
    for folder in sorted({p for n in targets for p in (data / n).parents if p != data and data in p.parents},
                         key=lambda p: len(p.parts), reverse=True):
        if folder.is_dir() and not any(folder.iterdir()):
            folder.rmdir()
    if (console.get(RECEIPT) != green or console.get(MANIFEST) != base or install.protected(console, config) != before):
        raise Refused("the base or saves changed")
    print("chapter removed, saves and base receipt unchanged")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", type=Path)
    parser.add_argument("action", choices=("plan", "remove"))
    parser.add_argument("--drive", required=True)
    parser.add_argument("--files-at")
    parser.add_argument("--tools", type=Path, help="directory of this script (for existing card wrappers)")
    parser.add_argument("--mepak", action="store_true", help="require a packed chapter")
    args = parser.parse_args()
    if args.tools and args.tools.resolve() != Path(__file__).resolve().parent:
        raise Refused("run the script from the requested tools directory")
    config = json.loads(args.config.read_text(encoding="utf-8"))
    if args.files_at:
        install.at_wsl(config, args.files_at)
    if args.action == "remove" and config.get("guard"):
        if subprocess.run([*config.get("linux", []), "bash", "-c", config["guard"]]).returncode:
            raise Refused("the guard command refused the console")
    console = install.Drive(config, args.drive)
    if args.mepak:
        name = config.get("package", "") + ".mepak"
        if not mepak.STORY.fullmatch(name[:-6]) or all(console.size(n) is None for n in (name, name + ".part")):
            raise Refused("no packed chapter on the card")
    remove(console, config, plan=args.action == "plan")


if __name__ == "__main__":
    try:
        main()
    except (Refused, OSError, ValueError) as e:
        sys.exit(f"refused: {e}")
