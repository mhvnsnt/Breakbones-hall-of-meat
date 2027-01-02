"""Records a person who plays our private copy of the PC game.

    python human.py --home <human dir>                       chapter 1 from its start
    python human.py --home <human dir> --resume              ask for a checkpoint, the last one reached by default
    python human.py --home <human dir> --test ROUTE --checkpoint NAME   the automatic player, hidden, same recording

<human dir> sits in the data directory of launch.py (README.md) and holds bin/, docs/ and sessions/.
The game gets its own Documents folder; the player's real one is only read, to prove that it did not
change. The words on the screen are French, for the owner.
"""
import argparse, ctypes, hashlib, json, os, re, shutil, subprocess, sys, time
from ctypes import wintypes
from pathlib import Path

EXE_SHA = "58de3df21f40e9953e00be92f7749097832bad02e5b657d8485cdb61f360a3dd"
CHECKPOINTS = ["Start", "after_intro_flight", "RPA_Lower", "Office", "Office_AfterCS", "After_Office", "Chase",
               "Chase_SoftLanding", "Chase_SolarPanels", "Elev_R1-St1", "Avenue", "01bPlaza_Tunnels", "Plaza"]
PLACES = ["le tout début", "les toits", "la porte du toit", "l'immeuble de bureaux", "après la scène du bureau",
          "le conduit d'aération", "la poursuite", "l'atterrissage", "les panneaux solaires", "l'ascenseur", "l'avenue",
          "le métro", "la place"]
user32, kernel32 = ctypes.WinDLL("user32"), ctypes.WinDLL("kernel32", use_last_error=True)
kernel32.CreateMutexW.restype = wintypes.HANDLE
kernel32.CreateMutexW.argtypes = [ctypes.c_void_p, wintypes.BOOL, wintypes.LPCWSTR]
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.OpenMutexW.restype = wintypes.HANDLE
kernel32.OpenMutexW.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR]
OWNER = "Local\\pc_oracle_owner"  # exists while a person wants to play; launch.py and the tests here give way


def documents():
    buf = ctypes.create_unicode_buffer(260)
    ctypes.WinDLL("shell32").SHGetFolderPathW(None, 5, None, 0, buf)
    return Path(buf.value) / "EA Games"


def manifest(folder):
    return {str(p.relative_to(folder)): [p.stat().st_size, p.stat().st_mtime_ns, hashlib.sha256(p.read_bytes()).hexdigest()]
            for p in sorted(folder.rglob("*")) if p.is_file()} if folder.exists() else {}


def running():
    out = subprocess.run(["tasklist", "/fi", "imagename eq MirrorsEdge.exe", "/fo", "csv", "/nh"], capture_output=True,
                         text=True, errors="replace").stdout
    return "MirrorsEdge.exe" in out


def owner_waits():
    h = kernel32.OpenMutexW(0x100000, False, OWNER)
    if h:
        kernel32.CloseHandle(h)
    return bool(h)


def screen():
    mode = (ctypes.c_uint16 * 110)()  # DEVMODEW
    mode[34] = 220
    user32.EnumDisplaySettingsW(None, -1, mode)
    return ctypes.c_uint32.from_buffer(mode, 172).value, ctypes.c_uint32.from_buffer(mode, 176).value


class Turn:
    """The launch lock of inject.exe, held for the whole session: no automatic capture starts meanwhile."""
    def __enter__(self):
        said = False
        while True:
            self.lock = kernel32.CreateMutexW(None, True, "Local\\pc_oracle_launch")
            taken = ctypes.get_last_error() == 183
            if self.lock and not taken and not running():
                return self
            if self.lock:
                kernel32.CloseHandle(self.lock)
            if not said:
                print("Une capture automatique se termine. Le jeu démarre tout seul après, 2 minutes au plus...")
                said = True
            time.sleep(.3)

    def __exit__(self, *_):
        kernel32.CloseHandle(self.lock)


class Accessibility:
    """The game turns the StickyKeys prompts off while it runs. Put them back, even after a crash."""
    KEYS = ((0x3a, 0x3b, 2), (0x34, 0x35, 2), (0x32, 0x33, 6))  # get, set, words: sticky, toggle, filter

    def __enter__(self):
        self.old = []
        for get, put, words in self.KEYS:
            v = (ctypes.c_uint32 * words)(words * 4)
            if user32.SystemParametersInfoW(get, words * 4, v, 0):
                self.old.append((put, words * 4, v))

    def __exit__(self, *_):
        for put, size, v in self.old:
            user32.SystemParametersInfoW(put, size, v, 0)


