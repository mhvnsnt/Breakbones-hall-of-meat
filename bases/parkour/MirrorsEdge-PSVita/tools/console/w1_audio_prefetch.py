"""Build the optional W1 startup read list from a verified host audio trace."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from amr_stage_pack import parse_audio_manifest  # noqa: E402


def startup_files(trace_bytes):
    """Return unique paths in request order, suitable for the Vita preloader."""
    files = []
    for line in trace_bytes.splitlines():
        if not line.startswith(b"ima startup "):
            continue
        match = re.fullmatch(rb"ima startup f[012] (files/[A-Za-z0-9_-]{1,64}\.ima)", line)
        if not match:
            raise ValueError(f"Malformed W1 IMA request {line!r}")
        path = match[1].decode("ascii")
        if path in files or len(files) == 32:
            raise ValueError(f"Unexpected or duplicate W1 IMA request {path}")
        files.append(path)
    if not files:
        raise ValueError("No W1 startup IMA requests in the host trace")
    return files


def write_prefetch_plan(audio_dir, trace_bytes):
    """Emit a derived index after computing pack-id, just like the other caches."""
    audio_dir = Path(audio_dir)
    pack = (audio_dir.parent / "pack-id").read_bytes()
    if not re.fullmatch(rb"[0-9a-f]{64}\n", pack):
        raise ValueError("Invalid W1 pack-id")
    manifest = parse_audio_manifest(audio_dir / "audio-manifest.txt")
    assets = {row["file"]: row for row in manifest["rows"]}
    files = startup_files(trace_bytes)
    body = bytearray()
    total = 0
    for path in files:
        row = assets.get(path)
        if not row or row["codec"] != "ima":
            raise ValueError(f"Unexpected W1 IMA request {path}")
        total += row["bytes"]
        if total > 10 * 1024 * 1024:
            raise ValueError("W1 startup audio exceeds the 10 MiB limit")
        payload = audio_dir / path
        if payload.stat().st_size != row["bytes"]:
            raise ValueError(f"Wrong W1 IMA payload length for {path}")
        digest = hashlib.sha256(payload.read_bytes()).hexdigest()
        body.extend(f"{row['bytes']} {digest} {path}\n".encode("ascii"))
    header = (b"AMR-IMA1 Chapter1_W1_P " + pack.rstrip() + b" " +
              hashlib.sha256(body).hexdigest().encode("ascii") + b"\n")
    (audio_dir / "w1-prefetch.txt").write_bytes(header + body)
    return {"files": len(files), "bytes": total, "plan_bytes": len(header) + len(body)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("audio_dir", type=Path)
    parser.add_argument("trace", type=Path)
    args = parser.parse_args()
    print(json.dumps(write_prefetch_plan(args.audio_dir, args.trace.read_bytes())))
