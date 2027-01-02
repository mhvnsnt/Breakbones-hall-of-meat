---
title: The actions of a leaving level end the policemen they made and the scenes they play
kind: rule
scope: game
status: host-proven
commits: [b71129fe, 8230751b, 95e42e1a]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/streaming.cpp, src/core/matinee.cpp, src/core/matinee.h, tests/unit/test_matinee.cpp]
games: [Mirror's Edge]
---
## Problem
Policemen stayed alive when the level that had made them left. Those who stood in it fell for ever through the floor that
was gone, still simulated. Others stood idle in the next levels, and the helicopter of the Avenue hung in the air until the
Plaza. On the PC they are gone.

## Cause
A policeman and his controller are spawned without an owner, so they are in the persistent level. This is right: see
[the level of a new actor](rule-spawn-in-level-of-owner.md). The original has one more step for a level that leaves, and
it was missing here: each Kismet action of the level cleans up after itself.

A first version (b71129fe) did it in `Kismet::remove_level`, when the level is unloaded. That is one step late, and it
ran script in the middle of a removal that must not run any.

## Change
`Kismet::clean_up_level` runs before the first level of a plan is hidden, so before any of its actors leaves. It visits
the sequences of the level in order, with their children:

| Object | What ends |
|---|---|
| `SeqAct_TdActorFactory` | the pawn of each member of its `Team`, then the team |
| `SeqVar_AITeam` | the same, for the team that it holds |
| `SeqAct_TdHelicopterFactory` | all that is in `SpawnedChoppers` |
| `SeqAct_Interp` | the scene that it plays |

These are normal destructions: the script runs, and the controller, the weapon and the inventory go as after any other
`Destroy`. Between the hide and the unload the factories of the level make nothing. If the level is shown again, they
work again.

The team decides, not the place. A man who has walked into the next level goes too. A man who has been given to the
factory of the next level stays, because he is in its team. The dead are in no team and stay.

A man joins the team at the end of [his setup](rule-factory-bot-setup.md), eleven ticks after his spawn. When the level
leaves before, the factory destroys him too: `me_flight_level_takes_the_policeman_it_sets_up`. Without that he would stay
hidden in the game for ever. What the PC does with him was not read.

A scene ends as `USeqAct_Interp::CleanUp` (0x00e44e90) ends it: its sounds stop unless the track lets them go on, its fade,
its focus and its view of the camera go back, and a body that it animated hears `FinishAnimControl`. What it moved stays
where it is, no output fires, and nobody hears `InterpolationFinished`. The action also leaves the list of each actor that
waits for it (`LatentActions`). Between the hide and the unload it takes no input and does not move on. Before, such a
scene went on between the two, and could still fire its outputs.

## Why it is safe
It is the rule of the original, in its order: clean up, hide, unload. The pass runs script, so it comes before the first
object of the plan leaves; references to what it destroys are cleared by the same collection as for every dead actor.

## Proof
PC, read in the code. `RemoveFromWorld` 0x00b85110 takes each sequence of `Level.GameSequences` and calls its virtual
0x14c at 0x00b85183. `USequence` 0x00e08da0 calls the same virtual on each of its objects. The four classes with their
own version that matter here:
- `USeqAct_TdActorFactory` 0x01254e30 and `USeqVar_AITeam` 0x01254e70 call 0x0122c4b0, which destroys the pawn of the
  first member until the team is empty, then destroy the team.
- `USeqAct_TdHelicopterFactory` 0x01259170 destroys its `SpawnedChoppers`.
- `USeqAct_CrowdSpawner` 0x00fbbd10 was done before (`Kismet::remove_level`).

`ActorFactory.bSpawnInSameLevel` is the only thing that would put a policeman in the level of his action
(`UActorFactory::CreateActor` 0x00ee1a00). None of the 286 factories of policemen and helicopters in the 641 packages of
the game sets it.

PC, recorded. In the owner's play from the lift to the Plaza, `Escape_St1_Spt` stops being visible at tick 4893 and is
unloaded at 4894. Its seven policemen are in `WorldInfo.PawnList` for the last time at tick 4892.

Host: `me_sp01_kismet_ai_flight_level_takes_its_helicopter_and_bots` takes the Chase level away: its helicopter, two
gunners, the controllers and three teams go, the player stays. `me_flight_policemen_leave_with_the_team_of_their_level` makes policemen with the factories of the Avenue, sets
one of them far away and takes one out of his team. When the street leaves, the pawns, controllers, weapons and teams go
at that tick, and the man without a team stays. The test fails without the change.

`matinee_me_a_scene_ends_with_its_level`: a door is half way when the level of its scene is cleaned up. It stays there,
the output does not fire, and a new Play does nothing. The end of a scene was read in 0x00e44e90 and 0x00e3fb20.

## Gain
Measured on the host (Mac, arm64), the same route and seeds, before and after. The PC is the owner's recorded play. The
policemen are the mean number alive, the cost is the median of the game tick in million instructions.

| Checkpoint | PC | Before | After | Cost before | Cost after |
|---|---|---|---|---|---|
| After_Office, played from Start | 2.6 | 3.0 | 1.7 | 8.7 to 9.9 | 4.8 to 4.9 |
| Chase, after a start at After_Office | 2.2 | 9.4 | 3.7 | 16.3 | 5.2 |
| Chase_SoftLanding, same play | 2.8 | 9.6 | 2.6 | 16.6 | 4.7 |
| Chase_SolarPanels, same play | 4.4 | 11.4 | 4.4 | 21.4 | 8.1 |
| 01bPlaza_Tunnels | 4.0 | 14.4 to 14.5 | 4.4 to 4.5 | 21.4 to 22.1 | 11.5 to 15.3 |
| Plaza, first ticks | 4.8 | 15.0 | 5.0 | 22.5 to 24.2 | 10.4 to 14.9 |

In the Avenue two gunners in the air are gone (7.0 to 5.0 on average) and the mean cost does not change: levels are
loaded in the same frames. The cheapest tenth of the frames goes from 3.2 to 2.9. Not measured on the console.

## Limits and reuse
- The PC also destroys the actor that repeats a scene over the network. There is no network here.
- The original also forgets a policeman whose setup is not complete (`DeferPawn`): he is in no team yet, so he stays.
- In a new game, look for every class that fills the virtual 0x14c of `USequenceObject`, and see what it ends.
