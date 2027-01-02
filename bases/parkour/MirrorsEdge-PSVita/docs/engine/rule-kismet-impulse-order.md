---
title: How a Kismet impulse travels, and when delays and nested sequences fire
kind: rule
scope: engine
status: host-proven
commits: [467cf5ce, 0c85f4b3, 22260fed]
files: [src/core/kismet.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
A prefab sequence fired "NPC Spawned", "NPC Dead" and "tutorial done" at the same moment, and saves did nothing.

## Cause
Simple readings of the graph are wrong in four places: nested sequences, delays, input flags, and sleeping sequences.

## Change
Rules used by `src/core/kismet.cpp`:
- An output does not call its targets at once. It sets `bHasImpulse`; the update of the sequence passes it on.
- `InputLinks[i].bHasImpulse` is set before the script `Activated` runs and cleared after: scripts test it to know
  which input was used.
- Starting a nested sequence fires only its `SeqEvent_SequenceActivated`. Its own outputs fire when a
  `SeqAct_FinishSequence` inside is reached, and the nested sequence goes on running.
- The delay of a link is output delay + input delay, added as 32-bit floats. If it is above zero the target is queued.
  The same target and input again replace the timer. The disabled flag is tested at the end of the delay, not before.
- An impulse set in a sequence that is not active waits until the sequence is active.
- `Finished` of `SeqAct_PlaySound` fires after the length of the sound, not at once.

## Why it is safe
The order of objects inside a sequence is the authored order, and one pass can start a chain of several actions.

## Proof
Recompiled Xbox code of Alice: sub_824D61B8 (output), sub_826C2390 (event), 0x826BEBC8 and 0x826C0F78 (delays). Unit
tests: `kismet_link_delays_wait_for_both_connectors_and_cancel_on_unload`,
`w1_nested_sequence_output_fires_through_finish_sequence`,
`kismet_parked_output_survives_inactive_ticks_and_vm_pin_write`.

## Limits and reuse
Engine rules, for every UE3 game. The order, inside one frame, between timers that end and new impulses is not proven.
Detail: [KISMET.md](../KISMET.md), [KNOWN_DIVERGENCES.md](../KNOWN_DIVERGENCES.md).
