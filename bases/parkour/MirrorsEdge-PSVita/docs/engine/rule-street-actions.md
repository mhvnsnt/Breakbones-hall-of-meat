---
title: Street officers receive their action impulses and crowd spawners update live agents
kind: rule
scope: game
status: host-proven
commits: [d521bc22]
files: [src/core/kismet.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The continuous Flight route reached Plaza with six missing action reports after Avenue. Three
patrol commands and an assault squad command lost their input. Two changes to the street
crowds left live agents with the previous damping.

## Cause
AIImmobile and TdAIStasis were absent from the Mirror's Edge receiver list. Their pawn handlers
read the input impulse during activation. TdSetCrowdVelDamping has native activation code that
walks from a target agent to its spawner, then back to the current members of that crowd.

## Change
Use the existing SequenceAction dispatch for both officer commands. For damping, walk the
linked Target variables in order. Skip non-agents and missing spawners. Write MaxVelDamping
and MinVelDamping, then sample a new VelDamping for each non-null member of SpawnedList in
list order. Repeated links repeat the operation.

## Why it is safe
Only these three classes change behavior. Pawn and controller changes run in their existing
scripts. There are no new stores of object references. The crowd operation leaves membership
alone and shares the runtime's MSVC random stream.

## Proof
The following frames come from the 30 Hz host leg starting at Avenue. Exports are one-based
in Escape_St1_Spt for the officers and Escape_St1_LW for the crowd. All six received input 0.

| Frame | Action and export | Target and retail result |
|---:|---|---|
| 581 | TdSetCrowdVelDamping_1 #4674 | Spawner #4612 gets 0.000060 to 0.000064 |
| 1034 | TdAIStasis_2 #14285 | Three assault officers enter forced stasis |
| 1065 | TdSetCrowdVelDamping_0 #4673 | Spawners #4613 and #4614 get 0.00060 to 0.00064 |
| 1263 | AIImmobile_0 #13905 | Patrol controller via variable #15105 becomes immobile |
| 1403 | AIImmobile_3 #13907 | Same command via #15130 |
| 1403 | AIImmobile_1 #13906 | Same command via #14965 |

GOG 41238 AIImmobile uses SequenceAction activation (0x01d0e2c0 slot 0x15c to 0x00e12820).
The retail classes enable bCallHandler and derive the handler from the action name. Direct
invocation of the packaged TdBotPawn.OnAIImmobile with input 0 produced bIsImmobile=1 on
the controller and bImmobile=0 on the pawn. Input 1 cleared the controller flag. Direct
OnTdAIStasis set both bForceStasis and bStasis on each pawn, then cleared both on input 1.
The test exercises the linked Kismet inputs on the real factory pawns.

GOG 0x0125ad60 reads Target. At 0x0125ae02?0x0125ae81 it updates the spawner limits and
stores `lo + (hi - lo) * (rand() * (1.f / 32767.f))` on each member. The import at
0x01a8b7c8 is MSVCR80 rand. The single-precision scale at 0x01a99a18 is 0.00003051850945.
The test independently advances the 32-bit recurrence and checks every output float and the
final stream state. On eff0e748 both street tests failed with 29 failed checks. Both pass
after the change, with no event errors or missing natives.

The Avenue leg reached Plaza with no errors at frame 3187. Enabling these actions also exposed
a [missing receiver result](rule-pc-none-virtual.md) on the continuous run. With both fixes,
the unchanged route from 48e28c75 reaches Plaza at frame 16692 and finishes at 16707 with
zero action errors, zero script errors and zero deaths.

## Limits and reuse
These are game-specific receivers. The reference values come from direct execution of the
PC scripts in the host VM and the native operation in the PC binary. A live PC traversal of
all six actions and console timing remain unverified.
