"""Read and hash both AMR trees through the kit's serialized FTP helper."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil

from device import preflight, brief, host
from vita_ftp import Session, signal_safe

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("label", choices=("backup", "restore"))
args = parser.parse_args()
preflight()
evidence = brief / args.label
evidence.mkdir(exist_ok=False)
manifest = {}

def read_tree(ftp, parent, relative):
    listing = ftp.execute("list", parent)
    for row in listing.splitlines():
        match = re.fullmatch(r"([d-])\S+\s+\d+\s+\S+\s+\S+\s+(\d+)\s+\S+\s+\d+\s+\S+\s+(.+)", row)
        if not match:
            raise ValueError(f"{parent}: unrecognized listing {row!r}")
        kind, size, name = match.groups()
        if name in (".", "..") or "/" in name:
            raise ValueError(f"untrusted listing name {name!r}")
        remote = f"{parent}/{name}"
        path = relative / name
        key = str(path)
        if kind == "d":
            manifest[key] = {"directory": True}
            read_tree(ftp, remote, path)
            continue
        target = evidence / path
        target.parent.mkdir(parents=True, exist_ok=True)
        if shutil.disk_usage(evidence).free - int(size) < 40 * 1024**3:
            raise RuntimeError("40 GiB free floor")
        if not target.is_file() or target.stat().st_size != int(size):
            part = target.with_name(target.name + ".part")
            ftp.execute("get", remote, str(part))
            if part.stat().st_size != int(size):
                raise ValueError(f"{remote}: downloaded {part.stat().st_size} bytes, expected {size}")
            part.replace(target)
        with target.open("rb") as source:
            manifest[key] = {"bytes": int(size), "sha256": hashlib.file_digest(source, "sha256").hexdigest()}

with signal_safe(), Session(host, timeout=35, log=brief / "ftp.jsonl") as ftp:
    read_tree(ftp, "ux0:/app/AMRV00001", Path("AMRV00001"))
    read_tree(ftp, "ux0:/data/amr", Path("amr"))
(evidence / "manifest.json").write_text(json.dumps(manifest, sort_keys=True, indent=2) + "\n")
print(f"{args.label}: {sum('sha256' in entry for entry in manifest.values())} files, "
      f"{sum(entry.get('bytes', 0) for entry in manifest.values())} bytes", flush=True)
if args.label == "restore":
    reference = json.loads((brief / "backup/manifest.json").read_text())
    if manifest != reference:
        raise SystemExit(f"Read-back mismatches: {sorted(key for key in manifest.keys() | reference.keys() if manifest.get(key) != reference.get(key))}")
    print("ALL MATCH")
