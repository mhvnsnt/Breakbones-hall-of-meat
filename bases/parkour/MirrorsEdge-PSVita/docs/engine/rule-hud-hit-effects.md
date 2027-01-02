---
title: What a hit does to the screen, which effect it starts and its strength tick by tick
kind: rule
scope: game
status: host-proven
commits: [427e493d, 5325263f]
files: [src/core/me_hud_effects.cpp, src/core/me_fade.h, src/core/me_player.cpp, src/core/me_fade.cpp, src/core/me_parkour.cpp]
games: [Mirror's Edge]
---

## Problem
When she is hit, the PC game shows a material over the picture: blood, a taser, a fall, a blow, a flash grenade, a
loss of colour. The classes `TdHudEffect` and its children start such an effect and move its strength each tick. Ours
did nothing: `DisplayHit` only noted the time.

## Cause
The slots 0x114 (start) and 0x118 (tick) of these classes, `DisplayHit` (0x01264410) and the tick of the manager are
native code of the executable, without a script to run.

## Change
`me_hud_effects.cpp` holds one envelope (up, hold, down, on a cubic with zero tangents) and what each class adds to it:
the taser and the fall have a second envelope, the grenade a heavy one that is added to the first, the reaction time one
that starts from zero, the saturation one that goes down from its last value. `me_tick_hud` moves the effects in the
same places as the PC manager (0x01262030, 0x01264300, 0x01265490).

`me_start_hit` is `DisplayHit`: the kind of the hit chooses the effect, the blur, her wound, the jerk of the view, the
particles and the black of a deadly fall. The wait between two bullets or tasers is `SpazzElapse` again, counted down by
the manager as on the PC, and no longer a time of ours. The manager's flags and its missing pawn stop the same parts.

Our post process chain now holds the lens (`DOFAndBloomEffect`) and `HealthEffect`, `TaserEffect`, `MeleeEffect`,
`FallDamageEffect`, `FlashbangEffect` and `SaturationFilter` beside the death and the fade, so the scripts of the HUD
turn these effects on. rule-hit-pictures draws them. `me_hit_picture` gives their values of the frame in one table, `MeHitPicture`.

### What each value needs on the screen
Read in the materials of Startup_INT, in the order of the chain. "Scene" is a read of the picture under the effect.

| Value | What the PC draws | Reads | Chapters 0 and 1 |
| --- | --- | --- | --- |
| `blur`, `focus` | the depth blur of the lens: far blur up to .75 to 1, focus at the distance of the effect | scene, depth | with every hit |
| `health` | while she has less than 100: colours fade (up to .85), more contrast, a dark border that grows with the wound; from 40 down it is red and beats | scene | 0 and 1 |
| `taser` | the picture is torn by noise, a blue tint and a blue border on top | scene twice, 3 small textures | 1 (electric fence, SP01b) |
| `melee`, `melee_side` | green and blue taken away from a round part on the side of the blow, so it turns red | scene | 0 and 1 |
| `fall` | green and blue taken away from the bottom upwards, the picture at .3 | scene | 0 and 1 |
| `flash` | the whole picture brighter | scene | 1 (two grenades, see below) |
| `saturation` | a pale blue picture over the scene, only for the background of a menu | scene | menus |

A bullet and an explosion have no colour effect of their own: they show the blur, the health picture and, for a bullet or a
taser, a cloud of particles before the eye (0x01262550, not written). The scripts give the kind by the class of the
damage: bullets of any calibre 0, taser 1, electric shock 2, explosion 3, `Engine.DmgType_Fell` 4, melee and barge 5,
flash grenade 6 and 7. `TdDmgType_Fell`, the class of the volumes that kill, is none of these and starts nothing.
Which class occurs in which chapter was read from the imports of the cooked packages. That does not show the flash: its
damage class belongs to the grenade, `TdProj_FlashbangGrenade` in TdGame.u.

The grenades of chapter 1 (read, never played): `SeqAct_AIThrowGrenade` 5278 and 5279 of Escape_Off-R1_Spt, and two in
Escape_Off-R1_Slc2, throw a `TdProj_FlashbangGrenade`. Its blast asks for damage twice, which adds up: 50 inside 500
units, whatever the distance, and 10 that falls to 0 at 1500 units. A victim who does not see the blast in her view but has
it in line of sight gets .3 of both. The sum goes into `StunDamageLevel` (0 to 100, 10 a second go away) and her health
loses 1 each time. The effect is kind 6 with the strength `StunDamageLevel` / 100: about .6 near and seen, .18 near and
not seen, .03 at 1000 units. Each grenade starts from a trigger 1400 (5279) and 1160 (5278) units away from its target,
after a door has opened, so she is inside 1500 units if she goes on, and inside 500 only if she runs to it.

## Why it is safe
Nothing new is drawn and the camera does not change. Two things reach the player: the wait between two jerks of the view
is now the one of the PC, and a fall with 100 damage or more fades to black in .2 s through the script `FadeOutHelper`, as
on the PC. The second one was not played.

## Proof
Function bench against MirrorsEdge.exe, 4000 inputs for each function. Same bit for bit: 0x01262a60, 0x01262ab0,
0x01262f80, 0x01263020, 0x01263220, 0x012632e0, 0x012634b0, 0x01263530, 0x012648b0, 0x01262db0, 0x01263760, and the tick
of the manager 0x01265490 with the blur 0x01261e00, the wound 0x01261be0 and the list 0x01262030. `DisplayHit` 0x01264410
with 0x012624e0 and 0x01261330: same bit for bit but for the side of the hit (0x01262930), within 1e-5 of a turn, from
the arc of a cosine. The writes into the material (which parameter, which value, how many) are compared too.
Red before green: without the wait, or without the rule that a weaker blur never replaces a stronger one, the two
cases differ on 1643 and 636 of 2000 inputs. Not measured on the console.

## Limits and reuse
The particles (0x01262550, 0x01262260) have [their own entry](rule-hud-hit-sparks.md). Still missing: the reaction time while it runs (0x01262ca0), the long fall
(`UncontrolledFallingEffect`) and the saturation. Each drawn effect costs GPU time that has to be measured.
The envelope is generic: a game with the same fade, hold and fade rule can take it.
