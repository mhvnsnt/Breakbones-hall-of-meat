# Flight streaming order observed on the PC

The guarded GOG 41238 recorder ran on the local PC with null rendering and
fixed 30 and 60 Hz steps. These are scripted placements and button presses,
with the retail checkpoint and Kismet logic. They are not walking times.
Neither the number of I/O wait ticks nor the frame numbers predict Vita time.
The default path keeps its existing ordering. B4 is opt-in.

[Recorder setup and definitions](../tools/pc_oracle/stream_order.md).
The private evidence is in MirrorsEdge-Data/pc-oracle/stream-game/results.
Each run has a tape, movement CSV and ordered log. The action names were
mapped to export IDs using the instance suffixes in Escape_p's export table.
The three virtual methods, shared counter and class entries come from the
Flight blueprint in pt4-astra/campaign-w3-flight-blueprint.md, section 3 and
appendix A. One correction to its text matters here. At 0x00e0f1c5 the
second impulse is read at data + 0x2c. Live reflection places the first
impulse at +0x0c, making the stride 0x20. The recorder also checks the
post-activation unload bit independently.

## Timelines

W is the ordinal of distinct observed WorldInfo.TimeSeconds values in one
recording, starting when a pawn exists. The trace also records engine tick,
time in seconds and event ordinal. Each action below has one Update per W
including activation and completion. The last visit returns true, followed
by Deactivated with the Finished impulse set on that same W. Count visits
inclusively. A question mark means the recording ended with the action
still pending. U uses input 1 and L uses input 0. For every completed U
the counter first becomes 5 at W = finish minus 5, then counts 4,3,2,1,0.
No L decremented it. All other visit counts depend on readiness.

| Tape | Action | 30 Hz activation to Finished (visits) | 60 Hz activation to Finished (visits) |
|---|---|---|---|
| intro | U1442 | 251-324 (74) | 500-573 (74) |
| | L1443 | 324-1039 (716) | 573-1139 (567) |
| film | U1449 | 4194-4201 (8) | 8381-8388 (8) |
| | L1448 | 4201-4221 (21) | 8388-8405 (18) |
| officeExit | U1440 | 92-154 (63) | 182-244 (63) |
| | L1441 | 154-566 (413) | 244-603 (360) |
| early | U1451 | 332-361 (30) | 662-691 (30) |
| | L1452 | 391-509 (119) | 752-? (1210, then 2766 on repeat) |
| | U1450 | 392-426 (35) | 783-? (1179, then 2735 on repeat) |
| | L1444 | 509-523 (15) | Did not start |
| late | U1450 | 392-399 (8) | 783-790 (8) |
| | U1451 | 422-451 (30) | 842-871 (30) |
| | L1452 | 481-603 (123) | 932-1043 (112) |
| | L1444 | 603-618 (16) | 1043-1057 (15) |
| avenue | U1446 | 403-542 (140) | 801-940 (140) |
| | L1445 | 542-1237 (696) | 940-1564 (625) |
| | L1447 | 1237-1371 (135) | 1564-1692 (129) |
| plaza | U1439 | 122-206 (85) | 242-326 (85) |
| | L1438 | 206-? (384) | 326-714 (389) |

For a load, the following columns give the first sampled PreBeginPlay and
PostBeginPlay, the first observed SeqEvent_LevelLoaded activation and the
first through last observed bIsVisible changes for the new members. Times
are W. A dash means no sample. Different observations in a row can belong
to different packages. Only eight actor classes were sampled. The signal
is the first dispatched callback of each type per package, not completion
of all actor startup. Visibility is sampled at callback and tick boundaries.

