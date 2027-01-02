"""Drive SP00 twice through the PC input script, using only Vita pad samples."""
import argparse
import math
import subprocess
import sys
from pathlib import Path
from typing import NamedTuple


class View(NamedTuple):
    tick: int
    x: float
    y: float
    z: float
    pitch: int
    yaw: int
    roll: int
    fov: float
    control_pitch: int
    control_yaw: int


class Frame(NamedTuple):
    tick: int
    ly: int
    forward: float
    x: float
    y: float
    z: float
    vx: float
    vy: float
    vz: float
    ax: float
    ay: float
    az: float
    yaw: int
    physics: int
    movement: int
    activations: int

    @property
    def speed(self):
        return math.hypot(self.vx, self.vy)


def require(ok, why):
    if not ok:
        raise ValueError(why)


def run(cmd, stick, dt=0.016666667):
    text = "".join(f"{dt} {lx} {ly} {rx} {ry} 0\n" for lx, ly, rx, ry in stick)
    result = subprocess.run(cmd, input=text, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            encoding="utf-8", errors="replace", timeout=150)
    lines = result.stdout.splitlines()
    if result.returncode:
        raise ValueError(f"me_world exited {result.returncode}:\n" + "\n".join(lines[-12:]))
    rows = [line for line in lines if line.startswith("pad ")]
    views = [line for line in lines if line.startswith("view ")]
    require(len(rows) == len(stick), f"expected {len(stick)} samples, got {len(rows)}")
    require(len(views) == len(rows), "missing scripted camera frames")
    frames, cameras = [], []
    for i, line in enumerate(rows):
        parts = line.split()[1:]
        require(len(parts) == len(Frame._fields), f"bad pad row: {line}")
        frame = Frame(*map(int, parts[:2]), *map(float, parts[2:12]), *map(int, parts[12:]))
        require(all(map(math.isfinite, frame)), f"nonfinite state: {line}")
        require(frame.tick == 61 + i and frame.ly == stick[i][1], f"lost input: {line}")
        data = views[i].split()[1:]
        require(len(data) == len(View._fields), f"bad view row: {views[i]}")
        view = View(int(data[0]), *map(float, data[1:4]), *map(int, data[4:7]),
                    float(data[7]), *map(int, data[8:]))
        require(view.tick == frame.tick and all(map(math.isfinite, view)) and 1 < view.fov < 179,
                f"invalid camera: {view}")
        require(math.hypot(view.x - frame.x, view.y - frame.y) < 50 and 30 < view.z - frame.z < 100,
                f"camera detached from player: {view}")
        frames.append(frame)
        cameras.append(view)
    return frames, cameras


def angle_delta(end, start):
    return (end - start + 32768) % 65536 - 32768


def check(cmd):
    # Start inside the dead zone, push forward for half a second, release.
    start, release = 6, 36
    neutral = (128, 128, 128, 128)
    stick = [(128, 116, 128, 128)] * start + [(128, 0, 128, 128)] * (release - start) + [neutral] * 90
    turn = len(stick)
    stick += [(128, 128, 224, 40)] * 12
    strafe = len(stick)
    stick += [(236, 128, 128, 128)] * 14 + [neutral] * 60
    frames, views = run(cmd, stick)
    idle, moving, stopped = frames[:start], frames[start:release], frames[release:turn]
    require(all(f.forward == 0 and f.speed < 1 for f in idle), "motion inside dead zone")
    require(all(f.forward > 0 for f in moving), "lost forward axis after PlayerInput")
    require(moving[0].speed < 1 and math.hypot(moving[0].ax, moving[0].ay) > 1,
            "expected PlayerTick to accelerate before the next physics step")
    yaw = idle[-1].yaw * math.tau / 65536
    dx, dy = moving[-1].x - idle[-1].x, moving[-1].y - idle[-1].y
    distance = dx * math.cos(yaw) + dy * math.sin(yaw)
    # DefaultGame.ini sets the supplied player's SpeedMaxBaseVelocity to 400.
    require(distance > 100 and moving[-1].speed > 400, "did not accelerate beyond walking speed")
    require(abs(dy * math.cos(yaw) - dx * math.sin(yaw)) < 1, "unexpected sideways drift")
    require(all(abs(f.z - idle[-1].z) < 3 and f.physics == 1 for f in frames), "lost spawn floor")
    require(stopped[0].forward == 0 and stopped[0].speed > 1, "lost stick release or braking phase")
    require(all(f.forward == 0 and f.speed < 1 for f in stopped[-6:]), "stick release did not stop pawn")
    before, after = views[turn - 1], views[strafe - 1]
    for v in views[turn:strafe]:
        for axis in ("pitch", "yaw"):
            control = "control_" + axis
            requested = angle_delta(getattr(v, control), getattr(before, control))
            observed = angle_delta(getattr(v, axis), getattr(before, axis))
            require(requested > 0 and abs(observed - requested) < 64,
                    f"lost or delayed {axis}: requested={requested}, observed={observed}")
    side_yaw = after.control_yaw * math.tau / 65536
    dx = frames[-1].x - frames[strafe - 1].x
    dy = frames[-1].y - frames[strafe - 1].y
    side = dy * math.cos(side_yaw) - dx * math.sin(side_yaw)
    require(side > 40 and abs(dx * math.cos(side_yaw) + dy * math.sin(side_yaw)) < 2,
            f"incorrect strafe after turn: dx={dx}, dy={dy}")
    require(frames[-1].speed < 1, "did not brake after strafe")
    replay, camera_replay = run(cmd, stick)
    for first, second in zip(frames + views, replay + camera_replay):
        require(first == second, f"replay diverged: {first} vs {second}")
    print(f"PASS: {len(frames)} identical pawn and camera ticks, forward={distance:.2f}, "
          f"strafe={side:.2f}, pitch={after.pitch}, yaw={after.yaw}, final speed={frames[-1].speed:.3f}")
    # The longer physical stick hold crosses the HUD streak threshold. The
    # half-second test stops too early to reach UpdateStreakEffect.
    live = [(128, 128, 211, 70)] * 15 + [neutral] * 36 + [(128, 0, 128, 128)] * 15 + [neutral] * 28
    sprint, camera = run(cmd, live, .0567)
    require(max(f.speed for f in sprint) > 600, "device sprint never reached streak speed")
    require(sprint[-1].speed < 1 and all(f.physics == 1 for f in sprint), "lost floor or braking after sprint")
    require((sprint, camera) == run(cmd, live, .0567), "device sprint replay diverged")
    print(f"PASS: {len(live)} device-cadence ticks, peak speed={max(f.speed for f in sprint):.2f}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("world", type=Path)
    parser.add_argument("data", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    try:
        check([args.world.resolve(), args.data, args.out / "collision", args.out / "scene/SP00.vsc", "--pad"])
    except (ValueError, OSError, subprocess.TimeoutExpired) as exc:
        sys.exit(f"me_check_input: {exc}")
