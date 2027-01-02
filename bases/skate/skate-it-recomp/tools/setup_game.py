"""Setup step of the released program: turns the player's disc into the game module.

Started by the program itself (`--prepare`), never by hand:
python setup_game.py --data DIR [--game DISC_OR_FOLDER]

Prints `progress 0.4 Text` lines. Everything it makes goes to DIR: the
extracted disc to game/RVSP69, the compiled game to build/skateit.module.
"""
import argparse
import os
import shutil
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor, as_completed

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import build_game  # noqa: E402
import game_module  # noqa: E402

WINDOWS = os.name == "nt"
HIDDEN = {"creationflags": 0x08000000} if WINDOWS else {}  # CREATE_NO_WINDOW
DISC_SIZE = 3.5e9
COMPILE_FLAGS = ["--no-default-config", "-std=c++20", "-O2", "-fwrapv", "-fno-strict-aliasing", "-fno-exceptions",
                 "-fno-rtti", "-w", "-nostdinc", "-nostdinc++", "-DSKATEIT_GUEST_MODULE"]


def progress(value, text):
    print(f"progress {value:.3f} {text}", flush=True)


def fail(message):
    print(message, flush=True)
    sys.exit(1)


def refuse(message):
    """The chosen copy is the problem: the launcher asks for another one."""
    print("wrong-input game " + " ".join(message.split()), flush=True)
    sys.exit(1)


running = set()
running_lock = threading.Lock()


def run(args, what):
    with running_lock:
        p = subprocess.Popen(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             text=True, errors="replace", **HIDDEN)
        running.add(p)
    output = p.communicate()[0]
    running.discard(p)
    if p.returncode:
        print("\n".join(output.strip().splitlines()[-8:]))
        fail(f"{what} failed (code {p.returncode}).")
    return output


def stop_with_program(work):
    """Our input closes when the program is closed or cancels: stop everything, leave no files."""
    while os.read(0, 64):
        pass
    running_lock.acquire()  # nothing new starts from here on
    for p in list(running):
        try:
            p.kill()
            p.wait(5)
        except (OSError, subprocess.TimeoutExpired):
            pass
    shutil.rmtree(work, ignore_errors=True)
    os._exit(1)


def folder_size(path):
    total = 0
    for folder, _, files in os.walk(path):
        for f in files:
            try:
                total += os.path.getsize(os.path.join(folder, f))
            except OSError:
                pass
    return total


def get_game(source, game):
    """Extracts or copies the player's disc to `game`, all or nothing."""
    if not source:
        refuse("Choose your copy of Skate It (PAL, RVSP69).")
    if not os.path.exists(source):
        refuse(f"{source} does not exist.")
    part = game + ".part"
    shutil.rmtree(part, ignore_errors=True)
    os.makedirs(part)
    if shutil.disk_usage(part).free < DISC_SIZE + 5e8:
        fail("Not enough space: the game's files need about 4 GB on this drive.")
    build_game.stop = refuse
    build_game.GAME = part
    finished = threading.Event()

    def watch():
        while not finished.wait(1):
            done = min(folder_size(part) / DISC_SIZE, 1)
            progress(0.02 + 0.33 * done, "Unpacking your disc")

    progress(0.01, "Checking your copy")
    if os.path.isdir(source):
        threading.Thread(target=watch, daemon=True).start()
        build_game.use_dump(os.path.abspath(source))
    else:
        tool = build_game.nodtool()
        info = subprocess.run([tool, "info", source], capture_output=True, text=True, errors="replace", **HIDDEN)
        if info.returncode:
            refuse("This disc image can't be read. It may be damaged or not a Wii disc.")
        if build_game.GAME_ID not in info.stdout:
            build_game.wrong_game()
        threading.Thread(target=watch, daemon=True).start()
        run([tool, "extract", "--quiet", "--partition", "data", source, part], "Unpacking the disc")
        if not build_game.is_game(part):
            build_game.wrong_game()
    finished.set()
    shutil.rmtree(game, ignore_errors=True)
    os.replace(part, game)


def jobs():
    """Compile jobs at a time: one per processor, with about 700 MB of memory each."""
    try:
        if WINDOWS:
            import ctypes

            class Status(ctypes.Structure):
                _fields_ = [("length", ctypes.c_ulong), ("load", ctypes.c_ulong)] + [(f"v{i}", ctypes.c_ulonglong) for i in range(7)]

            s = Status(length=ctypes.sizeof(Status))
            ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(s))
            memory = s.v0
        else:
            memory = os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES")
    except (OSError, ValueError, AttributeError):
        memory = 8e9
    return max(1, min(os.cpu_count() or 4, int(memory / 7e8)))


