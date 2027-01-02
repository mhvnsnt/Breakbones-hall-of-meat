---
title: Keep the turns of a clip in the short form of the package
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [e7a546af]
files: [src/core/anim.cpp, src/core/anim.h, src/core/animtree.cpp, src/vita/me_main.cpp, tests/unit/test_anim.cpp]
games: [Mirror's Edge]
---
## Problem

Chapter 2 keeps 16 MB more in the heap than chapter 1 at its fullest place. A share of it is animation: the engine keeps each clip that ever played decoded until its level goes. That is 13.7 MB at the end of chapter 2. The film of the Office in chapter 1 alone takes 15 MB while it plays.

## Cause

A PC package gives a turn 6 bytes (Fixed48NoW) or 4 bytes (Fixed32NoW). The decoder made four floats of it, 16 bytes, and kept those.

## Change

`QuatKeys` keeps the 16-bit words of the package. A turn becomes a quaternion when a pose reads it, with the decoder that ran at load before. Places stay as they are, because the PC packages hold them as three floats. A track of one turn (Float96NoW) and the clips of the other package family stay whole. A tool that changes a turn gets a whole track.

`whole_keys.flag` (`ME_WHOLE_KEYS=1` on the host) decodes at load as before, for clips that load after it. The program prints it on its own line.

## Why it is safe

The same function decodes the same words, only later. The range check of a Float96NoW key stays at load. The packed track has no other reader: `operator[]` gives a constant value, so an old assignment to a key does not compile.

## Proof

Host, one route of chapter 2 (30,600 frames, seed 2) and the three Flight routes (24,677 frames). The table of ticks and the hash of all skinned vertices of each frame are byte-equal to the program before.

`anim_packed_turns_read_the_same_bits` compares 4,096 random keys of both formats with the decoder, bit by bit. `anim_pc_package_keeps_its_turns_packed` reads a made package; it is red with `ME_WHOLE_KEYS=1`. The 111 animation functions that the bench compares with the PC keep their verdicts.

## Gain

**Host**

| | before | packed |
| --- | --- | --- |
| Decoded clips, chapter 2, most | 14.2 MB | 7.7 MB |
| Decoded clips, chapter 1, most (film of the Office) | 17.4 MB | 8.4 MB |
| Heap that stays, chapter 2, fullest place (JKfight) | 222.8 MB | 216.5 MB |
| Heap that stays, chapter 1, fullest place (Avenue) | 206.8 MB | 204.2 MB |
| Largest heap of a moment, chapter 2 (ChaseJK) | 226.2 MB | 219.9 MB |
| Largest heap of a moment, chapter 1 (Avenue) | 229.0 to 229.2 MB | 224.8 to 227.6 MB |
| Most decode time in one tick, chapter 2 | 5.1 ms | 2.8 ms |

The heap rows have two passes each, with the sounds loaded and without the table of ticks, which is itself in the heap.

**Vita**

Not measured.

## Limits and reuse

A pose now decodes two turns for each bone and clip. That costs 0.05 s in 4,158 frames on the host, 12 µs a frame, 2 %. The console is not measured. Compare `whole_keys.flag` there on the Office fight.

A limit on the decoded clips that drops the one not used for longest was written and measured (branch `me/clip-limit`). Before this change a limit of 4 MB took 3 MB off the heap of chapter 2. After it, limits of 2, 3, 4 and 6 MB do not lower the largest heap: clips in use cannot go, and a clip that may return needs its packed bytes kept.

`MeParkourInput` keeps the root of 19 parkour clips by the address of the clip and never drops one. A scan of all packages of the campaign finds the clips of her two bodies in `TdGame.u` and `AS_C1P_*`, `AS_F3P_*` only, and no level holds one. They stay for the whole game, so this list needs no pruning. `AS_BF_SP07_PursuitFemale` and `AS_AI_PursuitCop_OneHanded` hold one clip each with such a name, for other bodies. The lookup goes by her own clip and never asks for them.
