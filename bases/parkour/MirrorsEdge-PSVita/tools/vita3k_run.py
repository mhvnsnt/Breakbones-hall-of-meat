#!/usr/bin/env python3
"""Run an AMR VPK in an isolated Vita3K copy and collect its log.

Functional check only: Vita3K timings and memory figures do not measure a
PS Vita (docs/VITA_BUILD.md). The emulator copy lives outside the repository
(default ../amr-vita3k: app/Vita3K.app with its sibling portable/ storage).

Steps: install the VPK by unpacking it into portable/fs/ux0/app/<TITLE>,
place the packages in ux0/data/amr (hard links when possible), start the
emulator on that title, wait until the app log contains the end marker or
the timeout, stop only the process it started, copy the logs to a run folder.

Python 3.9, stdlib only.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
DEFAULT_EMU_ROOT = REPO.parent / "amr-vita3k"
DEFAULT_DATA = REPO.parent / "amr-data" / "vita-stage" / "data" / "amr"


def title_of(vpk):
    with zipfile.ZipFile(vpk) as z:
        sfo = z.read("sce_sys/param.sfo")
    m = re.search(rb"AMRV\d{5}", sfo)
    if not m:
        sys.exit("refusing: only AMRV title IDs are installed by this runner")
    return m.group(0).decode()


def place(src, dst):
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.exists():
        if dst.stat().st_size == src.stat().st_size and dst.stat().st_ino == src.stat().st_ino:
            return
        dst.unlink()
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("vpk", type=Path)
    ap.add_argument("--emu-root", type=Path, default=DEFAULT_EMU_ROOT)
    ap.add_argument("--data", type=Path, default=DEFAULT_DATA, help="folder holding packages/ and packages.txt")
    ap.add_argument("--timeout", type=float, default=120)
    ap.add_argument("--done", default="autoexit file present", help="app log line that ends the run")
    ap.add_argument("--out", type=Path, default=REPO.parent / "amr-data" / "vita3k-runs")
    a = ap.parse_args()

    emu = a.emu_root / "app" / "Vita3K.app" / "Contents" / "MacOS" / "Vita3K"
    fs = a.emu_root / "app" / "portable" / "fs"
    if not emu.exists() or not (fs / "vs0/sys/external/libc.suprx").exists():
        sys.exit("Vita3K copy with firmware not found under %s" % a.emu_root)
    title = title_of(a.vpk)
    lock = a.emu_root / "amr-run.lock"
    try:
        lock.mkdir()
    except FileExistsError:
        sys.exit("another AMR Vita3K run holds %s" % lock)
    run = a.out / time.strftime("%Y%m%dT%H%M%S")
    run.mkdir(parents=True)
    proc = None
    try:
        app = fs / "ux0" / "app" / title
        if app.exists():
            shutil.rmtree(app)  # our own title only (AMRV*), reinstalled each run
        app.mkdir(parents=True)
        with zipfile.ZipFile(a.vpk) as z:
            z.extractall(app)
        data = fs / "ux0" / "data" / "amr"
        for p in sorted((a.data / "packages").glob("*.upk")):
            place(p, data / "packages" / p.name)
        shutil.copy2(a.data / "packages.txt", data / "packages.txt")
        run_cfg = a.data / "run.cfg"
        if run_cfg.exists():
            shutil.copy2(run_cfg, data / "run.cfg")
        coalesced = a.data / "Coalesced_INT.bin"
        if coalesced.exists():
            place(coalesced, data / "Coalesced_INT.bin")
        log = data / "amr.log"
        if log.exists():
            log.unlink()
        (data / "autoexit").write_text("vita3k_run\n")  # the probe exits instead of waiting for START
        cfg = a.emu_root / "app" / "portable" / "config.yml"
        text = cfg.read_text()
        want = "pref-path: %s" % fs
        if want not in text:
            sys.exit("%s must contain '%s' (storage of this isolated copy)" % (cfg, want))
        cmd = [str(emu), "-r", title, "-B", "Vulkan", "-c", str(cfg), "-f", "-w", "-l", "2"]
        with (run / "emulator.log").open("w") as out:
            t0 = time.monotonic()
            proc = subprocess.Popen(cmd, stdout=out, stderr=subprocess.STDOUT, cwd=run)
            reached = False
            emu_log = run / "emulator.log"
            while time.monotonic() - t0 < a.timeout and proc.poll() is None:
                # The app mirrors its log lines to stdout, which Vita3K writes to its log.
                if a.done in emu_log.read_text(errors="replace") or (
                        log.exists() and a.done in log.read_text(errors="replace")):
                    reached = True
                    break
                time.sleep(1)
            elapsed = time.monotonic() - t0
            if reached:
                time.sleep(2)  # Vita3K keeps running after the guest exits
        if log.exists():
            shutil.copy2(log, run / "amr.log")
        tty = [l.split("TTY: ", 1)[1] for l in (run / "emulator.log").read_text(errors="replace").splitlines()
               if "TTY: " in l]
        (run / "app-tty.log").write_text("\n".join(tty) + "\n")
        print("run folder:", run)
        print("title %s, %s after %.1f s (emulator time, not a Vita measurement)" %
              (title, "end marker reached" if reached else "END MARKER NOT REACHED", elapsed))
        if proc.poll() is not None:
            print("emulator exited early with code", proc.returncode)
        return 0 if reached else 1
    finally:
        if proc is not None and proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(10)
            except subprocess.TimeoutExpired:
                proc.kill()
        lock.rmdir()


if __name__ == "__main__":
    sys.exit(main())
