---
title: A factory of policemen stays active until its men have died
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [cc1082ae]
files: [src/core/kismet.cpp, src/core/kismet.h]
games: [Mirror's Edge]
---
## Problem
In After_Office both squads came twice at the same places: 14 policemen, 7 on the PC. The first copy got no orders,
because the script variables pointed at the second. It stood idle for the rest of the zone, still simulated.

## Cause
The graph of this level can start each squad in two ways, and a play takes both: a delay and a trigger for the first, and
a flicker of the lights that plays once more for the second. The PC takes both ways too. There the second start does
nothing, because the action is still active. Ours ended with the last policeman, so the second start began a new action.

## Change
- `SeqAct_TdActorFactory` ends when `SpawnedCount` and `DeathCount` have both reached `SpawnCount`.
- An actor factory that is active is not activated again. A second Spawn is lost, it is not kept for later. Enable,
  Disable and Toggle still work, and Disable ends the action. Enable and Spawn in the same frame are one activation, and
  both count.
- At its end the action clears `bIsSpawning`, and the factory of policemen also `SpawnedCount` and `DeathCount`.

The factory of helicopters and the general one still end after the last spawn, as in the original.

## Why it is safe
It is the rule of the original. The script counts the deaths already (`SeqAct_TdActorFactory.OnDeath`, called by the
policeman). A policeman who is destroyed without dying is not counted, so his factory makes no other squad: the original
does the same.

## Proof
PC, read in the code:
- `ExecuteActiveOps` 0x00e11ae0 tests `bActive` at 0x00e11d1c and calls `Activated` only when it is not set.
- `USeqAct_TdActorFactory::UpdateOp` 0x0125b640 returns 0 at 0x0125b942 as long as `SpawnedCount` (offset 0x110) or
  `DeathCount` (0x118) is below `SpawnCount` (0x104). It reads the inputs Enable, Disable and Toggle at 0x0125b66f, and
  not Spawn. `DeActivated` 0x01254e10 clears the flag and the two counters.
- `USeqAct_ActorFactory::UpdateOp` 0x00e086b0 has no such test. The factory of helicopters uses this one.

PC, recorded: 7 policemen in After_Office, in the owner's play and in the replay of its route.

Host: `me_flight_a_wave_comes_once_while_its_policemen_live` starts the first squad of After_Office twice and finds 4
men. After three deaths it still cannot start, after four it can. The test fails without the change.

## Gain
Measured on the host (Mac, arm64), same route and seed, before and after:

| Place | Policemen made | Alive, mean | Median tick, million instructions |
|---|---|---|---|
| After_Office, started at its checkpoint | 14 to 7 (PC: 7) | 3.9 to 1.7 | 12.5 to 5.0 |
| Avenue | 16 to 14 | 5.0 to 4.7 | hidden by the loading of levels |

Not measured on the console.

Test changed: the policemen shoot her down while the test waits, and the restart takes them away. She now has `bGodMode`, set
before each tick because the level clears it. Nothing that the test asks of the factory changed.

## Limits and reuse
The test of `bActive` is for every latent action of the original. Here the other latent actions still keep a second
input for the end of the first run, except those that were compared with the PC one by one (`Kismet::activate_input`).
In a new game, look at `UpdateOp` of each factory: what it returns after the last spawn decides if a squad can come twice.
