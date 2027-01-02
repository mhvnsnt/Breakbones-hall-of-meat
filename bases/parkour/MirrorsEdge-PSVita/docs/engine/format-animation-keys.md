---
title: How animation keys are packed and played
kind: format
scope: engine
status: host-proven
commits: [8d202d24, 1bbce7ac, 80f56061]
files: [src/core/anim.cpp, src/core/anim.h, src/core/anim_sampling.h, src/core/me_matinee.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Characters fold on themselves or slide by one key when a detail of the key format is wrong.

## Cause
`CompressedTrackOffsets` gives, for each track, the position and number of translation and rotation keys. The rest is a
convention of the native code.

## Change
- A rotation stores x, y, z; w is the positive root of what remains.
- With a package version under 761, a rotation track with more than one key starts with 24 bytes (minimum and range),
  even in formats that do not use them. A track with one key has no such header and stores three full floats.
- Alice: translation as three floats, rotation as three floats. Mirror's Edge, over the 3575 clips of the story maps:
  48 bits (3184), 32 bits (376, all in Boat_p) and three floats (15). One reader handles the three. Before, the 32-bit
  reader only served cutscenes, so 14 of the 16 checkpoints of Boat_p stopped at start.
- The 24-byte header holds the minimum, then the extent of each component. A component that is always zero has an extent of 1.
- Keys are equally spaced. A looping clip of N keys has N intervals, the last one going back to the first key. A clip that
  does not loop has N - 1 in Mirror's Edge, and N in the Alice rule.
- Between two keys, Mirror's Edge mixes linearly along the shortest way and normalizes. Alice's code uses a slerp.
- Stored rotations of child bones are the inverse of those of the skeleton. On PC the root is not inverted.
- Tracks are matched to bones **by name**, not by position.

## Why it is safe
The parser checks that offsets follow each other without a hole and end at the size of the stream.

## Proof
285 sequences of Alice decoded without error; one pose compared with the export of UE Viewer, 104 of 104 bones. PC rule for
the mix: 0x00d08092 in the executable.

32-bit keys: on 9748 tracks of Boat_p, the decoded keys span the minimum and extent stored by the original compressor,
within one quantization step on every component. The same check gives the same result on 5274 tracks in 48 bits.

## Limits and reuse
The other formats are decoded but were not met in these games. The slerp for Alice was not compared with the original.
Attached props: [child bone rule](rule-prop-child-bone-convention.md). Detail: [SKELETAL.md](../SKELETAL.md).
