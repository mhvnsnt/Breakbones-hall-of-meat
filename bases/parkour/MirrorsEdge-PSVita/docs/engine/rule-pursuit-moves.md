---
title: Start bot traversal from the selected reach spec
kind: rule
scope: engine-in-game-file
status: proposed
commits: []
files: [src/core/me_path.cpp, src/core/me_parkour.cpp, src/core/me_parkour.h, src/core/movement.cpp, src/core/movement.h, src/core/animtree.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
Pursuers walked off jump nodes or ran into walls. Two drops led to the
requested anchor and gave a misleading impression of successful jumps.

## Cause
The controller stored CurrentPath and continued steering. On PC,
execMoveToward calls AController::MoveToward at 0x00FA7F01. That helper
at 0x00FA37C0 invokes virtual slot 0x11C on the selected reach spec.
The host also cancelled precise flight on the first blocking contact
and discarded the horizontal pull-up motion of a flying bot.

## Change
Dispatch the selected spec once per movement request. Jump at 0x01243D00
selects a move using the node's span limits, drop and ForcedSpeed.
MustJump gates TdShortJump, TdMediumJump or TdLongJump. The controller
scripts call the pawn's corresponding Do function and SetMove for
slots 64 to 66. The landing trace at 0x011F7BC0 uses a disk of half
height 1 and a depth of 200. Flight at 0x00F011C3 tests wall inclination
and approach direction before calling the existing step-up routine.

Vault at 0x012442A0 sets up slot 9 and calls TdVaultOver. The two
alignment queries use the hand plant, wall plane and landing direction
at 0x011F91B0 and 0x011F3590. Wall run at 0x01244D80 traces toward the
wall and sets up the run and pull-up in slots 40 and 10. SetMove starts
the run. Its notify interval drives the pawn as in 0x0120BC00. Consume
the rig translation once during collision-free flying root motion.

## Why it is safe
The node and spec come from the live path. Ordinary routes keep the
walking controller. Only bot jump moves use the flying contact response.
The animation path requires the bot's active mesh, acceleration root
motion and disabled world collision.

## Proof
At 30 Hz the host tests me_campaign_pursuit_jumps and
me_campaign_pursuit_wallruns follow distinct pawn and spec pairs.
They require an active matching move before arrival, a landing or
pull-up, walking physics at the destination anchor and proximity in
both height and plan. A falling move disqualifies the crossing.
The host reached six jump destinations and two upper platforms over
480 frames per save. Both previously had zero starts.

## Limits and reuse
These are host regressions and executable evidence. No PC replay has
confirmed positions or timing. Neither route selected a vault. The
vault alignment test uses a synthetic wall with a retail pursuit pawn.
The checkpoint test opens the checkpoint zone directly, as the campaign
probe does. A restore from the initial zone can change which bots arrive.
