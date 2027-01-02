"""Run with a retail game directory and optional integer seed. Requires numpy, pefile and unicorn."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile


def verify(game, seed):
    here = Path(__file__).resolve().parent
    src = here.parents[1] / "src"
    compiler = os.environ.get("CXX", "c++")
    exe = game / "Binaries/MirrorsEdge.exe"
    cache = game / "TdGame/CookedPC/RefShaderCache-PC-D3D-SM3.upk"
    with tempfile.TemporaryDirectory() as work:
        def build(name, unit, *flags):
            output = Path(work) / (name + (".exe" if os.name == "nt" else ""))
            subprocess.run([compiler, "-std=c++17", "-O2", "-Werror", "-ffp-contract=off",
                            *flags, "-I", src, here / (unit + ".cpp"), "-o", output], check=True)
            return output

        header = (src / "core/me_exposure.h").read_text(encoding="utf-8")
        mutants = []
        for name, old, new in [
            ("clip", "double(last) + step", "s.bound(last + step)"),
            ("speed", "s.speed_up, 2.5f", "s.speed_up, 3.f"),
            ("nan", "std::isnan(rgb[0])", "false"),
        ]:
            if header.count(old) != 1:
                raise ValueError("unavailable mutation " + name)
            folder = Path(work) / (name + "-include")
            (folder / "core").mkdir(parents=True)
            (folder / "core/me_exposure.h").write_text(header.replace(old, new), encoding="utf-8")
            mutants.append(build(name, "exposure", "-I", folder, "-I", src / "core"))
        subprocess.run([sys.executable, here / "exposure.py", exe, build("exposure", "exposure"),
                        seed or "0xed0780", *mutants], check=True)
        subprocess.run([sys.executable, here / "grade.py", cache, build("grade", "grade"),
                        seed or "0x6a061c8"], check=True)


if __name__ == "__main__":
    verify(Path(sys.argv[1]), sys.argv[2] if len(sys.argv) > 2 else None)
