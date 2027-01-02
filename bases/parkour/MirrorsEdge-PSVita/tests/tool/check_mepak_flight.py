"""Retail integration gate for three disjoint Flight views (loose, stripped, MPK1)."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import tempfile


def play(player, data, stage, route, table, seed):
    routes = Path(__file__).resolve().parents[2] / "tools/routes"
    env = dict(os.environ, ME_ROUTE_TICKS="1", ME_ROUTE_STATE_HASH="1000",
               ME_STREAM_WATCH=str(routes / "flight.watch"),
               ME_ROUTE_SEED=str(seed),
               AMR_STREAM_UNITS="8192", ME_GC="indexed", ME_SP01_DATA=str(data),
               ME_LEVEL_PACK=str(stage / "levels.vlp"), ME_FLIGHT_STAGE=str(stage),
               ME_FLIGHT_AUDIO_BANKS=str(stage / "audio"), ME_CAST_CHARACTERS=str(stage / "characters"),
               ME_MATERIAL_FLIGHT=str(stage))
    # Unpaced speculative reads can finish on different game ticks on the
    # same host, even for the same archive. Replay one measured I/O schedule
    # across all three views. An explicit empty setting requests unpaced play.
    env.setdefault("ME_STREAM_CONSOLE", str(routes / "flight.console-stream.txt"))
    run = subprocess.run([player, data, stage, route, table], env=env, capture_output=True)
    if run.returncode:
        raise RuntimeError(run.stderr.decode(errors="replace")[-2000:])
    return check(table, stage, seed, run.stdout, run.stderr)


def check(table, stage, seed, stdout, stderr):
    world = [line for line in stderr.splitlines() if line.startswith(b"final world ")]
    blobs = re.findall(rb"^SP01 amb1=(\d+)/(\d+) bodies=\d+ misses= ", stdout, re.MULTILINE)
    if not blobs or any(used != total or used == b"0" for used, total in blobs):
        raise RuntimeError(f"missing AMB1 bodies for {stage} seed {seed}")
    rows = table.read_text(encoding="utf-8").splitlines()
    final = dict(zip(rows[0].split("\t"), rows[-1].split("\t")))
    errors = any(final[key] != "0" for key in ("deaths", "scripts", "natives", "order_errors"))
    if len(world) != 1 or errors or final["checkpoint"] != "Plaza" or final["result"] != "pass":
        raise RuntimeError(f"Flight failed for {stage} seed {seed}: {final}")
    result = [world[0].decode()]
    for suffix in [".ticks.csv", ".state.tsv", ".cameras.tsv"]:
        contents = Path(str(table) + suffix).read_bytes()
        if not contents:
            raise RuntimeError("empty trace")
        result.append(hashlib.sha256(contents).hexdigest())
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("player", "data", "route", "original", "compact", "packed"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    if args.packed.exists() or not args.packed.with_suffix(".mepak").is_file():
        parser.error("packed must be an absent sp01b directory beside sp01b.mepak")
    with tempfile.TemporaryDirectory() as work:
        for seed in range(1, 4):
            expected = None
            for i, stage in enumerate([args.original, args.compact, args.packed]):
                result = play(args.player, args.data, stage, args.route, Path(work) / f"{seed}-{i}.tsv", seed)
                print(seed, stage, *result, flush=True)
                if expected is not None and expected != result:
                    raise RuntimeError(f"state mismatch at seed {seed} in {stage}")
                expected = result


if __name__ == "__main__":
    main()
