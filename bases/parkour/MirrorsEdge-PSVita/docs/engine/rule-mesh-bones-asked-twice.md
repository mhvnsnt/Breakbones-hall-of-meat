---
title: The bones of a mesh do not depend on who asked before
kind: rule
scope: engine
status: host-proven
commits: [0b9fa631, dea8a0ab, 1ebce9f6]
files: [src/core/animtree.cpp, src/core/animtree.h, src/core/me_matinee.cpp, src/core/skelmesh.cpp, src/core/package.cpp]
games: [Mirror's Edge]
---
## Problem

In Jacknife the game stops when Stormdrain_StdP_Spt arrives: "native export is unavailable after package release". It happens on a resume at Gate1, and when that level is asked for in play from the zone before it. MEASURED on f453fd89, the build of 24 December.

## Cause

The startup packages are closed after the start. Of some meshes and clips the engine keeps the file bytes for later, and the first full read uses them up. That is right for the trees: what they decode stays in a shared cache. Matinee also asked with a full read and kept the bones for itself. In this level it moves several policemen with one mesh, CH_TKY_Cop_SWAT of TdGame. The first question got the bytes and the second none.

## Change

A question for a mesh or a clip must have the same answer whoever asked before.

- A full read that uses up kept bytes belongs to the shared cache only (`ensure_mesh`, `decode_sequence`). The cache keeps the result as long as the object lives.
- Anyone else reads without using up (`peek_native_export`), or asks the cache.

`animtree_bind_pose` gives Matinee the bones: from the decoded mesh if a tree has one, else from the kept bytes, which stay.

## Why it is safe

The decoded mesh and the first 16 KB of the file go through the same parser, and the case compares the poses bit for bit. A mesh that no tree has decoded is read as before.

Who else reads bytes that are there once, by reading the code:

| Question | Bytes used up | State |
| --- | --- | --- |
| Whole mesh of a tree | yes | kept in the cache |
| Clip of a tree | yes | kept in the cache |
| Import frame and sockets of a mesh | no | kept in their own table |
| Bones for Matinee | no | this sheet |
| Root tracks for the moves of the player (`MeParkourInput`) | would be | asked at the start, before anything is kept and while the files are open. A second one in play would break the rule |
| Walls (`collision.cpp`) and drawn meshes (`mesh.cpp`) | would be | only meshes with bones and clips are ever kept, so a closed package has none of theirs. They fail always, not only the second time |
| Walls prepared by the loading thread (`take_collision`) | moved to the one that asks | one owner, the arrival of the level. Without them it reads the file |
| List of read errors (`take_native_export_errors`) | emptied by the first that asks | asked at the start, at an arrival and after a tick. An error can so be reported at another place than its cause |

Sounds were not studied to the end: their data comes from the banks on the card, which stay readable.

## Proof

Each is red on f453fd89 and green now, with the packages of Jacknife (`ME_CAMPAIGN_PLAIN`):

- `me_campaign_resume_gate`: resume at Gate1. Four ticks only: on the sixth a volume asks for Stormdrain_StdP_Bac, which stands in no zone and has no walls in this harness.
- `me_campaign_walk_to_gate`: the nine levels of the next zone asked for in play, then 60 ticks. Stormdrain_StdP_Bac is left out for the same reason. She does not walk, the case asks for the levels.
- `me_matinee_shares_a_mesh_of_a_closed_package`: seven rigs on one mesh, asked while the package is open, closed, a second time, and after a tree has decoded the mesh. The pose is the same bit for bit. Without 1ebce9f6 only the last question is red.
- `me_matinee_finds_the_bones_after_a_tree`: the 55 placed skeletons of the tutorial packages (needs `D`).

## Limits and reuse

A mesh of a startup package that nobody kept at the start and no tree has decoded still has no answer. MEASURED in a session of Jacknife after its start: of the 14 such meshes of TdGame only the riot shield (`WP_RiotShield.SK_WP_RiotShield`) has none. A program looked through the 641 packages for placed skeletal actors with a mesh from another package that hang on a Matinee: 18 levels, with the policeman, Faith, the valve and the FN SCAR, and none with the shield. Other chapters were not started.
