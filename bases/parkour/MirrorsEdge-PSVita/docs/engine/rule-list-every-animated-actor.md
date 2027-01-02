---
title: Draw every animated actor and pawn, and report the ones that cannot be drawn
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [6bda9ed0, b301045a, 194bab37, 06f364f1, 20c2dc0a, 71bf7e80, 2a0f66120, 5726f236, f51fae19a]
files: [src/core/animtree.cpp, src/vita/render.cpp, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, tools/me_cook_characters.cpp, tools/me_cast_clip.h, tests/unit/test_me_cast_clip.cpp, tests/unit/test_me_sp01_vita.cpp, tools/presence_check/presence_check.py]
games: [Mirror's Edge]
---
## Problem
Flags, hanging sheets, strip curtains and a sheet of paper were missing on the console, and nothing said so.

## Cause
The cook had a fixed list of cinematic meshes. An actor out of this list was skipped in silence. A second group,
`SkeletalMeshActor` objects that no Matinee moves, was never listed: they play a loop by themselves.

## Change
- The cook writes `cast.list` with **every** skeletal actor of the zone: moved by Matinee, or only placed. For a placed
  one, it stores the looping clip and its rate.
- At run time, an actor with a mesh that is not drawn goes to `note_undrawn` with the reason, and the log shows
  `SP01 cast not drawn: ...`. A file required by this world must be present.
- A pawn in play follows the same rule, whatever its template. `bot_rig` maps its body to a cooked mesh. With no
  mesh, or a mesh with another skeleton, the log names the body and the pawn class. Before, such a pawn kept its
  collision and vanished without a line.
- `tools/presence_check` compares the list of meshes drawn by the PC game in a scene with our cooked files.
- An actor whose sets do not hold its clip keeps the bind pose, as on the PC. The cook report names it.
- A clip whose name ends in a number, like `Windy_90`, is found (`tools/me_cast_clip.h`). A cooked name keeps the number
  apart ("Windy", 91), and the cook compared it with the whole text. 46 flags stood still for it: 22 in chapter 1, 13
  in Flight, 11 in the training level. They had been taken for flags without a clip.

- A person of a scene can have a rig of his own in some packs, like Kate in the Office. The code sent every Kate to that
  rig, also in a pack without it, and she was left out although `cast.list` named her file. A pack without the rig now
  takes the file of the list.
- Three file names that no cook makes are gone from the program: `faith-cinematic.vsk`, `cop-assault.vsk`,
  `cop-gunner.vsk`. No package holds a mesh of the first two names. Faith seen from outside is
  `CH_TKY_Crim_Fixer.SK_TKY_Crim_Fixer`, in chapters 7 and 9, and comes from the list.
- A placed actor that cannot fit a shared row keeps its original mesh and gets a
  [dedicated row](rule-placed-body-fits-its-row.md), even when it starts hidden.
- Two zones can name one mesh after different actors: the list takes the first name. An actor without a mesh has a
  whole row in the table. Both stopped `--cast-list` in chapters 7 and 3.

A shared `cast.list` can cover more than one world. Loading it in full kept the meshes, skinning
data and clips of other chapters until the session ended. Look up the chapter of the world's
persistent package before opening the cast files. Keep every placed or Matinee actor whose owner is
the persistent package or **any** of its streaming levels, including future arrivals. Keep all
factory rows. Without a known chapter, load the whole list.

The [pursuit helicopter](rule-pursuit-helicopter.md) also comes from a factory. Cook the E4 aircraft and E7
crew with `me_cook_characters --bots`. Choose the aircraft by the mesh on the component. Flight needs
`helicopter-swat.vsk` and the prologue uses `helicopter.vsk`. Read the import origin and rotation even
when Matinee supplies no pose. Between skin updates, apply the change in the actor transform since the
last skin to the world-space vertices of the aircraft and its attached crew.

## Why it is safe
A skip must always leave a line that a test can find. `tools/perf_check.py` also fails on that line.

A placed actor is found by package and export number. A package outside the chapter cannot
supply that key. A factory product has no such export and may use a mesh from any package, so
the mesh path table stays global. Read and validate the shape of every row. Remember that the
list contained actor rows even when none belong to this world, so lookup and diagnostics still run.
This changes which files are opened, without changing the level manifests or actor lifetimes.

## Proof
List of drawn meshes from the running PC game: with the old cook, the paper and nine flags are missing; with
`cast.list`, nothing. Unit tests fail if the undrawn list is not empty.

`me_flight_bot_without_a_cooked_mesh_is_reported` gives one policeman a body out of the pack and expects its line.
`me_flight_shotgun_officer_is_drawn_with_his_own_bones` draws the officer, then swaps two bones and expects the line.

`me_cast_clip_with_a_number_at_its_end_is_found` is red with the comparison of before. Cast lists cooked again and compared
with those of the release of before: 22 rows of chapter 1, 13 of Flight (zones E0 and E7) and 11 of the training level have
got a clip; no other row has changed for it. A clip file has 13,455 bytes, five files in all. Each flag in view is now
posed in every frame, like the flags that already moved: not measured on the console.

PC reference of 2026-12-22: 14 drawn poses of the officers and 10 of the gunners, 88 matrices each. With these
matrices the cooked meshes differ from the package meshes by 0.00006 units at most. With the bone order of the other
patrol body, 85 vertices of the officer move, by up to 2.7 units.
`me_story_the_people_of_a_scene_are_drawn` starts every scene of a level and asks for a file for each person in it.
In the last level of chapter 9 it finds Kate, Faith, Jacknife, the officers and the helicopter; with the rule of before it
is red on Kate. The cut scenes of 28 zones of chapters 3, 7, 8 and 9 cook to the end (host, 2026-12-25).
`me_flight_factory_bots_have_a_cooked_body` reads every AI factory of Flight E3 to E8 from the packages, met on the
route or not, and asks for a cooked mesh with the same bones.

In `me_flight_helicopter_is_drawn_where_it_flies`, three points on each body follow the current transform.
Disabling the correction produced errors of 68.32 units on the aircraft and 70.00 on the gunners.
With the correction, both rounded to 0.00 across 878 aircraft captures and 1,756 gunner captures.
Only 426 aircraft poses were needed.

Measure the prologue factory mesh along the chassis up axis in both vertex layouts. After 240 ticks
on 0cb26aa7 pitch and roll were zero and height was 0 to 380.7432. With the pilot flying, pitch
and roll were 70 and 38 rotator units. The world vertical interval became -1.2813 to 375.6992
but the same vertices measured -0.0004 to 380.7437 along the chassis. The original one-unit
tolerance and radius check apply in both cases.

On the host, `me_cast_uses_the_whole_chapter_and_cross_package_factories` failed before
f51fae19a because a missing mesh placed in another world blocked startup. It now passes and still
requires a file for a factory from that world, the persistent map and a later arrival.

Compare against 75f361991 with the same chapter cooks, route, seed, console stream model and
`ME_GC=indexed ME_ROUTE_LIMIT=measure ME_SKIN_HASH=1 ME_ROUTE_STATE_HASH=1000`. In chapter 7
the shared list loaded 402 meshes before and 83 after. The measured peak host heap fell from
270.88 to 235.07 MiB. At CarDeck_Upper the route tool projected 252.84 and 222.62 MiB against
its 239.02 MiB budget. The NPC texture block computed from the unique texture chains and the
renderer alignment went from 10.50 to 3.75 MiB. The level pack reservation stayed at 49.50 MiB.
These are separate budgets. The projections are not measurements on a console.

All 21,270 route ticks matched apart from the memory column, including three deaths in both
runs. Skinned vertex hashes matched on every captured frame and the periodic and final world
hashes matched. The console budget check reached Celeste with the same result. Chapter 3 used
the same 52 meshes and 47 textures and matched across 24,632 ticks.

With the same capture settings both chapter 8 runs timed out at route line 247 after 11,085
ticks. An independent resume at 2nd_floor reached the last checkpoint. The projected maximum
on the first segment fell from 239.27 to 211.50 MiB and on the resume from 241.56 to 213.80 MiB.
In chapter 9 the projection at Server_room fell from 236.60 to 209.33 MiB. Both captures reached
End_game at 24,299 ticks without the menu completion order. World and skin hashes matched in
each of these comparisons. Neither capture proves a successful full play with menus.

With menus and skin capture together, chapter 9 reached the title order at 24,301 ticks
with zero deaths in each run. Peak host heap was 272.47 and 240.16 MiB, projected heap
238.83 and 211.57 MiB. Skin hashes matched. Final world hashes differed, including between
two menu runs of the unchanged baseline. In a separate pair of menu runs, per-object hashes
differed on three credit buttons and their string renderers. The components were created in
a different order. Keep the final hash check and treat this case as unresolved.

## Limits and reuse
The rule is for every port: never filter by a list of names without a log. Limits of the present code: 40 props of
1,200 vertices. The check compares names, not positions or counts.
The bodies of the enemies are not named in the code any more: see
[the bodies of the enemies](rule-enemy-bodies-from-templates.md). A pack of before keeps its `cop-support.vsk` and
`cop-patrol-riot.vsk`, which are still read. The officer with a shotgun (`SK_TKY_Cop_Patrol_PK`, one action in E7) has
the 88 bones of the other patrol body, six of them in another order, so one mesh cannot stand for the other.

His template also names a separate head. The PC game does not draw it: the recorded component list of the two officers
holds the body and the shotgun only. Do not add an asset because a template names it; look at what the PC draws.
The weapons are cooked with them: see [the weapon of one zone](rule-weapon-of-one-zone.md).