| Load | 30 Hz pre/post | LevelLoaded | Visible | 60 Hz pre/post | LevelLoaded | Visible |
|---|---|---|---|---|---|---|
| 1443 | 350/350 | 571 | 350-1038 | 597/597 | 760 | 597-1138 |
| 1448 | 4220/4220 | - | 4220 | 8404/8404 | - | 8404 |
| 1441 | 316/316 | 327 | 327-565 | 393/393 | 404 | 404-602 |
| 1452 early | 420/420 | - | 431-508 | 781/781, 779/779 on repeat | - | - |
| 1444 early | - | - | 522 | - | - | - |
| 1452 late | 515/515 | - | 526-602 | 959/959 | - | 970-1042 |
| 1444 late | - | - | 617 | - | - | 1056 |
| 1445 | 827/827 | 838 | 838-1236 | 1223/1223 | 1234 | 1234-1563 |
| 1447 | 1309/1309 | - | 1309-1370 | 1620/1620 | - | 1631-1691 |
| 1438 | 442/442 | 453 | 453-587 partial | 466/466 | 477 | 477-713 |

## Which ordering differs

| Boundary | PC observation | Current game thread |
|---|---|---|
| Drop | Each descriptor can hide and clear LoadedLevel on different ticks. For Office at 30 Hz, Intro-Off_Spt hid at W92 and cleared at W93, Office hid at W103 and cleared at W104, and the final member cleared at W148. | The entire drop is one update. In the adapter at f4418, Office membership and GC complete together. |
| Completion | The last clear precedes the counter becoming 5. For Office, W149 arms and W154 finishes. The next load starts on W154. | Kismet::run_native_update checks requested state without a shared countdown. U1440 at f4417 leads to L1441 at f4419. The film drop similarly goes from f4197 to f4199. |
| Visibility | The PC starts one package while later siblings have yet to start. At 30 Hz, R1 pre/post were at W316, then LevelLoaded and first visibility at W327 in that event order. R1_Art pre/post, LevelLoaded and visibility all occurred at W391, in order. | Streaming::commit_arrivals adopts all tickets, finishes the batch, registers Kismet for all tickets, then publishes visibility flags and notifications. The entire R1 arrival is f4420. |
| Load Finished | In all fresh completed loads the last visible sample was one W before Finished. Successors without delay could start on the Finished tick. | In the early replay #1452 at f363 becomes visible at f364 and #1444 starts at f365. That one-step tail agrees. The preceding multi-tick load is absent. |
| Early #1450 | At 30 Hz, #1452 was still pending when #1450 activated. At W420 the incoming Slc started up as Off-R1_Spt cleared. At W421 the unload armed. At W422-426 #1452 visited first and left the count intact, then #1450 decremented it. | #1452 and music are visible at f364 and f366, before #1450 at f391. This replay never exercises that overlap. |
| Late #1450 | The drop finished before the soft landing. #1451 Finished to #1452 activation took 30 or 61 world ticks. | The delayed control has #1450 at f391 and #1451 at f421. #1452 activates at f453. The dependency agrees, but the drop lacks the countdown. |
| Simultaneous unload actions | These tapes show an unload overlapping a load. They do not prove how two concurrent unloads consume the shared counter. | No shared counter. Do not extrapolate two-unload behaviour from the load overlap. |

The exception in these recordings is early 60 Hz. In the first run,
the Slc had a LoadedLevel and actor callbacks by W781. U1450 activated
at W783. Neither action completed by W1961 and the counter stayed zero.
On repeat the callbacks occurred at W779. Both actions were still pending
at W3517 when the pawn was replaced. This establishes prolonged lack of
progress for these two tapes. It does not establish a permanent deadlock,
its cause or what would happen on a different route.

## Ten-tick wait and collection

The 22 December UE3 Vita research report, questions 1 and 2, adds the
GOG 41238 control flow to the recorded evidence. The walk at 0xb8bb10
skips ten updates after each removal or addition step (counter 0x1ffbd54).
The collection is separate. A removal requests one at 0xb8c28d. The
request can wait for package loading at 0xb54d80. The unload action
requests collection and arms the five-visit counter at 0xe08b0f and
0xe08b1b. This locates the clear at the start of collection. It does
not locate a script Destroyed callback.

