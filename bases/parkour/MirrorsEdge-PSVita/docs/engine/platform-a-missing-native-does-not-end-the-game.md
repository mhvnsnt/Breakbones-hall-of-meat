---
title: A native that is missing does not end the game of a player
kind: platform
scope: engine-in-game-file
status: host-proven
commits: [144c0c2f]
files: [src/core/vm.h, src/core/vm.cpp, src/core/world.h, src/core/world.cpp, src/core/me_sp01.cpp, src/core/me_world.cpp, src/vita/me_sp01_vita.h, src/vita/me_sp01_vita.cpp, src/vita/scene_app.cpp, src/vita/me_main.cpp, tools/perf_check.py, tools/deploy/quick_console.py]
games: [Mirror's Edge]
---
## Problem
One call of a native that we do not have closed the program. The call throws
and cuts the script off. The error stays in the lists of the world, and
`player_view` answers no as long as one is there. The next picture is then
"live view failed" and the main loop returns. Any other script error did the
same, and state code that met one never ran again.

## Cause
The check was made for tests, where the first error must stop the run. The
program of the player used the same check.

## Change
`Vm::set_strict`. Strict is the default, so each test and tool still stops.
Only `me_main` turns it off, for the prologue, the chapters and the timed runs
alike. No `#ifdef` decides it. When it is off:

- A missing native evaluates its arguments, so the bytecode stays in step. An
  out parameter keeps its value. The answer is zero, None or an empty text.
- In state code the script goes on at the next tick, whether the native is
  latent or not. A state that loops on it costs one round a tick.
- In a function, 10,000 such calls in one tick stop that function with an
  error. The limit is ours. `Jump` and `JumpIfNot` of the PC (0x0113FEF0,
  0x0113FF10) count nothing, so the PC would hang in the same loop.
- An error, a missing native or an asset that a level lacks gives one line
  `script error: ...` in the log for each name. The view goes on.

At the end of a run the program writes `script errors at the end: N` and all
names. `perf_check.py`, which `accept.py` uses, and `quick_console.py` count any
of these lines as a failure of the run.

## Why it is safe
Nothing changes while no native is missing: the new code stands behind the
test that threw before. The error of a wrong object or of wrong bytecode still
ends the function where it happens.

## Proof
`vm_a_missing_native_stops_the_script_only_when_strict` calls one from a
function, from the host as a timer does, in a loop, in a latent state and in a
state that polls, in the original and in the decoded code. The function and the
latent state are red in the strict mode first. `me_a_missing_native_ends_only_a_strict_game` does it in
the training level from the one second timer of the game: the strict view fails,
the other goes on for 180 ticks and says the name once. The two harnesses have
a case with such a line that must be red.

## Gain
None in time. A gap of ours costs the effect of that native, not the game.

## Limits and reuse
The Vita compiler takes the changed files without an error (syntax check only, no build). Not run on the console. A loop in a function that depends on an earlier answer
without asking again has no limit, as on the PC. State code that meets a real
error, and not a missing native, still stops for that actor.
