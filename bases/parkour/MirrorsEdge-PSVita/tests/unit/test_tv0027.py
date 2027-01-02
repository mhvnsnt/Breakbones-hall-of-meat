"""Run the cooked-data TV-0027 vectors against the compiled VoT_05 image."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

from test_tv0009 import find_input


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--packages", default=os.environ.get("AMR_SPHINX_PACKAGES"))
    parser.add_argument("--fixture")
    args = parser.parse_args()
    ancestors = Path(__file__).resolve().parents
    packages = find_input(args.packages, [p / "amr-data/packages-all" for p in ancestors])
    fixture = find_input(args.fixture, [p / "exchange/tests/TV-0027.json" for p in ancestors])
    if not packages or not fixture:
        parser.error("TV-0027 and unpacked packages are required")
    cases = {c["id"]: c for c in json.loads(fixture.read_text(encoding="utf-8"))["cases"]}
    lines, expected = [], {}
    authored = cases["authored-opcode-19-instances"]
    for export, word in zip(authored["inputs"]["exports"], authored["expected"]["node_words"]):
        name = f"node-{export}"
        lines.append(f"{name} node-word {export}")
        expected[name] = {"node_word": word.upper().replace("0X", "0x")}
    grunt = cases["grunt-without-health-event-table"]
    lines.append("health health-table")
    expected["health"] = {"health_event_package_count": str(grunt["expected"]["health_event_package_count"])}
    run = subprocess.run([str(args.driver.resolve()), str(packages)], input="\n".join(lines) + "\n",
                         text=True, capture_output=True, check=True)
    failures = 0
    for line in run.stdout.splitlines():
        name, *fields = line.split("\t")
        actual = dict(field.split("=", 1) for field in fields)
        for key, want in expected.pop(name).items():
            if actual.get(key) != want:
                failures += 1
                print(f"{name}: {key} expected {want} got {actual.get(key)}")
    failures += len(expected)
    for name in expected:
        print(f"{name}: no result")
    print(f"TV-0027 cooked checks passed {len(lines) - failures}/{len(lines)}" if not failures else "")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
