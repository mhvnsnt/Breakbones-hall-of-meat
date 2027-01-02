"""Packs the release: the program without game code plus everything its setup needs.

Usage: python3 tools/package.py linux|windows <program> <outdir> --version v1.1.0

linux writes an AppImage, windows a zip. Downloads are checked and kept in
toolchain/dl.
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DL = os.path.join(ROOT, "toolchain", "dl")
LLVM = "https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/"
NOD = "https://github.com/encounter/nod/releases/download/v1.4.4/"
PYTHON = "https://github.com/astral-sh/python-build-standalone/releases/download/20261215/"
APPIMAGE = "https://github.com/AppImage/"
FILES = {
    "linux": {
        "llvm": (LLVM + "llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64.tar.xz",
                 "7f4e94c4c3a22644d55d161c15c3c0cb4aae2373a83af87e460bb8c0af7058be"),
        "python": (PYTHON + "cpython-3.14.11%2B20261215-x86_64-unknown-linux-gnu-install_only_stripped.tar.gz",
                   "af8720bd1e0d71d84f3da6cbf0d8ac93fc1bc381e868f173c880a3f134bd0b19"),
        "nod": (NOD + "nodtool-linux-x86_64", "cf20828d1a437ca14ed7acfd5545e1a0e62c082f5a77240a399aa4f172119fc4"),
        "appimagetool": (APPIMAGE + "appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage",
                         "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0"),
        "runtime": (APPIMAGE + "type2-runtime/releases/download/20251108/runtime-x86_64",
                    "2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d"),
    },
    "windows": {
        "llvm": (LLVM + "llvm-mingw-20261215-ucrt-x86_64.zip",
                 "3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797"),
        "python": ("https://www.python.org/ftp/python/3.14.2/python-3.14.2-embed-amd64.zip",
                   "f05e28d161c6b15af64a7cb7f08b4a22b3a6b03eee71baee24ea557b3bdd5798"),
        "nod": (NOD + "nodtool-windows-x86_64.exe", "fb3203a68a59fa19ba9de0aa2f8c339396b6e4c5f9274d0858d302074cdedf8b"),
    },
}
TOOLS = ("analyze.py", "recomp.py", "ppc.py", "dol.py", "build_game.py", "game_module.py", "setup_game.py")
# Parts of Python the setup never uses.
PYTHON_EXTRA = ("idlelib", "tkinter", "turtledemo", "ensurepip", "pydoc_data", "test", "unittest", "venv", "site-packages", "__pycache__")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while block := f.read(1 << 20):
            h.update(block)
    return h.hexdigest()


def fetch(url, digest):
    path = os.path.join(DL, os.path.basename(url).replace("%2B", "+"))
    if not os.path.exists(path) or sha256(path) != digest:
        print("downloading", url)
        os.makedirs(DL, exist_ok=True)
        urllib.request.urlretrieve(url, path)
        if sha256(path) != digest:
            sys.exit("wrong checksum: " + url)
    return path


def put(src, dst, mode=0o644):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)
    os.chmod(dst, mode)


def add_llvm(archive, out):
    """Only the compiler and the linker."""
    if archive.endswith(".zip"):
        with zipfile.ZipFile(archive) as z:
            for n in z.namelist():
                path = n.split("/", 1)[1]
                name = os.path.basename(path)
                keep = (os.path.dirname(path) == "bin" and
                        (name in ("ld.lld.exe", "libc++.dll", "libunwind.dll", "libwinpthread-1.dll") or
                         name.startswith(("libLLVM", "libclang-cpp")) and name.endswith(".dll") or
                         name.startswith("clang-") and name[6:-4].isdigit()))
                if keep or path == "LICENSE.TXT":
                    dst = os.path.join(out, "LICENSE.TXT" if name == "LICENSE.TXT" else "bin/clang.exe" if name.startswith("clang-") else "bin/lld.exe" if name == "ld.lld.exe" else path)
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    with z.open(n) as src, open(dst, "wb") as f:
                        shutil.copyfileobj(src, f)
        return
    with tarfile.open(archive) as t:
        for m in t:
            path = m.name.split("/", 1)[-1]
            name = os.path.basename(path)
            if not m.isfile() or not (path in ("bin/lld", "LICENSE.TXT") or path.startswith("bin/clang-") and name[6:].isdigit() or
                                      path.startswith(("lib/libLLVM.so.", "lib/libclang-cpp.so."))):
                continue
            dst = os.path.join(out, "bin/clang" if name.startswith("clang-") else path)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst, "wb") as f:
                shutil.copyfileobj(t.extractfile(m), f)
            os.chmod(dst, 0o755 if path.startswith("bin/") else 0o644)


def add_python(archive, out):
    if archive.endswith(".zip"):
        zipfile.ZipFile(archive).extractall(out)
        return
    with tarfile.open(archive) as t:
        for m in t:
            m.name = m.name.split("/", 1)[-1]
            parts = m.name.split("/")
            if parts[0] not in ("bin", "lib") or any(p in PYTHON_EXTRA or p.startswith("config-3") for p in parts):
                continue
            if parts[0] == "bin" and not parts[1:2][0:1] == ["python3.14"]:
                continue
            if parts[0] == "lib" and (len(parts) == 1 or not parts[1].startswith(("python3.14", "libpython3.14"))):
                continue
            t.extract(m, out, filter="data")
    os.rename(os.path.join(out, "bin", "python3.14"), os.path.join(out, "bin", "python3"))


def build_id(payload):
    """Changes whenever the setup would build something different."""
    h = hashlib.sha256()
    for top in ("tools", "config", "runtime"):
        for folder, dirs, files in os.walk(os.path.join(payload, top)):
            dirs.sort()
            for f in sorted(files):
                path = os.path.join(folder, f)
                h.update(os.path.relpath(path, payload).replace(os.sep, "/").encode())
                h.update(open(path, "rb").read().replace(b"\r\n", b"\n"))
    h.update(FILES["linux"]["llvm"][1].encode())
    return h.hexdigest()[:20]


def add_payload(system, out):
    files = FILES[system]
    for t in TOOLS:
        put(os.path.join(ROOT, "tools", t), os.path.join(out, "tools", t))
    put(os.path.join(ROOT, "config", "hle.txt"), os.path.join(out, "config", "hle.txt"))
    shutil.copytree(os.path.join(ROOT, "runtime", "include"), os.path.join(out, "runtime", "include"))
    add_llvm(fetch(*files["llvm"]), os.path.join(out, "llvm"))
    add_python(fetch(*files["python"]), os.path.join(out, "python"))
    put(fetch(*files["nod"]), os.path.join(out, "bin", "nodtool" + (".exe" if system == "windows" else "")), 0o755)
    for name in ("LICENSE-MIT", "LICENSE-APACHE"):
        put(os.path.join(ROOT, "dist", "licenses", "nod-" + name), os.path.join(out, "bin", "nodtool-" + name))
    suffix = ".exe" if system == "windows" else ""
    for tool in ("bin/nodtool", "llvm/bin/clang", "llvm/bin/lld", "python/python" if suffix else "python/bin/python3"):
        if not os.path.isfile(os.path.join(out, tool + suffix)):
            sys.exit("missing from the package: " + tool + suffix)
    with open(os.path.join(out, "build-id.txt"), "w") as f:
        f.write(build_id(out) + "\n")


def add_texts(out):
    for name in ("recomplauncher.json", "LICENSE", "CHANGELOG.md"):
        put(os.path.join(ROOT, name), os.path.join(out, name))
    put(os.path.join(ROOT, "dist", "licenses", "THIRD-PARTY.txt"), os.path.join(out, "THIRD-PARTY.txt"))


def main():
    p = argparse.ArgumentParser()
    p.add_argument("system", choices=FILES)
    p.add_argument("program")
    p.add_argument("out")
    p.add_argument("--version", required=True)
    a = p.parse_args()
    os.makedirs(a.out, exist_ok=True)
    name = f"skateit-recomp-{a.version}-{a.system}-x64"
    stage = os.path.join(os.path.abspath(a.out), name)
    shutil.rmtree(stage, ignore_errors=True)
    if a.system == "windows":
        put(a.program, os.path.join(stage, "skateit-recomp.exe"))
        add_payload("windows", os.path.join(stage, "setup"))
        add_texts(stage)
        target = stage + ".zip"
        with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            for folder, _, files in sorted(os.walk(stage)):
                for f in sorted(files):
                    path = os.path.join(folder, f)
                    z.write(path, os.path.relpath(path, stage))
    else:
        put(a.program, os.path.join(stage, "usr", "bin", "skateit-recomp"), 0o755)
        add_payload("linux", os.path.join(stage, "usr", "lib", "skateit-recomp"))
        add_texts(stage)
        put(os.path.join(ROOT, "dist", "AppRun"), os.path.join(stage, "AppRun"), 0o755)
        put(os.path.join(ROOT, "dist", "skateit-recomp.desktop"), os.path.join(stage, "skateit-recomp.desktop"))
        put(os.path.join(ROOT, "dist", "skateit-recomp.png"), os.path.join(stage, "skateit-recomp.png"))
        target = stage + ".AppImage"
        tool = fetch(*FILES["linux"]["appimagetool"])
        os.chmod(tool, 0o755)
        subprocess.run([tool, "--appimage-extract-and-run", "--no-appstream", "--runtime-file",
                        fetch(*FILES["linux"]["runtime"]), stage, target], check=True, env={**os.environ, "ARCH": "x86_64"})
        os.chmod(target, 0o755)
    print(target, f"{os.path.getsize(target) / 1e6:.0f} MB")


if __name__ == "__main__":
    main()
