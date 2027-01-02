"""Stage Roof Run in a dedicated Windows Vita3K portable tree. No device access."""
import argparse
import re
import shutil
import subprocess
import time
import zipfile
from pathlib import Path

from me_unpack import check


TITLE = "MERR00001"


def stage(root, replay):
    root = root.resolve()
    check(not root.is_relative_to(Path(__file__).resolve().parents[1]), "use external data storage")
    emulator = root / "vita3k"
    portable = emulator / "portable"
    fs = portable / "fs"
    app = fs / "ux0/app" / TITLE
    data = fs / "ux0/data/roofrun"
    check((portable / "config.yml").is_file() and fs.is_dir(), "initialize a portable copy first")
    check(fs.resolve().is_relative_to(root) and app.resolve().is_relative_to(fs) and
          data.resolve().is_relative_to(fs), "refusing redirected storage")
    cfg = (portable / "config.yml").read_text(encoding="utf-8")
    check(not (data / "probe").exists(), "another probe is active")
    values = {"initial-setup": "true", "pref-path": fs.as_posix() + "/",
              "discord-rich-presence": "false", "check-for-updates-mode": "0",
              "user-id": '"00"', "user-auto-connect": "true",
              "disable-surface-sync": "false" if replay else "true"}
    for k, v in values.items():
        cfg, n = re.subn(f"^{k}:.*$", f"{k}: {v}", cfg, flags=re.MULTILINE)
        check(n == 1, f"missing {k} in portable config")
    config = portable / ("replay.yml" if replay else "roofrun.yml")
    config.write_text(cfg, encoding="utf-8")
    with zipfile.ZipFile(root / "run-vita/RoofRun.vpk") as z:
        check(set(z.namelist()) == {"eboot.bin", "sce_sys/param.sfo", "shaders/tex_vc_v.gxp",
                                     "shaders/tex_f_opaque.gxp"}, "unexpected VPK contents")
        check(TITLE.encode() in z.read("sce_sys/param.sfo"), "wrong title")
        z.extractall(app)
    data.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(root / "run.mep", data / "run.mep")
    return emulator, config, data


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("root", type=Path)
    ap.add_argument("--backend", choices=("Vulkan", "OpenGL"), default="OpenGL")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--probe", action="store_true", help="render an input replay and check frame readbacks")
    mode.add_argument("--live-probe", action="store_true", help="time 360 frames with real pad input")
    mode.add_argument("--stage", action="store_true", help="prepare the isolated title without launching")
    flags = ap.parse_args()
    emulator, config, data = stage(flags.root, flags.probe)
    if flags.stage:
        return 0
    marker = data / "probe"
    command = [str(emulator / "Vita3K.exe"), "--frontend", "sdl", "-r", TITLE,
               "-c", str(config), "-f", "-w", "-B", flags.backend]
    if not (flags.probe or flags.live_probe):
        return subprocess.call(command, cwd=emulator)
    start = time.time_ns()
    with marker.open("xb") as f:
        f.write(b"R" if flags.probe else b"L")
    try:
        with (emulator / "roof-probe.log").open("wb") as out:
            with subprocess.Popen(command, cwd=emulator, stdout=out, stderr=subprocess.STDOUT) as child:
                try:
                    child.wait(timeout=90)
                except subprocess.TimeoutExpired:
                    child.terminate()
                    raise
        log = data / "run.log"
        check(log.exists() and log.stat().st_mtime_ns >= start, "no new title log")
        lines = log.read_text(encoding="utf-8")
        print(lines[-1400:])
        check("course_test=pass" in lines and "proof complete" in lines and child.returncode == 0,
              "incomplete emulator run")
        if flags.probe:
            check("input=replay" in lines and "gate=6 " in lines, "did not finish")
            frames = set()
            for name in ("start", "jump", "finish"):
                path = data / f"{name}.rgba"
                check(path.stat().st_mtime_ns >= start, "stale capture")
                raw = path.read_bytes()
                check(len(raw) == 960 * 544 * 4 and len(set(raw[::4])) > 50, "invalid frame")
                offset = (960 * 40 + 24) * 4
                r, g, b = raw[offset:offset + 3]
                check(r > 200 and g < 80 and b < 80, f"missing HUD on {name} frame")
                frames.add(raw)
            check(len(frames) == 3, "repeated frames")
    finally:
        marker.unlink()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
