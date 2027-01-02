"""Save naturally at W1 checkpoint export 484, then load in a fresh process."""
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zlib

from test_w1_package_release import compare_rows, pawn_bits


def run(binary, args):
    p = subprocess.run([binary, *map(str, args)], text=True, errors="replace",
                       env=dict(os.environ, AMR_BITDUMP="1"), capture_output=True)
    if p.returncode:
        sys.exit(f"checkpoint replay exited {p.returncode}\n{p.stderr}\n{p.stdout[-5000:]}")
    return p.stdout.splitlines()


def require(trace, substring):
    for line in trace:
        if substring in line:
            return line
    sys.exit(f"checkpoint replay missing {substring!r}")


def main(binary, unit_binary=None):
    packages = os.environ.get("AMR_W1_FIGHT_PACKAGES")
    coalesced = os.environ.get("AMR_W1_COALESCED")
    collision = os.environ.get("AMR_W1_COOKED_COLLISION_CACHE")
    if not all((packages, coalesced, collision)):
        print("W1 fight packages, coalesced file and cooked collision cache are required")
        return 77
    tape = Path(__file__).resolve().parents[1] / "replays" / "w1-shell-wave2-natural.input"
    counter = "f3840 compare int Engine.SeqCond_Increment SeqCond_Increment_2 [Prefabs] A=2 B=2"
    args = [packages, "--coalesced", coalesced, "--level-collision-cache", collision,
            "--level-collision", "2", "--collision-source", "cooked_flags", "--ticks",
            "3841", "--kismet-trace", "--input", tape.read_text(encoding="utf-8").strip()]
    with tempfile.TemporaryDirectory(prefix="amr-checkpoint-") as directory:
        for mode in ([], ["--release-packages"]):
            start = ["--level", "Chapter1_W1_P", "--start", "w1_blade_approach"]
            uninterrupted = run(binary, [*args, *mode, "--save-dir", directory, *start])
            require(uninterrupted, counter)
            # Storage only adds the save; play must not depend on --save-dir.
            without_storage = run(binary, [*args, *mode, *start])
            require(without_storage, counter)
            compare_rows(pawn_bits(without_storage), pawn_bits(uninterrupted),
                         f"with and without --save-dir {mode or 'retained'}")
            require(uninterrupted, 'SeqEvent_Touch_2 [Checkpoints] [0] "Touched" -> '
                                   'AliceGame.SeqAct_Checkpoint SeqAct_Checkpoint_3')
            require(uninterrupted, 'SeqAct_Checkpoint_3 [Checkpoints] [1] "Finished"')
            capture = require(uninterrupted, "checkpoint capture f")
            resume_at = int(re.search(r"checkpoint capture f(\d+)", capture)[1])
            assert resume_at == 1931, capture
            print(capture)
            print(require(uninterrupted, "checkpoint write OK "))
            save = Path(directory) / "Alice2Checkpoint.sav"
            archive = save.read_bytes()
            # TV-0029: the Save input snapshots the pawn's current location
            # before that tick's movement. It does not use PathNode_13.
            at = 0x19000 + 8
            (name_length,) = struct.unpack_from("<I", archive, at)
            location = at + 4 + name_length + 1 + 16
            xyz = struct.unpack_from("<3I", archive, location)
            pawn_pre_save = pawn_bits(uninterrupted)[resume_at - 2].split()[3:6]
            assert xyz == tuple(int(bits, 16) for bits in pawn_pre_save), xyz
            loaded = run(binary, [*args, *mode, "--save-dir", directory,
                                  "--resume-checkpoint-tape"])
            print(require(loaded, "checkpoint restored Chapter1_W1_P"))
            require(loaded, counter)
            compare_rows(pawn_bits(uninterrupted)[resume_at:], pawn_bits(loaded),
                         f"fresh process resume {mode or 'retained'}")
            loaded_again = run(binary, [*args, *mode, "--save-dir", directory,
                                        "--resume-checkpoint-tape"])
            require(loaded_again, "checkpoint restored Chapter1_W1_P")
            require(loaded_again, counter)
            compare_rows(pawn_bits(loaded), pawn_bits(loaded_again),
                         f"independent process resumes {mode or 'retained'}")
            print(f"W1 uninterrupted and two cold loads match all frames {resume_at + 1}–3841")

        title = [packages, "--coalesced", coalesced, "--level", "AliceEntry", "--start",
                 "playerstart", "--ticks", "54", "--input", "ui_accept:40-41",
                 "--save-dir", directory, "--release-packages"]
        continued = run(binary, title)
        require(continued, "Title Continue: restoring Chapter1_W1_P")
        require(continued, "checkpoint restored Chapter1_W1_P")
        if unit_binary:
            case = "scenario_checkpoint_title_continue_twice_in_one_process"
            witness = subprocess.run(
                [unit_binary, case], check=True, text=True, stdout=subprocess.PIPE,
                env=dict(os.environ, AMR_W1_TITLE_SAVE_FIXTURE=directory))
            print(witness.stdout, end="")
            require(witness.stdout.splitlines(), f"PASS {case}")
        broken = bytearray(save.read_bytes())
        broken[-1] ^= 1
        save.write_bytes(broken)
        invalid = run(binary, title)
        assert not any("Title Continue: restoring" in line for line in invalid)
        print("Title Continue loads a valid save and rejects a corrupt checksum")

        def seal(data):
            struct.pack_into("<I", data, 20, 0)
            struct.pack_into("<I", data, 20, zlib.crc32(data))
            save.write_bytes(data)

        core = bytearray(archive)
        core[28] = ord("a") if core[28] != ord("a") else ord("b")
        seal(core)
        mismatch = run(binary, title)
        assert not any("Title Continue: restoring" in line for line in mismatch)
        pack = bytearray(archive)
        core_len = struct.unpack_from("<I", pack, 24)[0]
        pack_data = 24 + 4 + core_len
        pack[pack_data + 4] ^= 1
        seal(pack)
        mismatch = run(binary, title)
        assert not any("Title Continue: restoring" in line for line in mismatch)
        fields = bytearray(archive)
        pack_len = struct.unpack_from("<I", fields, pack_data)[0]
        manager_data = pack_data + 4 + pack_len + 4
        struct.pack_into("<I", fields, manager_data, 0x7FFFFFFF)
        seal(fields)
        malformed = run(binary, title)
        require(malformed, "Title Continue unavailable:")
        assert not any("Title Continue: restoring" in line for line in malformed)
        print("Title Continue rejects checksummed foreign identities and malformed subrecords")
    return 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
