---
title: Fill the objects of a returning level by the copy plan of their class
kind: perf
scope: engine
status: host-proven
commits: [6f4023e4]
files: [src/core/linker.cpp, src/core/linker.h, src/vita/me_main.cpp, tests/unit/test_me_respawn_reload.cpp]
games: [Mirror's Edge]
---
## Problem
A respawn [loads the script levels again](rule-script-level-reload.md). In the Office that makes
18,769 objects again.

## Cause
Each object first receives the values of its template, then the values of its file. The first part
went property by property. Before it, the new storage was destroyed and cleared, although nothing had
been written to it.

## Change
- `restore_instance` copies a template of the same class with `struct_copy`, which uses
  [the copy plan](perf-object-copy-plan.md) of the class. A template of another class keeps the
  former loop.
- The storage is destroyed and cleared only from the second list of values that is tried.
- `restore_slow.flag` on the console, or `ME_RESTORE_SLOW=1`, gives the former way.
  The variable is read without a guard on `__vita__`, as `world.cpp` reads its switches. The console has no
  such variable, and `me_main.cpp` then sets the switch from the flag. `ME_NATIVES_REREAD` is read the same way.

## Why it is safe
Both ways copy the same properties of the same template. The storage comes from `calloc`, so it is
already clear for the first list.

## Proof
The cases of [the held animations](perf-respawn-held-animations.md) switch both changes together and
compare every value of every object after a respawn. With a copy that misses the last
value of each class, 2,930 objects of the Chase differ.

## Gain
### Host
One reload on the host, mean of two deaths, in millions of instructions. The animations are
[held](perf-respawn-held-animations.md) in both columns for the Office.

| Office | Before | After |
|---|---|---|
| Making the objects again | 398.6 | 302.8 |
| Whole reload | 799.3 | 703.8 |

Both changes together: 846.6 to 703.8 in the Office (17 % less), 678.7 to 556.3 in the Chase (18 %).

### Vita
Not measured. Compare `link_us` of the reload line with and without the flag file.

## Limits and reuse
Reading the values of the file is the larger part of the relink, and is unchanged.
