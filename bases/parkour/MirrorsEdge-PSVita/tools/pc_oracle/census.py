"""Record the actor table of the PC game (census.inl) at story checkpoints, with nobody playing.

    python census.py --data DATA --bin DIR --out DIR [--seconds 20] [--every 6] [--reach 20000]
                     [--mode d3d|nullrhi] MAP:CHECKPOINT...

Each run waits for its turn, gives way to a person who wants to play, and leaves
OUT/<map>.<checkpoint>.census.tsv. A run that exists is not made again. launch.py writes DATA/docs-run at
each start: give a folder of your own with links to `game`, `docs-template` and `human`.
"""
import argparse, ctypes, subprocess, sys, time
from pathlib import Path

import launch
from human import owner_waits

HERE = Path(__file__).resolve().parent


def wait_turn():
    """inject.exe holds the lock of the PC game while one runs, a minute or two. Wait for its end."""
    kernel32 = ctypes.WinDLL("kernel32")
    kernel32.OpenMutexW.restype = ctypes.c_void_p
    for _ in range(9000):
        h = kernel32.OpenMutexW(0x100000, False, ctypes.c_wchar_p(chr(92).join(("Local", "pc_oracle_launch"))))
        if not h:
            return
        kernel32.CloseHandle(ctypes.c_void_p(h))
        time.sleep(.1)
    sys.exit("the PC game stayed busy for 15 minutes")


def played(data):
    """A recording folder without its final file: a person plays now."""
    return [d.name for d in (data / "human/sessions").glob("*") if d.is_dir() and not (d / "session.json").exists()]


def low_priority():
    """The game itself gets the priority of launch.py --priority. Its time step is fixed, so a slow run gives the same table."""
    kernel32 = ctypes.WinDLL("kernel32")
    kernel32.GetCurrentProcess.restype = ctypes.c_void_p
    kernel32.SetPriorityClass(ctypes.c_void_p(kernel32.GetCurrentProcess()), 0x40)


def play(a, name, tape, level, point, seconds=300):
    """One run of the PC game from a checkpoint. a: data, bin, mode and out of the command line."""
    url = f"{level}?LoadCheckpoint={point}?Game=TdGame.TdSPStoryGame?AllowCPSaving=FALSE"
    for _ in range(20):
        wait_turn()
        if owner_waits() or played(a.data):
            sys.exit("a person plays; stopped")
        r = subprocess.run([sys.executable, str(HERE / "launch.py"), "--data", str(a.data), "--bin", str(a.bin), "--tape", str(tape),
                            "--map", url, "--mode", a.mode, "--physx", getattr(a, "physx", "on"), "--timeout", str(seconds), "--out", str(a.out / f"{name}.csv")]
                           + (["--priority", a.priority] if getattr(a, "priority", None) else []),
                           capture_output=True, text=True, errors="replace")
        said = r.stdout + r.stderr
        if "another run is active" not in said and "already running" not in said:
            break
        time.sleep(3)
    return r, said


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", type=Path, required=True)
    ap.add_argument("--bin", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--seconds", type=float, default=20)
    ap.add_argument("--every", type=int, default=6)
    ap.add_argument("--reach", type=float, default=20000)
    ap.add_argument("--mode", default="d3d", choices=("d3d", "nullrhi"))
    ap.add_argument("--tape", default="", help="extra tape lines before the table starts, separated by ';'")
    ap.add_argument("--views", type=Path, help="file of places to look from, `x y z yaw pitch` in game units, half a second each")
    ap.add_argument("--name", default="", help="added to the file names")
    ap.add_argument("starts", nargs="+")
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    low_priority()
    failed = 0
    for start in a.starts:
        level, point = start.split(":")
        name = f"{level}.{point}{a.name}"
        if (a.out / f"{name}.census.tsv").exists():
            continue
        tape = a.out / f"{name}.tape"
        extra = "".join(line.strip() + "\n" for line in a.tape.split(";") if line.strip())
        stay = f"ticks stay {round(a.seconds * 30)} 0 0\n"
        if a.views:
            views = [line.split() for line in a.views.read_text().splitlines() if line.strip()]
            stay = "".join(f"put - {x} {y} {z} {yaw}\nlook - {((int(pitch) + 32768) % 65536 - 32768) / 10430.378:.5f}\nticks v{i} 15 0 0\n" for i, (x, y, z, yaw, pitch) in enumerate(views))
        tape.write_text(f"ready r 900 20\n{extra}census {name} {a.every} {a.reach:g}\n{stay}")
        began = time.time()
        r, said = play(a, name, tape, level, point)
        table = a.out / f"{name}.census.tsv"
        rows = sum(1 for _ in open(table, encoding="utf-8")) if table.exists() else 0
        failed += not rows
        print(f"{name}: exit {r.returncode}, {rows} rows, {time.time() - began:.0f} s", flush=True)
        if not rows:
            print(said[-600:])
    return failed


if __name__ == "__main__":
    sys.exit(main())
