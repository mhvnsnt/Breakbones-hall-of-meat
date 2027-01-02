---
title: The director track of a Matinee moves the view of the player and gives it back
kind: rule
scope: engine
status: host-proven
commits: [d178e9d4, 98a9ca48, 38fcb9d5, c86a30f0, f8f88f7d]
files: [src/host/director_bench.cpp, src/core/matinee.cpp, src/core/matinee.h, src/core/me_title.cpp, src/core/game.cpp, src/core/live_camera.cpp, src/core/live_camera.h, src/vita/me_characters.cpp, src/vita/me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
1. Behind the main menu the camera followed a player who fell under the city for ever.
2. The training course opens on the PC with a flight of the camera over the roofs, 15 s. Ours stood still in her eyes for that time. The last scene of
   the game, 65 s behind the helicopter, had no camera either.

## Cause
Each of the 51 Matinees of `TdMainMenu` has a director track with one cut to a `CameraActor`. `Matinee` knew the cut, for the
streaming of another game, but nothing gave it to the player. The first repair did so for the main menu alone.

READ in the packages: 13 Matinees of the chapters have a director track. Four hold a cut, each at the time 0 without a transition: `Tutorial_Spt`
(the opening), `Scraper_Heli_Spt` (the last scene), and one in `Cranes_Plaza_Spt` and in `Escape_R1_Spt` that only the console command `startflyby` starts.

## Change
`Matinee::direct_view`, after 0x00e42290: the cut that has begun last (0x00e3ce70) names a group. The first cut begins just
after its time, a later one at its time. If its actor is not what the
player looks at, the first cut keeps the old target and calls the event `NotifyDirectorControl(true)`, then
`PlayerController.SetViewTarget` with the time of the transition. Without an actor the old target comes back.
`Matinee::end_direct_view`, after 0x00e424a0: the end of the Matinee gives the old target back and calls `NotifyDirectorControl(false)`. It asks for no
view that the player already has. The transition is always of type 1 with the exponent 2.

A scene also ends when its level leaves, at a restart or when the levels change (`Matinee::remove_level`). The view goes back then too. Before, the play was
thrown away and her view could stay on the camera of the film. If what she looked at before leaves as well, she gets her own view. What the PC
does in this very moment is not read: we took its rule for the end of a Matinee.

`start_game` names the controller to the director tracks in every map of Mirror's Edge, as 0x00e42290 goes through all players. The view is then that of a
`CameraActor`, and `me_owner_looks` hides her arms and the weapon in them: these meshes have `bOnlyOwnerSee` (0x00d3a460 gives the picture of
a mesh this flag and its owners).

`director_tracks_off.flag` (host: `ME_DIRECTOR_TRACKS_OFF`) leaves the chapters as they were. The log prints `ME director_tracks_off=`.

## Why it is safe
Only a Matinee with a cut calls anything. In a chapter these are the two above. Any other tick costs one test of a pointer for each Matinee that moves, and one
look at the view target for each picture.

## Proof
MEASURED on the host: 57 s after the menu opened, the city drawn from this camera has its shore, its towers and its horizon where a
capture of the PC has them (looked at, not computed). `tests/test_me_menus_play.py`, walk "city": the lens is the one of the track, the height holds and the camera goes round.
MEASURED: `tools/ui_tree_bench/director.py` runs both PC functions, with 0x00e3ce70 and 0x00e3c540, beside `amr_me_ui director`
on random cuts, times, deleted actors and views: the calls to the controller and the view after each are the same (52,570 values,
0 different). With each of the three old faults put back the bench finds it: the first cut 112, the end 24, the transition 241 different.

MEASURED on the host, the chapters:
- `me_tutorial_opening_returns_the_input_when_the_pc_does`: the pan holds the view from tick 1 to 450 at 30 ticks a second and flies 11,483 units. The view is
  the place and the rotation of its camera in every tick. The PC gives look and buttons back in tick 452. Her arms and legs are hidden for exactly these ticks.
- `me_scene_director_holds_the_view_to_the_end_of_the_game`: 65.0 s, 1,951 ticks, then the view goes back.
  Then the scene runs again and leaves after 10 s: the view is hers again. Red without the repair.
- Wrong program: with `ME_DIRECTOR_TRACKS_OFF=1` both are red.
- `me_ladder_sp00_pipe_chain` was red with the camera on. It pressed buttons during the pan, when a player has no input. A look at a target starts from
  the view of the player (`TdMove.UpdateViewRotation`, `GetActorEyesViewPoint`), so the jump turned her the wrong way, as the scripts of the PC say too.
  `me_keep_tutorial_input`, the start of the cases that skip the opening, now skips its camera as well as its input lock.
- Looked at, not compared with the PC: six pictures of `me_path_view` from the cameras of the pan. It flies over the roofs of the course and ends in her eyes.

The commit 38fcb9d5, which brought the rules of the first cut, of the end and of the transition, says that its bench had not run yet.
It ran in 98a9ca48, with the result above.

## Limits and reuse
- A director track without any cut: the PC still calls `NotifyDirectorControl(false)` at its end, ours does nothing. Nine Matinees of the chapters are like
  that. The event is empty in the scripts of Mirror's Edge, so nobody can see it. What the controller answers for its view (0x00fa6680) was given to the bench, not compared.
- A cut with a transition time stops the script: `SetViewTarget` has no timed blend yet. The menu has none.
- The PC draws the body that others see of her (`Mesh3p`) while a camera looks at the place where she stands. Ours has no such picture of her.
- The frame time of the console during the pan is not measured. The camera looks down on the whole course, which she never does.
- The PC has no record of the camera in the opening yet. Its end is the tick in which the PC gives the input back.
- Any UE3 game: set `directed_player` once the controller exists.