def build(game, module, work):
    dol = os.path.join(game, "sys", "main.dol")
    hle = os.path.join(ROOT, "config", "hle.txt")
    generated = os.path.join(work, "generated")
    functions = os.path.join(work, "functions.json")
    python = [sys.executable, "-I", "-X", "utf8"]
    progress(0.36, "Translating the game's code")
    run(python + [os.path.join(ROOT, "tools", "analyze.py"), dol, "-", functions], "Reading the game's code")
    progress(0.39, "Translating the game's code")
    run(python + [os.path.join(ROOT, "tools", "recomp.py"), dol, functions, hle, generated], "Translating the game's code")
    game_module.write_module(game_module.read_natives(hle), generated)

    suffix = ".exe" if WINDOWS else ""
    clang = os.path.join(ROOT, "llvm", "bin", "clang" + suffix)
    include = os.path.join(ROOT, "runtime", "include")
    target = ["--target=x86_64-w64-windows-gnu"] if WINDOWS else ["--target=x86_64-unknown-linux-gnu", "-fPIC"]
    flags = COMPILE_FLAGS + target + ["-isystem", os.path.join(include, "freestanding"), "-I", include, "-I", generated]
    sources = sorted((f for f in os.listdir(generated) if f.endswith(".cpp")),
                     key=lambda f: -os.path.getsize(os.path.join(generated, f)))
    objects = []
    with ThreadPoolExecutor(jobs()) as pool:
        tasks = []
        for f in sources:
            objects.append(os.path.join(work, f[:-4] + ".o"))
            tasks.append(pool.submit(run, [clang, *flags, "-c", os.path.join(generated, f), "-o", objects[-1]], "Compiling " + f))
        progress(0.45, "Compiling the game")
        try:
            for n, task in enumerate(as_completed(tasks), 1):
                task.result()
                progress(0.45 + 0.52 * n / len(tasks), "Compiling the game")
        except SystemExit:
            pool.shutdown(cancel_futures=True)
            raise
    progress(0.98, "Putting it together")
    lld = os.path.join(ROOT, "llvm", "bin", "lld" + suffix)
    link = [lld, "-flavor", "gnu", "-shared", "-o", module + ".part"]
    link += ["-m", "i386pep", "--entry=module_start"] if WINDOWS else ["-m", "elf_x86_64", "-Bsymbolic", "-z", "noexecstack"]
    response = os.path.join(work, "objects.txt")
    with open(response, "w", encoding="utf-8") as r:
        r.writelines('"' + o.replace("\\", "/") + '"\n' for o in objects)
    run(link + ["@" + response], "Linking the game")
    os.replace(module + ".part", module)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--data", required=True)
    parser.add_argument("--game")
    parser.add_argument("--watch-input", action="store_true", help="stop when the input is closed")
    args = parser.parse_args()
    data = os.path.abspath(args.data)
    game = os.path.join(data, "game", build_game.GAME_ID)
    out = os.path.join(data, "build")
    module = os.path.join(out, "skateit.module")
    version_file = os.path.join(out, "version.txt")
    with open(os.path.join(ROOT, "build-id.txt")) as f:
        version = f.read().strip()
    os.environ["PATH"] = os.path.join(ROOT, "bin") + os.pathsep + os.environ.get("PATH", "")

    progress(0.01, "Checking your copy")
    have_game = build_game.is_game(game)
    try:
        with open(version_file) as f:
            current = f.read().strip() == version and os.path.isfile(module)
    except OSError:
        current = False
    if have_game and current:
        progress(1, "Already built")
        return
    os.makedirs(out, exist_ok=True)
    if os.path.exists(version_file):
        os.remove(version_file)
    started = time.time()
    # Not in the system's temporary folder: after a crash or power cut the next setup clears it.
    work = os.path.join(out, "work")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    if args.watch_input:
        threading.Thread(target=stop_with_program, args=(work,), daemon=True).start()
    try:
        if not have_game:
            get_game(args.game, game)
        build(game, module, work)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    with open(version_file, "w") as f:
        f.write(version + "\n")
    print(f"Finished in {time.time() - started:.0f} s")
    progress(1, "Ready to play")


if __name__ == "__main__":
    main()
