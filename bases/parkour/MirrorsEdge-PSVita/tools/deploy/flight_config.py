"""Generate a separate QA configuration from the Flight release recipe."""
import argparse
import json
from pathlib import Path


def configure(config, work):
    old = Path(config["work"]).expanduser().resolve()
    work = work.expanduser().resolve()
    if old == work or old in work.parents or work in old.parents:
        raise ValueError("use a separate work directory")
    if work.exists() and any(work.iterdir()):
        raise ValueError("choose a new QA work directory, then reuse the generated configuration")

    def relocate(name):
        return str(work / Path(name).expanduser().resolve().relative_to(old))

    config["out"] = relocate(config["out"])
    config["makes"] = list(map(relocate, config["makes"]))
    config["cook"]["tools"] = list(map(relocate, config["cook"]["tools"]))
    config["work"] = str(work)
    build = next(step for step in config["build"] if step["name"] == "vita")
    build["run"] = (
        'export VITASDK="$HOME/vitasdk" PATH="$HOME/vitasdk/bin:$PATH"\n'
        'cmake -S "$SRC" -B "$WORK/vita" -G Ninja -DCMAKE_BUILD_TYPE=Release '
        '-DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" '
        '-DME_VITA=ON -DME_AUTO_PLAYER=ON -DAMR_VITA_HEAP_MIB=272\n' + build["run"])
    config["pack"] += '\ncp "$SRC/tools/routes/flight.route" "$OUT/flight.route"'
    config.setdefault("env", {}).update(JOBS="2", TEST_JOBS="2")
    return config


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path)
    parser.add_argument("work", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    qa = configure(json.loads(args.base.read_text(encoding="utf-8")), args.work)
    with args.output.open("x", encoding="utf-8") as file:
        json.dump(qa, file, indent=2)
