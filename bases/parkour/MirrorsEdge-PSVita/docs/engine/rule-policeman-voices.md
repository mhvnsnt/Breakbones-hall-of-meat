---
title: The policemen speak when the queue of the PC lets them
kind: rule
scope: game
status: host-proven
commits: [901ef522, fea9ff36, 622a52fc, 0b22ff34]
files: [src/core/me_voice.cpp, src/core/me_voice.h, src/core/me_sp01.cpp, src/core/me_native_gaps.cpp, src/core/world.cpp, src/core/world.h, tests/unit/test_me_voice.cpp, tests/unit/me_voice_pc.inl, tests/unit/test_me_sp01_vita.cpp, tools/me_auto_player.cpp]
games: [Mirror's Edge]
---
## Problem
No policeman ever spoke, and the pursuit helicopter gave no order over its radio.

## Cause
The scripts only put a line in a queue (`TdAIVoiceOverManager.TriggerVO`). The native tick of the manager takes it out and
calls `Speak`. That tick (0x012491C0) was missing.

## Change
`me_tick_voice` does the steps of the PC function in its order, once per tick, where the manager stands in the actor loop:
- The first postponed radio line that is due plays at its source, one per tick. A policeman who has a controller stays
  silent there (0x01249207): the player hears the click of his radio alone. The helicopter is always heard.
- The priority of each line returns to its maximum in `PrioRecoveryTime` seconds. A line that waited too long, or whose
  speaker lost his controller, leaves the queue.
- After the last line has ended, the highest priority wins, if this line was not said too recently. It leaves the queue
  without a sound when too few other policemen stand near the speaker (0x012466E0, on the ground plan, floors count as
  one). It waits when the noise of the last 30 seconds is above its priority (0x01248F70).

## Why it is safe
- The tick draws no random number. The scripts draw two for each radio line, and one per line when the level loads.
- 4,415 to 4,557 actors, three routes of Flight of 1,687 to 1,800 ticks (Office, two deaths, skip of a cutscene): with the
  voices and without them, the hash of every actor is the same at each tick, except the one of the manager.
- The other voices of the same routes keep their tick, cue and energy.

## Proof
- `me_voice_manager_does_what_the_pc_function_does`: 400 queues, with the answers that the code of 0x012491C0 gave in an
  emulator. 101 speak, 0 differ.
- `me_flight_voice_queue_reaches_mixer`: two lines asked in the same tick of Flight. One is heard, the other expires.
- `tools/device_check.py`, `voice`: 4 lines in the Office with two deaths and 3 after the skip. With the fault
  `silent_voices` both are red (`voice-silent`).
- Same routes as the PC recordings, PC at 60 Hz and ours at 30. Seconds, with the number of the line (0 is "I advance"):

| Checkpoint | PC | Ours, four seeds |
|---|---|---|
| Chase_SolarPanels | 1.9 (31), 19.8 (0), 23.8 (6), then the player dies | 2.4 (31), 19.9 to 20.0 (0), 23.4 (6) |
| Office_AfterCS | 15.2 (3), 19.4 (0), 34.4 (0), 46.8 (7), 49.7 (0) | 14.9 (3), 32.7 to 33.7 (0), 48.7 (0) |
| 01bPlaza_Tunnels | 1.3 (7), 32.4 (6), 34.0 (15), 36.6 (0), then the player dies | 1.6 (7), 32.4 to 33.0 (6), 37.1 to 37.8 (7) |

- Cost on the host, not on the console: 4.0 us per tick on average, 165 us in the tick of a line, 0.2 % of the
  instructions of the route.

## Limits and reuse
- Four lines of the PC are not in ours: 0 and 7 in the Office, 15 and 0 at the Plaza. The queue is not the cause for the
  first: nobody asks for it. `ReportAdvancing` speaks only when the policeman sets off towards the player, and ours sets off
  to the side at that moment. The PC recordings hold no place of a policeman, so the choice of his way is not compared yet.
- The take of each line is drawn once, when the level loads, on the PC too: `GetVariation` moves a copy of the counter. The
  console draws other takes at each start of the program, [as the PC](rule-random-numbers-of-a-start.md).
- The lines ask for a face animation named `voicedummy`. The animation set of this policeman has none.
- `ME_ROUTE_VOICES=1` prints the lines of a run, `ME_ROUTE_BOOT_SEED` changes the takes (docs/FLIGHT_PLAYER.md).
