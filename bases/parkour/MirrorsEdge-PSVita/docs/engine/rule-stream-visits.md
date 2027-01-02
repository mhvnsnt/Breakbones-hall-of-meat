---
title: Advance streamed levels after sequence visits
kind: rule
scope: engine
status: proposed
commits: [541c3fc3, b8776e5d, 8fada8f0, 4f4414f9]
files: [src/core/streaming.cpp, src/core/streaming.h, src/core/world.cpp, src/core/kismet.cpp, src/core/async_package_loader.cpp, src/core/package.cpp]
games: [Mirror's Edge]
---
## Problem
A group of levels can disappear before the next sequence visit, making a successor run too early.

## Cause
The synchronous path applies all hide and drop pairs before the actor walk and polls membership without a completion counter.

## Change
Opt in with a nonzero work allowance. Replan in descriptor order after the world tick. Skip ten descriptor walks after a visit. Keep the next safe-point clear outside this wait, then arm a shared counter on the first ready unload visit. Dispatch a completed streaming action's own output before leaving the tick.

The existing worker can also prepare raw export bodies with its own name table. The owner consumes local name records incrementally, then rebinds the file and blob. A cancellation discards the whole unlinked package.

The game thread prepares the next requested package against a private linker. It predicts the final free-list slots before transcoding, validates the binding revision and slot order again on transfer, and discards the private graph on cancellation. Host replays without a display mark the display half ready. A device must bind the display owner's gate.

The game owns demand tickets through cancellation or release. The display can distinguish them from its speculative tickets with owns_display_ticket. Once the gate admits the complete package, transfer the tables together, capture component inputs in batches of at most fifty actors, install collision, run the two startup passes without a yield, then register sequence events and publish visibility. Integration resumes at eligible visits. Host tests use a deterministic read barrier on the tick after dispatch. The device polls without blocking.

## Why it is safe
A clear runs with the actor and sequence walks closed. Only unload visits consume the five counts. The zero setting keeps the previous order. Checkpoint setup and explicit drains remain synchronous.

## Proof
The [PC traces](../ME_FLIGHT_PC_ORDER.md) show one tick from hide to ordinary clear, eleven ticks between consecutive hides, then five visits from arming through completion. See streaming_departures_follow_descriptor_visits and the staged lift replay.

## Gain
Host evidence is for ordering. Vita timing is pending.

## Limits and reuse
Use only with profiles that share the observed cadence. A single clear retains the full existing collection call. The traces do not establish two simultaneous unload actions.
