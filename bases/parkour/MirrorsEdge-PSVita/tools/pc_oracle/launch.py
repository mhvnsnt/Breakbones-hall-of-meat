"""The only way to start the PC game for a recording.

    python launch.py --data <pc-oracle dir> --tape <tape> --out <trace.csv> [--mode nullrhi|d3d]

The game runs on a private desktop that is never shown. D3D9 has no device
there, so --mode d3d uses the current desktop with a 640x360 window placed
outside every monitor. Windowed mode is forced in process, Documents points at a throwaway copy, and the
process is killed on timeout on any
display mode change, or if a window touches a monitor. inject.exe never
resumes the game if one of the guards is missing.

The game plays its films and its sound, as the player's does. A manifest beside the recording (manifest.py)
says so; --silent leaves both out, and `gate.py night` refuses such a recording.
"""
import argparse, ctypes, hashlib, os, re, shutil, subprocess, sys, time
from pathlib import Path

import human
import manifest

EXE_SHA = "58de3df21f40e9953e00be92f7749097832bad02e5b657d8485cdb61f360a3dd"
MAX_SECONDS = 120


def windowed_ini(path):
    raw = path.read_bytes()
    enc = "utf-16" if raw[:2] in (b"\xff\xfe", b"\xfe\xff") else "latin-1"
    text = raw.decode(enc)
    for key, value in (("Fullscreen", "False"), ("AllowD3D10", "False"), ("ResX", "640"), ("ResY", "360"),
                       ("UseVsync", "False")):
        text = re.sub(rf"(?im)^{key}=.*?(\r?)$", rf"{key}={value}\1", text)
    path.write_bytes(text.encode(enc))
    if re.search(r"(?im)^Fullscreen=True", text):
        sys.exit("ini still asks for full screen")


def game_processes():
    out = subprocess.run(["tasklist", "/fi", "imagename eq MirrorsEdge.exe", "/fo", "csv", "/nh"],
                         capture_output=True, text=True, errors="replace").stdout
    return [l for l in out.splitlines() if "MirrorsEdge.exe" in l]


PRIORITY = {"idle": 0x40, "below": 0x4000, "normal": 0x20, "above": 0x8000}


def set_priority(pid, name):
    """False when the process is gone or refuses."""
    kernel32 = ctypes.WinDLL("kernel32")
    kernel32.OpenProcess.restype = ctypes.c_void_p
    h = kernel32.OpenProcess(0x1200, False, pid)  # PROCESS_SET_INFORMATION and PROCESS_QUERY_LIMITED_INFORMATION
    if not h:
        return False
    h = ctypes.c_void_p(h)
    done = kernel32.SetPriorityClass(h, PRIORITY[name]) and kernel32.GetPriorityClass(h) == PRIORITY[name]
    kernel32.CloseHandle(h)
    return bool(done)