def keep_settings(docs, game, physx=None, size=None):
    """The game throws an ini away when [IniVersion] does not name the dates of its own default files,
    and our copy has other dates than the installation. The keys and the picture settings would be lost."""
    for name in ("Input", "Engine"):
        path = docs / "EA Games/Mirror's Edge/TdGame/Config" / f"Td{name}.ini"
        text = path.read_bytes().decode("latin-1")
        dates = [int((game / f).stat().st_mtime) for f in (f"Engine/Config/Base{name}.ini", f"TdGame/Config/Default{name}.ini")]
        text, n = re.subn(r"(\[IniVersion\]\r?\n0=)[^\r\n]*(\r?\n1=)[^\r\n]*",
                          lambda m: f"{m[1]}{dates[0]}.000000{m[2]}{dates[1]}.000000", text)
        if n != 1:
            sys.exit(f"{path.name}: no [IniVersion]")
        if name == "Engine":
            wanted = {"PhysXEnhanced": physx} if physx else {}
            if size:
                wanted.update(ResX=size[0], ResY=size[1], Fullscreen="True")
            for key, value in wanted.items():
                text, n = re.subn(rf"(?m)^{key}=[^\r\n]*", f"{key}={value}", text)
                if not n:
                    sys.exit(f"{path.name}: no {key}")
        path.write_bytes(text.encode("latin-1"))


def tail(path, size=1 << 16):
    if not path.exists():
        return []
    with open(path, "rb") as f:
        f.seek(0, 2)
        f.seek(max(0, f.tell() - size))
        return f.read().decode("utf-8", "replace").splitlines()


def world_events(path, kind):
    if not path.exists():
        return []
    with open(path, encoding="utf-8", errors="replace") as f:
        return [l.rstrip("\n").split("\t") for l in f if l.startswith(kind + "\t")]


def last_checkpoint(home):
    for folder in sorted((home / "sessions").glob("*"), reverse=True):
        reached = world_events(folder / "play.csv.world", "C")
        if reached:
            return reached[-1][2]
    return "Start"


