---
title: Give the checks of the host one name, and prove that the game is the same without them
kind: platform
scope: engine
status: host-proven
commits: [cd7b1ab5, df674bf6, 98f94fd0, a687d96b, 08cc4525]
files: [src/core/host_checks.h, src/core/native_thread.h, src/core/world.cpp, src/core/actor_collision.cpp, src/core/collision.cpp, src/core/animtree.cpp, src/core/props.cpp, src/core/matinee.cpp, src/core/linker.cpp, src/core/drawn_poses.cpp, src/core/drawn_poses.h, src/vita/level_resident.cpp, src/core/ai_arrival.cpp, src/core/template_copy.cpp, src/core/spawn_cost.h, src/core/me_save.cpp, src/core/me_save.h, tools/gates/needs.py]
games: [Mirror's Edge, Alice]
---
## Problem
Each fast way of the engine keeps a check on the host that compares it with the full one. These checks stood in
`#ifndef __vita__`, like the few places where the console really runs other code. A reader could not tell one from the
other, and the gate counted 9 files with more console conditions than before.

## Cause
One condition served two purposes: "this is only a check" and "the console does this in another way".

## Change
- `host_checks.h` defines `ME_HOST_CHECKS`: 1 on the host, 0 on the console, 0 on a host built with
  `-DME_HOST_CHECKS=0`. The checks, their counts and the profile of the scripts use this name.
- The wait for another thread's last pose is a platform function, `short_wait` in `native_thread.h`.
- The slow card of a test is a hook that the test sets, `Resident::before_read`, instead of an environment variable
  read by the engine.
- The size of a collision box is checked on every platform.

The gate (`vita-conditionals`) still refuses a new `__vita__` in a file. It also refuses a file that uses the name
without its header: an unknown name counts as 0 there, and the check would be gone without a word.

On 24 December four more things of the host went under the name: `ME_AI_ARRIVAL`, `ME_TEMPLATE_LIST_SLOW` with its check, the
clock that a test puts in place of the one of `spawn_cost.h`, and `me_save_step`, which lets a test stop a save at any step.

On 25 December `level_resident.cpp` got its own include of `host_checks.h`, because the gate asks for it. The header came in through
`level_resident.h` before, so the program did not change.

## Why it is safe
Code under the name may read and report, never write the state of the game. The hashes below prove it for the routes
they play.

## Proof
Flight from Start to Plaza, one hash of all actors per tick, in two host programs built with the name on and off:

| Seed | Ticks | On | Off |
|---|---|---|---|
| 1 | 17,218 | 328a6048da0b9a33 | 328a6048da0b9a33 |
| 2 | 17,354 | 64f1ce95362c5eaa | 64f1ce95362c5eaa |
| 3 | 17,356 | 2a94a5cf9c3ac4dc | 2a94a5cf9c3ac4dc |

`ME_CHECK_AWAKE=1` reports in each run with the name on and in none with it off, so the second program really has no
checks. `test_a_host_check_needs_its_header` covers the gate.

## Gain
Not a performance change. The console program never had these checks.

## Limits and reuse
- Nothing refuses code that writes under the name: build with it off and compare the hashes when a check is added.
- `#ifdef __vita__` stays where the console differs: a packed record, the default of a switch, threads, `ME_GC`.
- Older files still have checks under `__vita__`. Move them when they are touched.
