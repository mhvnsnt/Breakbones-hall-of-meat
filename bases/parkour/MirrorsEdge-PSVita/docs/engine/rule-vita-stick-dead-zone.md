---
title: The Vita sticks use one round dead zone of 15 % instead of the PC's 30 % per axis
kind: rule
scope: game
status: host-proven
commits: [1073d5cd]
files: [src/core/me_world.cpp, src/core/player.cpp, tests/unit/test_me_controls_30fps.cpp]
games: [Mirror's Edge]
---
## Problem
The PC game ignores the first 30 % of each stick axis, one axis at a time (`DeadZone=0.3` of its gamepad bindings). The
sticks of the Vita travel much less than those of a pad: 30 % is a large part of that travel, and a small diagonal push
could give nothing at all or only one of its two axes.

## Cause
A choice of the original game for a full-size pad, not a fault.

## Change
On purpose, our rule differs from the PC. `me_stick` takes the two axes together: nothing below 15 % of the travel in any
direction, then the output grows from 0 to 1 over the rest. The same push gives the same speed along an axis and on a
diagonal, and nothing jumps at the edge of the dead zone. It serves both sticks, walking and looking.

A corner of the stick that walks, longer than 1, goes to the script as it is
([why](rule-stick-corner-reaches-the-script.md)).

The owner of the project decided on 24 December 2026 to keep this rule for the release.

## Why it is safe
Only the raw stick changes. All rules of movement and aim after it are those of the PC, and a full push gives the full speed
as on the PC.

## Proof
`test_me_controls_30fps.cpp` checks the dead zone, the diagonal and the full push.

## Limits and reuse
When a run is compared with a PC recording, give our player the stick **after** the PC's cut of 30 % per axis. The same pad
file gives another line otherwise; this once made policemen seem to aim better than on the PC
([the aim of the policemen](rule-policeman-aim.md)).

With this rule a stick 18 to 30 degrees off is no longer "forward" for the moves. `forward_hint.flag` repairs that alone
([register](rule-forward-hint-of-the-stick.md)).

Another game: read the dead zone of its bindings first, then decide whether the short sticks of the Vita need the same rule.
