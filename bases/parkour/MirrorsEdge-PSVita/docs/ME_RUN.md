# Roof Run - Windows and Vita3K

This is a short, original time trial on the user's SP00 roofs. Cross six gates
in order. The timer starts with movement or jump. Falls return you to the last
gate without stopping the timer. The app does not run the tutorial mission,
Kismet, character animation, audio or the 469 unbound TdGame natives.

## Play

Historical experiment only. Use [the UE3 boot target](ME_BOOT.md) for engine
work. The archived builds are `E:\PSVita\Mirrors-Edge\MirrorsEdge-Data\Play-Vita3K.cmd`
and `E:\PSVita\Mirrors-Edge\MirrorsEdge-Data\RoofRun.exe`.
The emulator uses its own portable tree and the title ID `MERR00001`.

| Action | Windows | Vita | Vita3K keyboard (US physical positions) |
|---|---|---|---|
| Move | WASD or ZQSD | Left stick | WASD (ZQSD on AZERTY) |
| Look | Click to capture mouse, Tab to release, or arrows | Right stick | IJKL |
| Face next gate | Hold Shift | Hold R trigger | Hold E |
| Jump, vault, climb | Space | Cross or L trigger | X or Q |
| Return to gate | T | Select | Right Shift |
| New run | R | Start | Enter |

Windows: P pauses, Esc quits. Close the SDL window to leave Vita3K.
For an easier run, hold forward and the aim button. Jump before the red
barrier and at the stripes on the ramp. Hold jump against the fence, release
before the next gap, jump again at the second stripes, and vault the duct.
Hold jump at the last board for the push-off to the finish. Jump is
edge-triggered; release it between obstacles. Aim does not jump for you.

## Rebuild from local data

Use the [MEP1 cook](ME_GOG_41238.md) with its default 256-pixel limit and the
expanded `plain/Tutorial_p.upk` from the same build. The following commands
run from the checkout. All outputs, including proof images, stay outside it.
Windows PowerShell, MinGW-w64, Python 3.10+, NumPy and Pillow:

```powershell
$D = 'E:\PSVita\Mirrors-Edge\MirrorsEdge-Data'
$env:PYTHONUTF8 = '1'
$env:PYTHONIOENCODING = 'utf-8'
python -B tools/me_run_cook.py "$D\tutorial.mep" "$D\plain\Tutorial_p.upk" "$D\run.mep"
g++ -std=c++17 -O2 -static -mwindows src/run/run.cpp src/run/frame.cpp `
    src/run/course_test.cpp src/run/windows.cpp -o "$D\RoofRun.exe" -lopengl32 -lgdi32 -luser32
$p = Start-Process "$D\RoofRun.exe" -ArgumentList '--test' -PassThru -Wait `
    -RedirectStandardOutput "$D\course.log"
if ($p.ExitCode) { throw "Course test failed: $($p.ExitCode)" }
Get-Content "$D\course.log" -Tail 1
```

The executable looks for `run.mep` beside itself. `--probe` is a separate
12-second window input check: move, turn and jump. It records `roof-probe.log`
and two PPMs beside the executable, not a scripted result.

VitaSDK under Ubuntu 24.04/WSL, GCC 15.2, CMake and Ninja. Tested with
`vitasdk-bootstrap-x86_64-linux-gnu.tar.bz2` from the VitaSDK autobuild
`sdk-vita_softfp-snapshot-20261123.969.1`, extracted to the data root.
This standalone project uses two existing GXP shaders. Do not build the
inherited AMR app or run its deployment scripts for this trial.

```bash
D=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data
export VITASDK="$D/vitasdk"
export PATH="$VITASDK/bin:$PATH"
cmake -S src/run -B "$D/run-vita" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" -DCMAKE_BUILD_TYPE=Release
cmake --build "$D/run-vita" -j 6
unzip -l "$D/run-vita/RoofRun.vpk"
```

The VPK contains only the SELF, SFO and shaders. For a fresh Windows emulator,
extract the x64 Vita3K release to `$D\vita3k`, create its `portable` directory
**before** the first launch, and run `Vita3K.exe --help` once there to
initialize the portable config. Use a dedicated copy: staging updates the
local `MERR00001` title and `ux0:data/roofrun/run.mep`. Do not run two
instances from the same tree. No firmware install or physical console was used.

```powershell
python -B tools/me_run_vita3k.py $D --probe      # rendered replay, then exit
python -B tools/me_run_vita3k.py $D --live-probe # 360 frames, manual controls
python -B tools/me_run_vita3k.py $D              # interactive, no frame limit
```

`--stage` prepares the same files without starting the emulator. The prepared
launcher simply runs `Vita3K.exe --frontend sdl -r MERR00001 -c <absolute path to
portable\roofrun.yml> -f -w -B OpenGL` from the dedicated emulator directory.
Logs and 960x544 raw RGBA captures are in
`vita3k/portable/fs/ux0/data/roofrun`. A capture replay enables surface
synchronization, advances five simulation ticks per rendered frame after ten
idle frames, and does **not** read the pad. Normal play runs at a fixed
120 Hz simulation step with a real-time accumulator. The replay check requires
a fresh log, three distinct nonblank images with a visible HUD, a finish and
clean emulator exit. Use OpenGL: Vulkan intermittently lost the HUD and failed
during shutdown on the tested Windows driver.

## Measured on 2026-12-16

- Native Windows and ARM in Vita3K: the same input-only driver completed two
  consecutive laps of 1,606 ticks each (13.38 simulated seconds). The checks
  also cover blocking, falling, checkpoint recovery, restart, the finish timer
  and a side-wall assist compared with open space.
- Vita3K v0.2.1 4653-afaba4de6, Windows, RX 9070 XT, OpenGL: the rendered
  replay reached gate 6 with six jumps. A separate normal launch with keyboard
  input passed gate 1, moving from `(2310,-1500,4992)` to `(2310,-3744,4996)`
  and turning from yaw -1.571 to -1.041. The last four 60-frame intervals
  through frame 300 took 1,000,576 / 999,688 / 1,000,995 / 998,829 us.
- 93 successful GXM submissions per frame: 90 texture streams plus sky,
  markers/scenery and HUD. App-requested mapped blocks: 41,811,968 user
  bytes and 4,194,304 CDRAM bytes. The 32,385,024 used arena bytes are
  **inside** the mapped user blocks. Newlib reserves a separate 25,165,824
  bytes. These are allocations, not process RSS or peak memory. No hardware
  frame-rate or memory conclusion follows from the emulator.

## Boundaries

`tools/me_run_cook.py` turns MEP1 into a 35,839,932-byte MRR1 stream with
212,645 placed triangles. It selects named diffuse texture candidates from
`ReferencedTextures` for 971 of 980 sections and uses white for the rest.
The first three lightmap planes contribute an approximate vertex color, using
the last UV channel when the lightmap index is absent. This is not the Beast
shader or full material evaluation. Transparent surfaces are treated as opaque.
The skyline, gates, first hurdle and stripes are additions to the course.

Collision uses the highest rasterized roof surface per 10-unit cell, not UE3
collision or a full 3D character capsule. It cannot represent passages under
overhangs. Side running is a brief gravity assist while holding jump next to a
wall. The trial does not bind `TdMove` or change the core loader/VM.
