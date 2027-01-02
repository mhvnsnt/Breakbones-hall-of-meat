---
title: The machine gunner goes to a post to hold and suppress
kind: rule
scope: game
status: host-proven
commits: [4df8f55a]
files: [src/core/me_ai.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The policeman with the machine gun (`TdAI_Support`, chapters 5, 7, 8 and 9) has posts placed for him, `TdSuppressionSpot`: 39 in chapters 4 to 9.
He never went to one. The missing function also broke the start of the gunner: the lane that played chapter 5 on the host saw 4 of them fail in
`Initialize`, and their spawner made nobody.

## Cause
His script asks `TdAIController.FindSuppressionSpot`, a native function that ours did not have, and got nothing back.

## Change
The function follows 0x011ec350. The network is the one of the path node where he stands, cut by his `PathNetworkMask`. Of the posts on that
network, not occupied and inside his `PathLimits`, it gives the nearest in a straight line. Without a node or a post it gives nothing.

## Why it is safe
Only the state of the support gunner calls it, and chapters 0 to 3 place no post. The function changes nothing in the world, except that a gunner without a
node looks for one first, as on the PC.

## Proof
The unit case `me_sp01_support_gunner_finds_his_post` puts three posts beside a policeman of chapter 1: 900 and 300 units away on his network, 50 units away on
another one. He gets the one at 300, then the one at 900 when the first is taken, then none, and the first again when it is free.
Without the function the case is red, 10 checks, with the error of a missing native.
Chapter 5 was not played again with it by this lane.

## Limits and reuse
The walk to the post and the fire from it are those of his script, not looked at in a level yet.
The script reaches 0x011ec350 through a small function that reads its arguments. That this one is at 0x011adbc0 is a GUESS: it was not decompiled.
