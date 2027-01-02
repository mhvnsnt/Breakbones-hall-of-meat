# PC oracle

Records what the retail PC game (GOG build 41238) does on every engine tick for
a fixed input tape, and writes the same CSV from our engine so the two can be
compared. A `pc_*.csv` trace is read out of the running `MirrorsEdge.exe`; a
`ours_*.csv` trace comes from our engine. Never relabel one as the other.

Game files, traces and saves stay outside the repository.

## Data directory

`--data` points at a directory you prepare once:

| Path | Content |
| --- | --- |
| `game/` | A copy of the installed game. `Binaries/MirrorsEdge.exe` must have SHA-256 `58de3df2...60a3dd`; every hook address belongs to that build. `Engine/Shaders/*.usf` must be present, even without rendering, or the boot hangs. |
| `docs-template/EA Games/` | A copy of `Documents\EA Games`. Each run gets a fresh copy in `docs-run/`; the real folder is never opened. |
| `bin/` | Output of `build.bat <data>\bin` (MSVC 2019, x86). `--bin <dir>` uses another build of the recorder. |

## Record the PC game

    python launch.py --data <data> --tape tapes/sp00_stairs.tape --out <traces>/pc.csv
    python launch.py --data <data> --tape tapes/sp00_stairs.tape --out <traces>/pc_d3d.csv --mode d3d

Always use `launch.py`. It starts the game suspended and resumes it only when
every guard is in place:

- the default null-RHI run lives on a private desktop that is never shown;
- `--mode d3d` renders. D3D9 has no device on a hidden desktop, so the 640x360
  window sits on the current desktop, outside every monitor;
- windowed mode is forced in `CreateDevice` and `Reset`, and the display mode
  calls are blocked;
- the process is killed on timeout, on a display mode change, or when one of
  its windows touches a monitor;
- focus, cursor, hotkeys, registry writes and sockets are stubbed.

The retail game throws its command line away. The recorder puts ours back where
`appInit` reads it; without that, no switch has any effect.

### Recordings for the gates

    python record_needed.py --data <data> --out <folder> [--list]

This records the scenes that `games/<game>.json` names, three times each, with the start films, the sound and
PhysX, and writes a manifest beside each table. `--list` only prints the runs and their length. The game is heard, and
it uses the graphics card: ask before you start it. `launch.py --silent` and `--physx off` make recordings that the
gates refuse.

## Flight automatic player

See [Flight automatic player](../../docs/FLIGHT_PLAYER.md) for per-checkpoint runs.
With `--route`, the recorder reads the current pawn each tick and supplies an
emulated pad. This mode never calls the tape interpreter or its pose commands.
It writes `TRACE.csv.tsv` beside each tick recording. Use `--checkpoint NAME`
and `--hz 60`. Route runs stop on death or pawn replacement.

## How a run is made repeatable

- **Time step:** `-BENCHMARK` makes the game use a constant 1/30 s. `--hz 60` steps like a faster PC; ledge grabs depend on it.
- **Pose:** native `AActor::SetLocation`, plus direct writes of rotation,
  velocity and acceleration. A segment settles 45 ticks, then returns to the
  resting position with zero velocity.
- **Input:** the stick axes are written into `PlayerInput` just before the
  controller receives `PlayerTick`. `sp00_stairs_pad.tape` ends with a segment
  driven through `XInputGetState` instead.
- **Random seed:** `srand` always gets 1.
- **Sample:** taken when `UTdGameEngine::Tick` returns. `view_pitch` and `fov` are the camera's of that tick.

## Tapes