def owner_waits():
    """human.py holds this name while a person wants to play. Every automatic run gives way at once."""
    kernel32 = ctypes.WinDLL("kernel32")
    kernel32.OpenMutexW.restype = ctypes.c_void_p
    h = kernel32.OpenMutexW(0x100000, False, ctypes.c_wchar_p("Local\\pc_oracle_owner"))
    if h:
        kernel32.CloseHandle(ctypes.c_void_p(h))
    return bool(h)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", type=Path, required=True)
    source = ap.add_mutually_exclusive_group(required=True)
    source.add_argument("--tape", type=Path)
    source.add_argument("--route", type=Path)
    ap.add_argument("--watch-sequence", default="", help="log counters and object values in this sequence path")
    ap.add_argument("--checkpoint", help="start a route at this story checkpoint")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--mode", choices=("nullrhi", "d3d"), default="nullrhi")
    ap.add_argument("--map", default="Tutorial_p")
    ap.add_argument("--timeout", type=int, default=75)
    ap.add_argument("--no-fixed-step", action="store_true", help="control run: leave out -BENCHMARK")
    ap.add_argument("--hz", type=int, default=30, help="fixed step rate; the console runs at 30")
    ap.add_argument("--bin", default="bin", help="directory of the recorder build, inside --data")
    ap.add_argument("--physx", choices=("on", "off"), default="on", help="PhysX effects")
    ap.add_argument("--silent", action="store_true", help="no films and no sound; the gate refuses the recording")
    ap.add_argument("--priority", choices=tuple(PRIORITY), help="of the game; without it, the one that inject.exe gives (below)")
    ap.add_argument("--extra", nargs="*", default=[], help="extra switches, without the leading dash")
    a = ap.parse_args()
    if a.route:
        if not a.checkpoint or not re.fullmatch(r"[a-zA-Z0-9_-]+", a.checkpoint) or a.hz != 60 or a.no_fixed_step:
            ap.error("--route requires --checkpoint NAME --hz 60 and fixed step")
        a.map += f"?LoadCheckpoint={a.checkpoint}?Game=TdGame.TdSPStoryGame?AllowCPSaving=FALSE"
    data = a.data.resolve()
    exe = data / "game/Binaries/MirrorsEdge.exe"
    if hashlib.sha256(exe.read_bytes()).hexdigest() != EXE_SHA:
        sys.exit("unexpected MirrorsEdge.exe; every hook address is for GOG 41238")
    if game_processes():
        sys.exit("a MirrorsEdge.exe is already running; not starting another")
    docs = data / "docs-run"
    if docs.exists():
        shutil.rmtree(docs)
    shutil.copytree(data / "docs-template", docs)
    windowed_ini(docs / "EA Games/Mirror's Edge/TdGame/Config/TdEngine.ini")
    # The game throws an ini away that does not name the dates of its default files.
    human.keep_settings(docs, data / "game", {"on": "True", "off": "False"}[a.physx])
    a.out.parent.mkdir(parents=True, exist_ok=True)
    log = a.out.with_suffix(".log")
    env = dict(os.environ, ORACLE_DOCS=str(docs), ORACLE_LOG=str(log.resolve()),
               ORACLE_TAPE=str((a.tape or a.route).resolve()),
               ORACLE_SEQUENCE=a.watch_sequence, ORACLE_ROUTE=a.checkpoint if a.route else "", ORACLE_TRACE=str(a.out.resolve()),
               ORACLE_SHOTS=str(a.out.resolve().parent), ORACLE_HZ=str(a.hz))
    args = [a.map] + ["-nostartupmovies", "-nosound"] * a.silent + ["-unattended", "-WINDOWED", "-ResX=640", "-ResY=360"]
    if not a.no_fixed_step:
        args.append("-BENCHMARK")
    env.pop("ORACLE_OFFSCREEN", None)
    if a.mode == "nullrhi":
        args.append("-nullrhi")
    else:
        env["ORACLE_OFFSCREEN"] = "1"
    args += ["-" + x for x in a.extra]
    env["ORACLE_CMDLINE"] = " ".join(args)  # retail drops argv; see recorder.cpp
    began = time.time()
    if owner_waits():
        sys.exit("a person plays; not starting")
    r = subprocess.Popen([str(data / a.bin / "inject.exe"), str(min(a.timeout, MAX_SECONDS)),
                          str(data / a.bin / "recorder.dll"), str(exe)],
                         env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    raised = not a.priority
    while True:
        try:
            said = r.communicate(timeout=.3)[0]
            break
        except subprocess.TimeoutExpired:
            if owner_waits() or time.time() - began > MAX_SECONDS + 30:
                r.kill()  # the game is in its job and ends with it
            elif not raised:  # no other game runs: this program refuses to start beside one
                raised = any(set_priority(int(l.split('","')[1]), a.priority) for l in game_processes())
    print(f"{a.mode} exit {r.returncode} after {time.time() - began:.1f} s; {said.strip()}")
    if a.priority:
        print(f"priority {a.priority}:", "set" if raised else "NOT SET")
    print("game processes left:", len(game_processes()))
    print("switches:", " ".join(args))
    written = manifest.write(a.out.resolve(), data, EXE_SHA, args[1:], a.tape or a.route, None if a.no_fixed_step else a.hz,
                             a.physx == "on", began, r.returncode)
    print("manifest:", manifest.path_of(a.out) if written else "none, no recording was written")
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
