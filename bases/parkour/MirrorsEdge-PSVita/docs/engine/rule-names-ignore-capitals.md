---
title: Names from two sources are equal without their capitals
kind: rule
scope: engine
status: host-proven
commits: [ad875354]
files: [src/core/names.h, src/vita/me_sp01_vita.cpp, src/vita/me_characters.cpp, src/vita/me_mesh_level.cpp, src/core/animtree.cpp, src/core/particle_program.cpp, src/core/audio_data.cpp, src/core/audio_runtime.cpp, src/core/skelmesh.cpp, src/core/me_sp01.cpp, src/vita/alice_file.cpp, src/vita/w1_meeting.cpp, tests/unit/test_props.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge, Alice: Madness Returns]
---
## Problem
The unit group `checkpoint_` stopped with "incompatible SP01 first-person bone 0". The skeleton was the right one.

## Cause
UE3 names ignore capitals. The table of names keeps the spelling it meets first and shows that one for all. An earlier case had made
the name "Root". The live skeleton then called its first bone "Root" and the cooked character file said "root". The check of the
two skeletons compared the text, with the capitals.

## Change
`same_name(a, b)` compares two texts as UE3 compares names. It is used where a name meets a text that does not come from the
table of names:
- a cooked file: bones of the characters, the weapons, the levels of detail, the ragdoll bodies, the meeting of Alice;
- a literal of the engine: the bones `root`, `Bip01`, `RefBox`, the parameters `Owner` and `ExcessTime`, `RawDistributionVector`,
  the classes of the audio graph, the animation sets `AS_AI...`.

Two live names are still compared with `==` on their number.

## Why it is safe
It can only accept more: a name that was equal stays equal. Two bones of one skeleton cannot differ by capitals alone, because the
table of names could not tell them apart either.

## Proof
`me_sp01_vita_takes_a_skeleton_with_other_capitals` changes the capitals of three bones in a copy of the cooked files. It fails with
the old comparison, with the message above, and passes with the new one. `names_from_two_sources_compare_without_capitals` holds the edge cases.
The group `checkpoint_` runs to its end: 27 pass, 6 have no data here.

Can a real session meet it? MEASURED, no, not with today's data and code:
- The 641 packages of the game hold 54,770 names. Only one has two spellings, `WeaponPose`, and it is not a bone.
- The 698 cooked character files on this machine hold 265 bone names, all spelled as in the packages.
- No literal of the engine that runs on the console spells a bone with other capitals.

So neither another chapter after Flight, nor a restore, nor a Matinee that comes first can do it. A new literal could.

## Gain
None in time. Host: not measured. Vita: not measured.

## Limits and reuse
Left as they are, because no spelling differs today: the paths of classes in Kismet, streaming and particles (`path() == "Engine.Level"`
and the like), two properties of Core.Object in `vm.cpp`, and the last test of an actor path in `scene_binding.cpp`, which is meant to see capitals.
**A text from a file and a name from the table are two sources. Compare them with `same_name`.**
