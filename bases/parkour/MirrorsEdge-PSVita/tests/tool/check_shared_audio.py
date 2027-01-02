"""Check the AliceGame supplement against an unpacked PS3 cook and two exports.

The test reads the two outputs without invoking FFmpeg. See docs/W1_SHARED_AUDIO.md.
"""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from amr_stage_pack import parse_audio_manifest  # noqa: E402


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def verify_selection(tool, packages, root):
    trace = root / "trace.log"

    def run(*options, ok=True):
        cmd = [tool, "--packages", packages, "--shared-cues", trace, *options]
        result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        require((result.returncode == 0) == ok, result.stdout[-800:])
        return result.stdout

    left = b"audio f59 empty cue=AliceGame.FOLEY_Steps.sfx_fs_rock01_Cue "
    right = b"(no converted asset for AliceGame.FOLEY_Steps.sfx_fs_rock05)"
    request = left + right
    # Ignore unrelated records, deduplicate repeated requests and collect every
    # possible random leaf, even when only one leaf was chosen by the replay.
    trace.write_bytes(b"audio f0 empty cue=Other.Test (cue has no FirstNode)\r\n" +
                      (request + b"\r\n") * 2)
    for locale in ("INT", "FRA"):
        require(b"shared audio: 1 AliceGame cues, 9 unique waves\n" in
                run("--list", "--locale", locale), "missing rock variants")
    for args in (("--limit", "1"), ("--format", "pcm"), ("--wave", "A.B")):
        run("--list", *args, ok=False)
    occupied = root / "occupied"
    occupied.mkdir()
    original = occupied / "audio-manifest.txt"
    original.write_bytes(b"existing\n")
    run("--convert", "--out", occupied, ok=False)
    run("--convert", "--out", original, ok=False)
    require(original.read_bytes() == b"existing\n", "existing manifest changed")
    for bad in (b"", request.replace(b"rock01_Cue", b"unknown_Cue"),
                request.replace(b"rock05", b"rock99"),
                request + b"\n" + left + b"(no converted asset for AliceGame.SFX_Combat.sfx_focus_on)"):
        trace.write_bytes(bad)
        run("--list", ok=False)
    trace.unlink()
    run("--list", ok=False)


def snapshot(folder):
    manifest = folder / "audio-manifest.txt"
    files = {"audio-manifest.txt": hashlib.sha256(manifest.read_bytes()).digest()}
    leaves = set()
    for row in parse_audio_manifest(manifest)["rows"]:
        require(row["package"] == "AliceGame" and row["codec"] == "ima",
                "expected non-localized AliceGame IMA effects")
        rel = row["file"]
        require(rel.startswith("files/shared_") and rel.endswith(".ima"),
                "shared payload can collide with level assets")
        data = (folder / rel).read_bytes()
        require(len(data) == row["bytes"], f"incorrect size for {rel}")
        files[rel] = hashlib.sha256(data).digest()
        leaves.add(row["object"])
    required = {f"FOLEY_Steps.sfx_fs_rock{i:02d}" for i in range(1, 10)}
    required.update(("SFX_Combat.sfx_focus_on", "SFX_Combat.sfx_focus_off"))
    require(required <= leaves, "missing expected W1 footsteps or lock-on effects")
    require(set(files) == {p.relative_to(folder).as_posix() for p in folder.rglob("*") if p.is_file()},
            "unexpected files in the supplement")
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("tool", "packages", "fra", "int"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        verify_selection(args.tool.resolve(), args.packages, Path(tmp))
    fra = snapshot(args.fra)
    require(fra == snapshot(args.int), "shared payloads or manifests differ between FRA and INT")
    print(f"Verified shared cue selection, output isolation and {len(fra) - 1} identical IMA files")


if __name__ == "__main__":
    main()