Run tools/pc_oracle/stream_report.py --cadence on all 17 logs. This checks
state changes and counter updates independently of the input stride in
the first officeExit recording. Of 102 clears, 101 followed hide by one
tick. Only the early 30 Hz crossing waited longer (28 ticks). All 88
arrival intervals were multiples of 11. The 59 sampled actor starts led
visibility by zero or eleven ticks. The activation and Finished columns
above still use the stricter impulse parser and exclude the bad tape.

The lift's seven hides consume visits 1, 12, 23, 34, 45, 56, 67.
The final clear is visit 68. Visit 69 arms the counter. Visit 74
finishes it, while the independent streaming wait still runs. This
requires neither recorded frame positions nor a level count in the
scheduler. A forced flush ignores the wait.

## Destruction and the GC boundary

**Preserve the script-visible lifetime boundary.** Clearing LoadedLevel,
running destruction callbacks and reclaiming backing storage are different
events. The PC trace establishes the first and records subsequent sequence
activity. It does not instrument the retail Destroyed callback, native
destructors or allocator. Those remain unmeasured. The control flow above locates collection independently.

At 30 Hz on the early crossing, Update of #1452 and #1450 ran at W420
with the counter still zero. The first startup probe for Escape_R1-R2_Slc
then observed Escape_Off-R1_Spt with LoadedLevel already clear. The
incoming actor received PreBeginPlay and PostBeginPlay on that tick.
#1450 armed at W421 and finished at W426, after five further visits.
Waiting until Finished to perform a script-visible removal would put the
old level on the wrong side of incoming actor startup. On the Office exit,
#1441 activated at the very W154 that #1440 finished. A future collector
cannot count on an idle tick between the two actions.

For a same-order optimization in this runtime, World::remove_level walks
an actor snapshot. It can dispatch Detach and BaseChange, then Destroyed,
the Kismet notification and LostChild, before setting bDeleteMe, clearing
timers and detaching components. Those calls can create new level-owned
objects or change references. Recompute the final candidate set after
callbacks. Preserve VM listeners while storage and property layouts are
valid, and preserve the current package and actor order. References and
path bindings must have their current post-collection meaning before the
next script observer or ID reuse. Only unreachable storage can be treated
as an independent physical reclamation problem. None of the observed PC
countdown ticks authorizes moving a callback, recycling a slot early or
keeping an otherwise dead reference accessible to script.

## Inputs and exclusions

The checkpoint URL used the story game and disabled checkpoint saving.
For reproducibility, the table gives 30 Hz counts. Double them at 60 Hz.
The ready interval starts when the recorder finds a player. All coordinates
are the existing recorder's put operation. The two lift tapes wait three
ticks after placement, press use for three ticks and release it.

| Tape | LoadCheckpoint | Input after initial wait |
|---|---|---|
| intro | after_intro_flight | 180 ticks, (6052,5628,10701), yaw -16384, button |
| film | Office | 255 ticks, (5888,5696,12416), let the sequence finish |
| officeExit | Office_AfterCS | 90 ticks, (3488,896,13120) |
| early / late | After_Office | 30 ticks, (979,1534,12754), wait 300 / 390, (10560,28288,3264) |
| avenue | Chase_SoftLanding | 150 ticks, (8516,48512,3328), yaw 0, button |
| plaza | Avenue | 120 ticks, (8448,63232,624) |

The Avenue tape includes an initial checkpoint request for already visible
levels and music. Only the subsequent lift exchange is tabulated. The first
30 Hz officeExit tape used the incorrect pin stride and was too short. Its
replacement officeExitb supplied the complete row. Pawn replacement stopped
officeExitb, early and late at 30 Hz after the target actions completed.
The first 30 Hz plaza tape ended on pawn replacement with two of seven loads
observed visible. The second moved back into the corridor after five ticks.
It logged an access violation and exited with code 1 before the first action
finished. No third attempt was made. The launcher refused concurrent games
while another recorder was active. Those refusals never started a game.

The report parser accepted the complete logs. Corrupting an input impulse,
the request bit, a Finished bit or an event ordinal independently caused
a failure. These checks complement the action and world state digests of
the [unchanged host replays](ME_FLIGHT_GAME_THREAD.md).
