"""Final packaging pass. The original, gate-checked cook stays in OUT."""
import json
import os
import re
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

STORY = re.compile(r"sp01b|sp0[2-9]")
TOOLS = ("me_strip_upk", "me_pack_container")
FORMAT = "MPK1"
HEADER = struct.Struct("<4s7I3Q2I")
ENTRY = struct.Struct("<QIHHII")


def members(path):
    """Read only the directory of a hash-verified MPK1, for ownership and coverage."""
    with path.open("rb") as f:
        header = f.read(HEADER.size)
        if len(header) != HEADER.size:
            raise ValueError(f"short archive: {path}")
        magic, version, _, block, count, payloads, blocks, size, offset, start, length, _, _ = HEADER.unpack(header)
        strings = offset + count * ENTRY.size + payloads * 32 + blocks * 8
        if (magic != b"MPK1" or version != 1 or block != 65536 or not count or offset != HEADER.size
                or strings + size > start or start > min(length, 16 << 20) or length != path.stat().st_size):
            raise ValueError(f"invalid MPK1 directory: {path}")
        entries = f.read(count * ENTRY.size)
        f.seek(strings)
        paths = f.read(size)
        result = set()
        for _, pos, n, _, payload, _ in ENTRY.iter_unpack(entries):
            raw = paths[pos:pos+n]
            name = raw.decode("utf-8")
            if (payload >= payloads or len(raw) != n or paths[pos+n:pos+n+1] != b"\0"
                    or any(s in ("", ".", "..") for s in name.split("/"))
                    or any(c in name for c in "\\:\0\r\n") or name in result):
                raise ValueError(f"invalid MPK1 path in {path}")
            result.add(name)
        return result


def view(work, archives):
    """Paths visible through the game's mount points, including base chapters."""
    names = set()
    for name in archives:
        stem = name.removesuffix(".mepak")
        if stem != "base" and not STORY.fullmatch(stem):
            raise ValueError("unexpected archive " + name)
        prefix = "" if stem == "base" else stem + "/"
        names.update(prefix + p for p in members(work / "mepak" / name))
    return names


def prepare(work, out, config):
    from install import check_level_files, cleaned_chapters, shipped
    from release import EBOOT, MANIFEST, RECEIPT, digests

    host = work / "host"
    dest = work / "mepak"
    if out.resolve().is_relative_to(dest.resolve()) or dest.resolve().is_relative_to(out.resolve()):
        raise ValueError("packed output and loose stage must be separate")
    files = digests(out, skip=(MANIFEST, RECEIPT))
    # Validate the normal once rules. Keep all aliases in the virtual view.
    shipped(files, config)
    data = set(shipped(files, dict(config, once=[])))
    check_level_files(files, data, packing=True)
    cleaned_chapters(config, data)
    chapters = {c for c in config["chapters"] if STORY.fullmatch(c)}
    package = config.get("package")
    if package and (chapters != {package} or any(not p.startswith(package + "/") for p in data)):
        raise ValueError("chapter package contains data outside its chapter")
    if any(n.endswith(".mepak") for n in files):
        raise ValueError("expected loose cook, found an existing archive")
    if any(n.partition("/")[0] in {"save", "trial-save", "frames", *config.get("protect", [])} for n in data):
        raise ValueError("protected data in stage")
    if "loose_files.flag" in files:
        raise ValueError("loose_files.flag belongs on the card only")
    if dest.exists() and (dest.is_symlink() or not (dest / MANIFEST).is_file()):
        raise ValueError(f"unrecognized packed output {dest}")

    with tempfile.TemporaryDirectory(dir=work, prefix="pack-") as tmp:
        tmp = Path(tmp)
        stage = tmp / "install"
        stage.mkdir()
        roots = {}
        for name in sorted(files):
            path = Path(name)
            chapter = path.parts[0]
            source = out / name
            if (name in (EBOOT, "flight.route", "flight.watch") or path.suffix.lower() == ".vpk"
                    or (name in data and path.suffix.lower() in (".mp4", ".flag"))):
                target = stage / name
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source, target)
            elif name in data:
                key = chapter if chapter in chapters else "base"
                root = roots.setdefault(key, tmp / "inputs" / key)
                target = root / (path.relative_to(key) if key != "base" else path)
                target.parent.mkdir(parents=True, exist_ok=True)
                target.symlink_to(source.resolve())
        for chapter in chapters:
            if chapter not in roots or not (roots[chapter] / "levels.vlp").is_file():
                raise ValueError(f"missing level pack for {chapter}")
        if not roots:
            raise ValueError("no packed data")
        for key, root in sorted(roots.items()):
            if key != "base":
                stripped = tmp / "stripped" / key
                subprocess.run([host / TOOLS[0], "--in", root, "--out", stripped, "--rekey-alc"], check=True)
                root = stripped
            # Strip rekeys me-boot.id. Generate the index only once the final
            # package tables and stamps are in place, in the private input tree.
            if key != "base" or (root / "plain/TdGame.upk").is_file():
                mode = "shared" if key == "base" else "chapter"
                subprocess.run([host / TOOLS[1], "--animations", mode, root], check=True)
            if key == "base" and (root / "sp01_z0/plain/me-boot.id").is_file():
                subprocess.run([host / TOOLS[1], "--animations", "edge", root], check=True)
            archive = stage / (key + ".mepak")
            subprocess.run([host / TOOLS[1], "--root", root, "--out", archive, "--verify"], check=True)
            expected = {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}
            if members(archive) != expected:
                raise ValueError(f"{archive} does not cover its input")
        # A failed run cannot publish a receipt. Keep the last output until all
        # archives have passed their complete VFS round trip.
        (stage / MANIFEST).touch()
        if dest.exists():
            dest.rename(tmp / "previous")
        stage.rename(dest)


if __name__ == "__main__":
    prepare(Path(os.environ["WORK"]), Path(os.environ["OUT"]), json.loads(os.environ["ME_PACK_CONFIG"]))
