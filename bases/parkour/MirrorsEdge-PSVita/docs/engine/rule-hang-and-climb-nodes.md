---
title: The nodes of a hang, a climb and a weapon in the hands, compared with the PC program
kind: rule
scope: game
status: host-proven
commits: [513cf97c, 49076e34, 38cc2691]
files: [src/core/animtree.cpp]
games: [Mirror's Edge]
---
## Problem
[The first group](rule-animation-nodes-against-the-pc.md) left the nodes that Faith uses on a ledge, a swing, a ladder and
a pipe, and the start of each node, without a comparison. Three of them were wrong.

## Cause
The random node was read as a node that keeps its first clip. The tree of a weapon was given the weapon as its owner,
because its mesh is a field of the weapon.

## Change
All of this changes the game, not played yet.

| What a player could see | PC | Ours before |
|---|---|---|
| The clip of a fast slide down a ladder or a pipe | drawn from the chances of the node, 60/20/20 and 80/20, and again at each end, 012122a0 and 01212210 | the same clip each time |
| A heavy weapon at the ready while she jogs or runs | the weapon plays its own `runfwdready` | always `weaponpose` |
| Hands on a sloped ledge | the angle from the long sum, the side from the short one, 01213ed0 | the last bits of the weights differed |

A weapon on a socket has the owner of the mesh that carries it, 00d24e40. So the nodes of `AT_C1P_Weapon_Default` find the
pawn, 012142c0, and follow its walking state, its weapon state and the type of its weapon. Ours asked the weapon for these
fields. It has none, so each answer was 0. `state_pawn` now gives the pawn.

The fists of Celeste read `Controller`, 0120e500, not `myController`.

## Why it is safe
The rules hold for any tree with these classes. A tree whose owner is a pawn takes the same path as before. A weapon tree looks
up the mesh that carries it once per node and tick. This cost has not been measured on the console.

## Proof
`python bench.py` with the cases of `cases_nodes.py`, 4,000 inputs each: `random_clip`, `random_clip_over`,
`random_start`, `slot_blend_out`, `ledge_walk`, `grab_transfer`, `swing`, `grab_slope`, `grabbing`, `custom_blend`,
`dir_bone_turned`, `fists`, `state_owner` and `clip_owner`. All are the same bit for bit.

## Limits and reuse
The clips were read from the packages of the game. Each of the seven heavy weapons has `runfwdready` and `weaponpose` in
its own set, 20 frames and one frame, and a track for each bone of its first person mesh. The largest distance of a bone
between the two:

| Weapon | Units |
|---|---|
| Remington 870 | 23.0 |
| Neostead | 13.5 |
| Barrett M95 | 13.0 |
| FN SCAR-L | 11.6 |
| G36C | 11.3 |
| MP5K | 10.9 |
| FN Minimi | 6.2, and its belt turns by 36 degrees |

The arms play their own `runfwdready` at the same time, so before the repair the weapon kept a pose made for standing
hands. How this looks has not been checked: no route has been played since.
