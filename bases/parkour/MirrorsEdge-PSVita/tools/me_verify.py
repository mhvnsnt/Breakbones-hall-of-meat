"""GOG host integration check, using expanded packages outside the checkout."""
import argparse
import csv
import hashlib
import os
import subprocess
from collections import Counter
from pathlib import Path

from me_unpack import check


SCRIPTS = ("Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame")


def verify(build, plain, output):
    output = output.resolve()
    check(not output.is_relative_to(Path(__file__).resolve().parents[1]),
          "write reports outside the repository")
    output.mkdir(parents=True, exist_ok=True)

    def run(tool, mode, *args):
        result = subprocess.run([build / tool, plain, *args], check=True, timeout=120,
                                env=dict(os.environ, AMR_PACKAGE_MODE=mode), stdout=subprocess.PIPE)
        return result.stdout.splitlines()

    previous = None
    for mode in ("stream", "whole"):
        print(mode, *[line.decode() for line in run("me_smoke", mode)], sep="\n")
        scripts = run("amr_inspect", mode, *SCRIPTS, "--check-script-boundaries", "--script-digests")
        instances = run("amr_instances", mode, *SCRIPTS, "--census")
        digests = [line for line in scripts if line.startswith(b"script-sha256\t")]
        census = [line for line in instances if line.startswith(b"census ")]
        check(len(digests) == 11816 and len(census) == 29292, "incomplete census")
        print(hashlib.sha256(b"\n".join(digests) + b"\n").hexdigest(), census[-1].decode())
        check(previous is None or previous == (digests, census), "stream and whole disagree")
        previous = digests, census
    native_path = output / "native_matrix.csv"
    run("amr_natives", "stream", *SCRIPTS, "--core-bindings", "--csv", native_path)
    with native_path.open(encoding="utf-8", newline="") as f:
        reader = csv.DictReader(f)
        rows = list(reader)
    td = [row for row in rows if row["package"] == "TdGame"]
    check(len(rows) == 2254 and len(td) == 469 and
          len({(r["class"], r["function"]) for r in td}) == len(td), "native inventory mismatch")
    with (output / "tdgame_matrix.csv").open("w", encoding="utf-8", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=reader.fieldnames)
        writer.writeheader()
        writer.writerows(td)
    print("TdGame", len(td), dict(Counter(r["static_evidence"] for r in td)),
          dict(Counter(r["core_registry"] for r in td)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("plain", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    verify(args.build.resolve(), args.plain.resolve(), args.output)
