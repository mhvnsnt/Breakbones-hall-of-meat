"""Replay the natural W1 fight with and without releasing package storage.

With a second amr_world path, also check parity with that reference binary.
"""
import os
import re
from pathlib import Path
import subprocess
import sys


def pawn_bits(trace):
    return [line for line in trace if line.startswith("bits f")]


def compare_rows(expected, actual, label):
    if len(expected) != len(actual):
        sys.exit(f"{label}: different row counts {len(expected)} and {len(actual)}")
    for a, b in zip(expected, actual):
        if a != b:
            sys.exit(f"{label}: first differing rows\n{a}\n{b}")


def events(trace):
    prefix = re.compile(r"^(  f|stream f|ui-bits f)[0-9]")
    return [line for line in trace if prefix.match(line)]


def replay(binary, args):
    traces = []
    env = dict(os.environ, AMR_BITDUMP="1")
    for mode in ([], ["--release-packages"]):
        manifest = os.environ.get("AMR_W1_NATIVE_RETENTION")
        if mode and manifest:
            mode += ["--native-retention", manifest]
        run = subprocess.run([binary, *args, *mode], env=env, encoding="utf-8",
                             errors="replace", capture_output=True)
        if run.returncode:
            sys.exit(run.stderr or run.stdout[-4000:])
        traces.append(run.stdout.splitlines())
    return traces


def main():
    packages = os.environ.get("AMR_W1_FIGHT_PACKAGES")
    coalesced = os.environ.get("AMR_W1_COALESCED")
    collision = os.environ.get("AMR_W1_COOKED_COLLISION_CACHE")
    if not all((packages, coalesced, collision)):
        print("W1 fight packages, coalesced file and cooked collision cache are required")
        return 77
    tape = Path(__file__).resolve().parents[1] / "replays" / "w1-shell-wave2-natural.input"
    args = [
        packages, "--coalesced", coalesced, "--level", "Chapter1_W1_P",
        "--start", "w1_blade_approach", "--level-collision-cache", collision,
        "--level-collision", "2", "--collision-source", "cooked_flags", "--ticks",
        "3950", "--every", "1", "--kismet-trace", "--memory",
        "--input", tape.read_text(encoding="utf-8").strip(),
    ]
    compare_reference = len(sys.argv) > 2
    tapes = replay(sys.argv[1], args)
    bits = [pawn_bits(trace) for trace in tapes]
    if any(len(rows) != 3950 for rows in bits):
        sys.exit(f"expected 3950 bit rows per run, got {[len(rows) for rows in bits]}")
    compare_rows(*bits, "retained vs released packages")
    if compare_reference:
        reference = replay(sys.argv[2], args)
        for i, mode in enumerate(("retained", "released")):
            compare_rows(pawn_bits(reference[i]), bits[i], f"{mode} packages, pawn bits")
            compare_rows(events(reference[i]), events(tapes[i]), f"{mode} packages, Kismet, streaming and UI")
        print("Portable and reference builds match pawn bits, Kismet and streaming events, and UI bits")
    for trace in tapes:
        for event in (
            "f3840 compare int Engine.SeqCond_Increment SeqCond_Increment_2 [Prefabs] A=2 B=2",
            "f3902 activate Engine.SeqAct_FinishSequence SeqAct_FinishSequence_14 [Prefabs]",
            "stream f2 Chapter1_W1_VoT_06_NPC loaded 1",
            "script error groups 0",
        ):
            if not any(event in line for line in trace):
                sys.exit(f"missing replay result: {event}")
        for frame, shell in ((1608, 4), (1748, 5)):
            if not any(f"f{frame} melee " in line and "breakable TakeDamage" in line
                       and f".GameBreakableActor_{shell} " in line
                       and "dispatched=1 collides=0 hidden=1" in line for line in trace):
                sys.exit(f"breakable {shell} did not lose collision at frame {frame}")
    reopens = [line for line in tapes[1] if line.startswith("gameplay package reopens ")]
    if reopens != ["gameplay package reopens 0"]:
        sys.exit(f"expected zero gameplay package reopens with release enabled, got {reopens}")
    if not any(line.startswith("native package at end Chapter1_W1_VoT_06_NPC AnimSequence retained ")
               and line.endswith(", released 1") for line in tapes[1]):
        sys.exit("streamed NPC package did not retain animation exports")
    print("Both package modes match all 3950 bit rows and finish the W1 fight with zero reopens")
    return 0


if __name__ == "__main__":
    sys.exit(main())
