"""Builds the game from your own copy of Skate It (PAL, RVSP69).

Usage: python3 tools/build_game.py [disc image or extracted folder] [--jobs N]

Disc images: anything nodtool reads (ISO, RVZ, WIA, WBFS, CISO, GCZ). A folder
has to be an extracted data partition (sys/main.dol, files/, tmd.bin).
Without an argument, a disc image next to this project is used.
"""
import argparse
import hashlib
import os
import platform
import shutil
import subprocess
import sys
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOLCHAIN = os.path.join(ROOT, "toolchain")
GAME = os.path.join(ROOT, "game", "RVSP69")
WINDOWS = os.name == "nt"
GAME_ID = "RVSP69"
MAIN_DOL_SHA1 = "154bb1b51923658743342bcbdab8f3770aee33d4"
IMAGE_TYPES = (".iso", ".rvz", ".wia", ".wbfs", ".ciso", ".gcz")
NOD_URL = "https://github.com/encounter/nod/releases/download/v1.4.4/"
NOD = {
    "nt": ("nodtool-windows-x86_64.exe", "fb3203a68a59fa19ba9de0aa2f8c339396b6e4c5f9274d0858d302074cdedf8b"),
    "posix": ("nodtool-linux-x86_64", "cf20828d1a437ca14ed7acfd5545e1a0e62c082f5a77240a399aa4f172119fc4"),
}


def stop(message):
    sys.exit("\nerror: " + message)


def digest(path, kind):
    h = hashlib.new(kind)
    with open(path, "rb") as f:
        while block := f.read(1 << 20):
            h.update(block)
    return h.hexdigest()


def run(args, what, **kwargs):
    if subprocess.run(args, **kwargs).returncode:
        stop(what + " failed, see the messages above.")


def nodtool():
    found = shutil.which("nodtool")
    if found:
        return found
    name, sha256 = NOD[os.name]
    path = os.path.join(TOOLCHAIN, name)
    if not os.path.exists(path) or digest(path, "sha256") != sha256:
        print("Downloading nodtool (reads the disc image) ...")
        os.makedirs(TOOLCHAIN, exist_ok=True)
        urllib.request.urlretrieve(NOD_URL + name, path + ".part")
        if digest(path + ".part", "sha256") != sha256:
            stop("the nodtool download is damaged, please try again.")
        os.replace(path + ".part", path)
    os.chmod(path, 0o755)
    return path


def is_game(folder):
    dol = os.path.join(folder, "sys", "main.dol")
    return os.path.isfile(dol) and digest(dol, "sha1") == MAIN_DOL_SHA1


def find_dump(folder):
    """The folder with sys/main.dol in or below `folder`."""
    for path, dirs, _ in os.walk(folder):
        if os.path.isfile(os.path.join(path, "sys", "main.dol")):
            return path
        dirs[:] = [d for d in dirs if d != "files"]
    return None


def wrong_game():
    stop("this is not the PAL release of Skate It (game ID RVSP69, disc revision 0).\n"
         "Other regions contain different code and are not supported.")


def use_dump(source):
    dump = find_dump(source)
    if not dump:
        stop(f"no extracted game in {source} (looked for sys/main.dol).")
    if not is_game(dump):
        wrong_game()
    for name in ("files", "tmd.bin", "sys/boot.bin", "sys/bi2.bin", "sys/fst.bin"):
        if not os.path.exists(os.path.join(dump, name)):
            stop(f"the extracted game is incomplete: {name} is missing. Extract the whole data partition.")
    if os.path.realpath(dump) == os.path.realpath(GAME):
        return
    print("Copying the extracted game ...")
    shutil.copytree(dump, GAME, dirs_exist_ok=True)


def use_image(image):
    tool = nodtool()
    info = subprocess.run([tool, "info", image], capture_output=True, text=True, errors="replace")
    if info.returncode:
        stop("nodtool can't read this disc image:\n" + (info.stderr or info.stdout).strip())
    if GAME_ID not in info.stdout:
        wrong_game()
    print("Extracting the disc (about 3.5 GB) ...")
    run([tool, "extract", "--partition", "data", image, GAME], "Extracting the disc")
    if not is_game(GAME):
        wrong_game()


def find_image():
    images = [f for f in sorted(os.listdir(ROOT)) if f.lower().endswith(IMAGE_TYPES)]
    if len(images) != 1:
        stop("which disc image? Give its path, or put one image into " + ROOT)
    return os.path.join(ROOT, images[0])


def build(jobs):
    for tool in ("cmake", "ninja", "clang++"):
        if not shutil.which(tool):
            stop(f"{tool} is not installed. The README lists what the build needs.")
    out = os.path.join(ROOT, "build", "windows" if WINDOWS else "linux")
    configure = ["cmake", "-S", ROOT, "-B", out, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
                 "-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++",
                 "-DPython3_EXECUTABLE=" + sys.executable]
    print("Translating the game's code to C++ ...")
    run(configure, "Configuring")
    print("Compiling (this is the long part) ...")
    run(["ninja", "-C", out, "-j", str(jobs), "skateit"], "Compiling")
    if WINDOWS:
        shutil.copy2(os.path.join(out, "skateit.exe"), ROOT)


def main():
    parser = argparse.ArgumentParser(description="Builds the game from your own copy of Skate It (PAL).")
    parser.add_argument("source", nargs="?", help="disc image or extracted folder")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4, help="compile jobs at a time (fewer need less memory)")
    args = parser.parse_args()
    if platform.machine().lower() not in ("x86_64", "amd64"):
        stop("only 64-bit x86 PCs are supported.")
    if args.source:
        source = os.path.abspath(args.source)
        if not os.path.exists(source):
            stop(f"{source} does not exist.")
        use_dump(source) if os.path.isdir(source) else use_image(source)
    elif not is_game(GAME):
        use_image(find_image())
    build(args.jobs)
    print("\nDone. Start the game with " + ("skateit.exe" if WINDOWS else "dist/launch.sh"))


if __name__ == "__main__":
    main()
