---
title: The faces of the story figures move when they speak
kind: rule
scope: engine
status: host-proven
commits: [c7a6d49fb]
files: [src/core/face_anim.cpp, src/core/face_anim.h, src/core/animtree.cpp, src/core/matinee.cpp, src/core/me_matinee.cpp, src/core/natives_engine.cpp, src/core/pose_plan.cpp, src/core/world.cpp, tests/unit/test_me_face.cpp, tools/pc_function_bench/face_vectors.py]
games: [Mirror's Edge]
---
## Problem
Kate, Celeste, Jacknife, Ropeburn, Miller and Kreeg speak with a closed mouth. The original plays a FaceFX clip on their face.

## Cause
Nothing read the two kinds of assets. The track `InterpTrackFaceFX` was taken as a source of sound, and
`SkeletalMeshComponent.PlayFaceFXAnim` answered that nothing started.

## Change
- `read_face_rig` reads a `FaceFXAsset`: what each pose does to each bone, and the graph that leads from the curves of a clip
  to the poses. `read_face_clips` reads a `FaceFXAnimSet`. Both check every count, and refuse with the reason what no clip of
  the game uses: another version, other kinds of nodes and links. `TdGame` has two assets of an older version, without a clip.
- `face_curve`, `face_graph` and `face_move` give the curves (0x013bbdc0), the graph (0x013bdae0) and the bones (0x00d21f00).
  The game always adds the face to the clip of the body (`FXBM_Additive`, the default of the class). What the face adds does
  not depend on the body, so it is computed once for each tick.
- The clock of a clip is `WorldInfo.AudioTimeSeconds`, which we now keep. It starts at zero with the world (0x00b88618) and
  goes on without the time dilation (0x00b5b9d4). The files hold the value of the editor instead, 1,276,200 s in the training
  level, and a float of that size cannot count thirtieths of a second. A restart from a checkpoint sets it to zero, and no
  face speaks on. A clip starts with its first tick. After the last key the last face shows for one frame, then the clip is over (0x013ab300).
- The track starts a clip when the scene goes forward over its key, also for the first update when a key already rules. A jump
  starts none (0x00e49e90). A scene that starts again plays the clip again, also when its key lies at zero. The start of the scene mounts the sets of the track (0x00e3d5b0), its end stops the face
  (0x00e3d650). Only a `SkeletalMeshActor` has a face for a track, as on the PC.
- `PlayFaceFXAnim`, `StopFaceFXAnim`, `IsPlayingFaceFXAnim` and `MountFaceFXAnimSet` do their work. A clip that is not in the
  set stops the face and answers false (0x00d1f670).
- The pose of a tree takes the face after its clips and before its controls. A figure of a scene takes it last, and gives the
  bones back before the next frame.

`faces_still.flag` or `ME_FACES_STILL` keeps the faces still, as before. No asset is then read or kept, and a track does no work.
With the faces on, a track reads the names of a clip only when another key begins to rule.

## Why it is safe
Without a clip that plays, a pose asks one empty table and nothing changes. The assets are read while their package is open,
with the other things that a level keeps, and leave with their level.

## Proof
- `me_face_gives_the_numbers_of_the_pc`: a small face that a program made up, against the numbers of `MirrorsEdge.exe` in an
  emulator, bit for bit. It reaches both ways to blend, a changed sign and the return to length one.
- `me_face_of_the_game_gives_the_numbers_of_the_pc`: the same with the six faces of the game and their clips, 63,600 weights
  and 13,200 bones, no number differs. It needs `ME_FACE_PC`, a folder that `face_vectors.py` fills from the game.
- `me_face_reader_refuses_what_it_does_not_know`: each shorter file, and each byte changed in turn.
- `me_face_clock_starts_with_the_first_tick_and_ends_with_the_last_key`.
- `me_face_tracks_of_the_game_move_and_let_go`: the 13 tracks of eight levels. Nine have their clip, and each plays to its last
  key, between 145 and 3,473 frames of 1/30 s. All 33 bones of the face are in the mesh and rest in the same pose. After the
  clip the body has the bytes of a pose without a face. A jump starts nothing, the end of the scene or of its level ends the face, and a
  second start of the scene plays the clip again. A clip on a figure that no scene has posed yet leaves nothing behind.
- `me_face_lies_over_the_pose_of_a_tree`: the handler of the action starts a clip on a body with an animation tree. Each bone
  of the face stands where the pose without it and the face alone put it, no other bone changes, in the plan and in the whole
  pose. The idle of the body draws from a sequence that a new game does not start again, so each start gets the same seed.
- `me_face_switched_off_reads_nothing`: with the switch a level keeps no asset and no set.
- `me_face_comes_before_the_controls`: a control that moves a bone in its own space follows the axes that the face has turned.

Ten wrong programs, one for each rule of the arithmetic, the clock and the reader, were red. So were nine wrong
engines: a jump that starts a clip, a scene or a level that ends without its face, a body that keeps the face, the clock of the files, no
face in the plan, none in the whole pose, the face after the controls, and a second start without the clip.

## Limits and reuse
- Four tracks (three of the training level, one of chapter 2) and two actions of the training level name a clip that is not in
  the files of the game. Those faces rest, on the PC too.
- Each clip names a sound. All of these sounds are empty in the game, and the voices come from other actions of the scenes. The
  test asks that this stays so, because a sound with a voice would not be played here.
- The original takes the clock of the sound instead when the sound plays. No clip of the game has one.
- Not measured on the console yet. While a figure speaks, a tick computes up to 33 bones for it.