def ask(home):
    last = last_checkpoint(home)
    names = CHECKPOINTS + ([last] if last not in CHECKPOINTS else [])
    for i, name in enumerate(names):
        print(f"  {i + 1:2}. {PLACES[i] if i < len(PLACES) else name}" + ("   <- dernier atteint" if name == last else ""))
    while True:
        said = input("Numéro du passage (Entrée = dernier atteint) : ").strip()
        if not said:
            return last
        if said.isdigit() and 1 <= int(said) <= len(names):
            return names[int(said) - 1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--home", type=Path, required=True)
    ap.add_argument("--resume", action="store_true")
    ap.add_argument("--checkpoint", default="Start")
    ap.add_argument("--test", type=Path, help="hidden run with the pad of this route, or 'none' for no input")
    ap.add_argument("--rehearse", choices=("path", "picture", "screen"),
                    help="unseen: the way of a real session without picture and sound, or real time rendering outside the monitors; "
                         "screen: a real session without sound, for tests while nobody uses the PC")
    ap.add_argument("--fullscreen", action="store_true", help="exclusive full screen, which Alt+Tab can hang (guard.h)")
    ap.add_argument("--bare", action="store_true", help="with --rehearse screen: the game without the recorder")
    ap.add_argument("--physx", choices=("on", "off"), help="PhysX effects; the setting of the docs folder by default")
    ap.add_argument("--snap", default="", help="with --test ROUTE --rehearse picture: LINE=NAME,... pictures on the way")
    ap.add_argument("--bin", default="bin", help="another build of the recorder, inside <human dir>")
    ap.add_argument("--keys", action="store_true", help="with --test none: press a few keys and move the mouse")
    ap.add_argument("--seconds", type=int, default=0, help="end the game after this time; for tests")
    a = ap.parse_args()
    if a.rehearse and not a.test:
        a.test = Path("none")
    home = a.home.resolve()
    data = home.parent
    exe = data / "game/Binaries/MirrorsEdge.exe"
    if hashlib.sha256(exe.read_bytes()).hexdigest() != EXE_SHA:
        sys.exit("MirrorsEdge.exe inattendu, rien n'a été lancé.")
    if a.resume:
        a.checkpoint = ask(home)
    if not re.fullmatch(r"[a-zA-Z0-9_-]+", a.checkpoint):
        sys.exit("bad checkpoint name")

    # The docs folder stays between sessions, so an option changed in the game is kept.
    docs = home / ("docs-test" if a.test else "docs")
    if a.test and docs.exists():
        shutil.rmtree(docs)
    if not docs.exists():
        shutil.copytree(data / "docs-template", docs)
    physx = {"on": "True", "off": "False", None: None}[a.physx]
    seen = not a.test or a.rehearse == "screen"
    keep_settings(docs, data / "game", physx, screen() if seen else None)
    real = documents()
    backup = home / "backup/EA Games"
    if real.exists() and not backup.exists():
        shutil.copytree(real, backup)
    before = manifest(real)

    out = home / ("tests" if a.test else "sessions") / f"{time.strftime('%Y-%m-%d_%H%M%S')}_{a.checkpoint}"
    out.mkdir(parents=True)
    args = [f"Escape_p?LoadCheckpoint={a.checkpoint}?Game=TdGame.TdSPStoryGame?AllowCPSaving=FALSE", "-nostartupmovies"]
    env = {k: v for k, v in os.environ.items() if not k.startswith("ORACLE_")}
    env.update(ORACLE_HUMAN="1", ORACLE_DOCS=str(docs), ORACLE_LOG=str(out / "play.log"), ORACLE_TRACE=str(out / "play.csv"))
    if not a.fullscreen:
        env["ORACLE_BORDERLESS"] = "1"
    if a.rehearse == "screen":
        args += ["-nosound", "-unattended"]
        env["ORACLE_SHOW"] = "1"
        if a.bare:
            env["ORACLE_BARE"] = "1"
    elif a.test:
        size = screen() if a.rehearse == "picture" and not a.fullscreen else (640, 360)
        args += ["-nosound", "-unattended", "-WINDOWED", f"-ResX={size[0]}", f"-ResY={size[1]}"]
        if a.rehearse:
            env["ORACLE_OFFSCREEN" if a.rehearse == "picture" else "ORACLE_REHEARSAL"] = "1"
        if a.rehearse == "path":
            env["ORACLE_SHOW"] = "1"
        if a.rehearse != "picture":
            args.append("-nullrhi")
        if not a.rehearse:
            args.append("-BENCHMARK")
            env["ORACLE_HZ"] = "60"
        if a.keys:
            env["ORACLE_KEYTEST"] = "1"
        if a.snap:
            env.update(ORACLE_SNAP=a.snap, ORACLE_SHOTS=str(out))
        if a.test.name != "none":
            env.update(ORACLE_ROUTE=a.checkpoint, ORACLE_TAPE=str(a.test.resolve()))
    else:
        env["ORACLE_SHOW"] = "1"
    env["ORACLE_CMDLINE"] = " ".join(args)

    # A person who wants to play stops every test that knows this name.
    owner = None if a.test else kernel32.CreateMutexW(None, False, OWNER)
    with Turn(), Accessibility():
        print("Le jeu démarre. Joue normalement ; quitte le jeu quand tu veux, tout est déjà enregistré.")
        began = time.time()
        # inject.exe takes its own lock for hidden runs; ours covers a real session.
        env["ORACLE_LOCKED"] = "1"
        p = subprocess.Popen([str(home / a.bin / "inject.exe"), "110", str(home / a.bin / "recorder.dll"), str(exe)], env=env,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
        pid = re.match(r"pid (\d+)", p.stdout.readline() or "")
        while True:
            try:
                said = p.communicate(timeout=.3 if a.test else None)[0]
                break
            except subprocess.TimeoutExpired:
                late = a.seconds and time.time() - began > a.seconds
                if pid and (late or owner_waits()):
                    subprocess.run(["taskkill", "/f", "/pid", pid[1]], capture_output=True)
    if owner:
        kernel32.CloseHandle(owner)
    rows = tail(out / "play.csv")
    frames = int(rows[-1].split(",")[1]) if len(rows) > 1 and rows[-1].count(",") > 40 else 0
    same = manifest(real) == before
    checkpoints = [c[2] for c in world_events(out / "play.csv.world", "C")]
    info = dict(checkpoint=a.checkpoint, command=env["ORACLE_CMDLINE"], seconds=round(time.time() - began, 1), exit=p.returncode,
                started=bool(pid), said=said.strip(), last_frame=frames, checkpoints=checkpoints,
                deaths=len(world_events(out / "play.csv.world", "D")), own_documents_unchanged=same, exe=EXE_SHA)
    (out / "session.json").write_text(json.dumps(info, indent=1), encoding="utf-8")
    print()
    if not pid or not frames:
        print("L'enregistrement n'a pas marché. Dis-le à Claude ; dossier :", out)
    else:
        print(f"C'est enregistré : {info['seconds'] / 60:.1f} min, {info['deaths']} mort(s), dernier passage : {checkpoints[-1] if checkpoints else '?'}.")
        print("Dossier :", out)
    print("Tes sauvegardes et réglages à toi :", "intacts." if same else "MODIFIÉS, copie d'avant dans " + str(backup))
    return 0 if pid and frames and same else 1


if __name__ == "__main__":
    sys.exit(main())