| Tape | Content | Starts |
| --- | --- | --- |
| `sp00_stairs`, `sp00_stairs_pad` | The staircase, field and pad input | `*_exact`, `forward*`, `reverse`, `offcentre` follow a teleport to the resting pose |
| `sp00_rest_starts` | Walks out of the settle | Natural |
| `sp00_natural` | Railings, plank drop, scaffold, crouch | Natural, except `bevel_idle`, `sunk`, `clear_land`, `crouch_land` and `clear_hard`, which follow a `put` |
| `sp00_box_natural` | Step heights and headroom on moved boxes | `step*_rest` and `low*_rest` are natural; `deep`, `deep_low`, `gone_settle` follow a `put`, `deep_raw` a `raw` |
| `sp00_buttons` | Crouch, jump, 180 turn, slide, vault | Natural |
| `sp00_bar_turn` | The turn on a bar, pressed 9, 12, 15 and 18 ticks after she takes it. The golden file also has the yaw | Each follows a `put` in the air with a `vel` |
| `sp00_air_turn_look` | The turn in the air after a look of 0, 20, -20 and 45 degrees. The golden file also has the yaw of her body and of the view | Each follows a `put` |
| `sp00_rail_flat`, `sp00_rail_flat_60` | The railing at the planks from flat boards, where only the timer ends the vault, and after a jump. The second is for 60 Hz: a tick of a tape is one frame | Natural |
| `sp01b_lift_death`, `sp01b_lift_policeman` | The lift of Flight: a death after the button, a policeman in front of it | All follow a `put`. Run with `--map "Escape_p?LoadCheckpoint=Chase_SolarPanels?Game=TdGame.TdSPStoryGame?AllowCPSaving=FALSE"` |
| `sp01b_lift_buttons` | The call button and the inside button of the first lift, pressed; one picture every 0.3 s | Natural presses after a `put`. Needs `--mode d3d` and the checkpoint `after_intro_flight` |
| `sp00_walk_cases`, `sp00_box_steps` | The exact poses of the unit test | For analysis: many begin in a wall or in exact contact |

A natural segment follows a settle with no teleport in between. Judge movement
from rest on those only.

The basic ops are described at the top of `tapes/sp00_stairs.tape`. The others:

| Op | Effect |
| --- | --- |
| `put - x y z [yaw]` | `FarMoveActor` without the encroachment test; clears `Base` |
| `raw - x y z [yaw]` | Writes `Location` only; `Base` and `Floor` stay |
| `vel - x y z` | Writes `Velocity` |
| `setf <float> v`, `setb <bool> 0/1` | Writes a pawn property |
| `until <label> max forward strafe state` | Ticks until `MovementState` is `state` |
| `drive <label> yaw forward strafe jump next_yaw turn` | One 1/30 s tick of our engine, with its axes and its raw `aTurn`; at `--hz 60` the view goes to `next_yaw` over the ticks. To give the PC game a tick table of the automatic player |
| `press`, `release` `jump`, `crouch`, `turn` or `use` | Sends LeftShoulder, LeftTrigger, RightShoulder or A to `UPlayerInput::InputKey`; the game's bindings do the rest |
| `box <actor> x y z [bounds]` | Moves a `BlockingVolume` and checks its bounds |
| `hide <actor>` or `hide base`, then `1` or `0` | Takes its component out of collision, or puts it back |
| `move <actor> x y z` | `FarMoveActor` on an actor of the persistent map, such as a bot |
| `call <function>` | Calls a pawn function without parameters, such as `Suicide` |
| `respawn x` | Goes on recording with the new pawn after a death |
| `watch <package prefix>` | Logs trigger counts, movers and level objects of these packages, and all bots, when they change (`W <frame> ...`) |
| `phys <label> count ax ay az` | Calls `performPhysics` alone |
| `shot <name> x y z yaw pitch ticks` | Holds the camera there (radians) and saves `<name>.bmp` next to the trace; needs `--mode d3d` |
| `look - pitch` | Holds this view pitch (radians) over the ticks that follow; `-9` lets go |
| `snap <name>` | Saves the next frame as `<name>.bmp` while the pawn goes on; needs `--mode d3d` |

During `shot` and `look` the log has a `camera` line per tick: the eye, the eye less the pawn, the view
rotation, the field of view and the move.

While the frame of a shot is drawn, the log also gets the constants and the
exposure of the tone mapping pass, and how often each named sampler was bound
with sRGB decoding on or off. `sp01_office_shots` is the tape for the image
check of cooked scenes.

A pawn that dies is replaced, and the recorder stops with exit code 82, unless the tape
says `respawn x`. Put deadly falls last and keep them short.

Keep a pad
segment last: the pawn stopped ticking shortly after one, for a reason that was
not established.

## Record our engine

Build the `pc_oracle_host_trace` target, set `ME_SP00_DATA` and `ME_SP00_ALC` as
for the collision tests, then replay the same tape:

    pc_oracle_host_trace tapes/sp00_rest_starts.tape ours.csv
    pc_oracle_host_trace tapes/sp00_rest_starts.tape ours.csv --write-pose

`place` runs the native `SetLocation`, as the recorder does. `--write-pose`
writes `Location` directly, as the unit test harness does.

A teleport is not a neutral start: on PC it clears `Base` and sets `Floor` to
(0,0,1). See the last column of the tape table.

## Compare

    python diff.py pc.csv ours.csv --a-label walk_r --b-label walk_r

Prints the first diverging tick and field, then the largest delta per field.
Default tolerance 0.01; `--exact` compares the printed values. Exit code 1 means
the traces diverge.
