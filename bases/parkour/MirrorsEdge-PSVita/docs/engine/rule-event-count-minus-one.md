---
title: An event whose count is -1 never runs
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [fd4e7593]
files: [src/core/kismet.cpp]
games: [Mirror's Edge]
---
## Problem
Seven touch events of two maps have a MaxTriggerCount of -1. Fired through the common call for events they ran in ours; the
PC never runs them. A real touch already followed the rule, so nothing is known to change for a player.

## Cause
Ours took each count of zero or less as "no limit". The original program, at 0x00e06849, has no limit for 0 only: it
compares -1 like any other count, and the number of times it ran is never below it.

## Change
`Kismet::activate_event` looks at the limit whenever the count is not 0. Mirror's Edge only.

## Why it is safe
It is the comparison of the original program. The touch path had the same one before.

## Proof
`tools/kismet_bench/all.sh`, the real sequences of the 94 maps in the original program and in ours: the sequences of
Escape_R1_Spt differed before this change, on such an event, and are equal after it. The other 93 are equal with both.

## Limits and reuse
Another game keeps the old rule until its own program is read.
Cost: none.
