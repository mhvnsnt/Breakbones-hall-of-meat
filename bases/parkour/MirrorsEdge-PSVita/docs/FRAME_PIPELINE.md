# Opt-in frame pipeline (DA)

`run.cfg pipeline 0|1` is strict; absent means 1 since att19. Invalid values retain the
current/default value. Console acceptance is outstanding. Pipeline 0 runs the
original synchronous end hook, skin cadence, command ordering and presentation.
The disabled executor calls functions directly and allocates no queue or thread.

Pipeline 1 runs the existing single game/VM thread alongside one render owner.
At end N the game thread first joins render N-1, prepares snapshot N and publishes
it with release/acquire synchronization. It immediately returns to tick N+1.
There is at most one outstanding render task: end N+1 applies backpressure before
preparing the next snapshot. Two snapshot slots alternate; none is overwritten
until its reader has finished. Shutdown and exceptions drain the reader before
skin assets or snapshots are destroyed. A failed worker operation is rethrown on
the game thread. Failure to create the thread/semaphores or skin ring is an error,
not an unnoticed serial fallback.

## Render inputs and world-read inventory

All these reads happen before publication, on the game thread:

- Camera: live PlayerCameraPOV, Alice hidden state and camera bAliceHidden, or the
  autopilot pawn/controller rotations, eye height, pitch limits, FOV/closest
  properties, collision boom trace and audio listener update.
- Alice: Location/Rotation/Velocity, AnimTree render/component bones, fallback
  idle/run choice, clip clock and pose. A separate immutable copy of just the
  tree's bones/vertices outlives the scenario; it contains no material Object
  pointers. Skin workers never call AnimTree, World, VM, or global registries.
- NPCs: actor binding stays on the game thread; streaming visibility, hidden
  flags, DrawScale, Location/Rotation, world time/clip phase and frustum culling
  produce copied jobs plus copied row indices/visible flags. Meshes, clips and
  bind poses are immutable after first-frame loading and outlive the drain.
- Scene: `capture_scene` resolves the renderer's binding descriptors against the
  world/streaming state into owned matrices/visible/resolved flags. The render
  task applies those values; it never calls `synchronize_scene` with a live World.
- Overlay: snapshot frame/camera/speed/pose/tick, render-owned skin/wait/submit
  counters and draw counts. Grade/audit/gamma/cull/presentation settings are fixed
  before rendering and have no live world inputs.

The render task sees the snapshot and immutable assets only. Mutable outfit,
palette and lane scratch belongs to render; the game end hook waits before
inspecting any render counters. Main-thread NPC binding changes only actor
pointers, which the render task never reads. The render owner initializes GXM,
uploads resources, records every context command, finishes and destroys GXM.
The existing notification observer only waits for notifications (no context
commands); the SDK display callback retains CS's presentation API work.

## GPU and display ownership

The original body/outfit/NPC vertex streams form slot 0. One additional mapped
USER_RW_UNCACHE allocation contains the second streams, all 16-byte aligned;
indices and textures are shared read-only. Each slot records its last submission
serial. `Finish` records the completed serial. Acquiring a busy slot first waits;
acquiring the other slot permits skinning while the GPU reads the prior slot.

For frame N, skin slot N%2, then Finish N-1, then submit N. That Finish also
protects the single UI, clear/upscale and scene/depth streams before reuse. When
N+2 reuses N's skin slot, Finish before submit N+1 has already retired N. The
explicit serial guard also protects repeated-slot use. Never infer vertex
ownership from a display-buffer index. CS's 2/3 display-buffer rotation, fragment
sync on the final physical scene, callback NEXTFRAME/WaitSetFrameBuf and shutdown
queue drain are unchanged. There is no per-frame display queue drain.

Both slots write fresh normals on every enabled frame. Alternating the old
normal parity with two slots would permanently starve one slot; copying stale
normal words from uncached memory was avoided. This is an explicit pipeline-1
cost/appearance difference; positions/UV, visibility and gameplay remain equal.
`skin_normals 0` still disables normal writes; `wait_before_skin` applies to the
serial ablation only, as pipeline ownership has its own serial guard.

The game may be one tick ahead of the submitted image: up to one frame of added
pipeline latency (33.3ms on the paced route), not a measured glass-to-glass
latency. Overlay `PIPE1 LAG1 SLOT0|1 F...` identifies this bound and the snapshot
frame. CS's display queue can add its existing presentation latency separately.

## Timing and reproducible host proof

Regular per-stage counters retain tick, skin, submit and wait. Pipeline windows
also report main-thread snapshot preparation, join backpressure and the measured
main cycle (tick+join+snapshot/handoff, excluding pacing). `CPU-work-max` is the
model max(snapshot tick, render work), **not** elapsed frame time or a hardware
GPU duration. Wall throughput includes startup/pacing; examine steady cycle
windows 301..900 and the final render drain. CPU core contention can reduce
three-lane skin efficiency when the game also runs on Vita's three user cores.

Build `-DAMR_PIPELINE_PROOF=ON` for `tests/pipeline/amr_pipeline_proof DATA 0|1
900 paced|fast`. It executes production game_app, scenario, poses, skin workers,
frame handoff and slot allocation with host clock/pad functions and a command
sink. The sink asserts the render owner and hashes submitted streams until
Finish to catch premature CPU writes. It emits gameplay bits and geometry,
camera/binding and full vertex hashes. It does not emulate GXM/GPU pixels or
newlib allocation/logging. Trace tests separately execute the production context
submission methods on a dedicated owner, exercise slot reuse/retirement, and
retain CS's direct/scaled display contracts.

`tools/pipeline_stress.py --exe EXE --data DATA --output PRIVATE_PROOF --baseline
MAIN_WORLD_LOG` runs 12 seeds plus the serial control, comparing 900 gameplay
rows against main and geometry/camera/bindings against serial; full vertex bytes
must also agree among all pipeline seeds. `AMR_PIPELINE_STRESS_SEED` inserts
0..1499us delays on every host skin lane/dispatch (no Vita delay code). Use
`AMR_PIPELINE_ENFORCE=1` with pipeline 1 to make ownership violations fatal.
Build the full host loop/core/skin with `-fsanitize=thread -g
-fno-omit-frame-pointer` and run the same proof with a stress seed. Newlib's
non-atomic allocation counters are restricted to the game owner under pipeline;
Vita log lines use a kernel mutex. Those platform hooks are compile/inspection
checks, not exercised by the host command sink.

The additional skin payload for staged London+bedroom assets is 590,976 bytes,
rounded to 593,920 user RAM bytes (4KiB allocation); extra CDRAM is zero. Runtime
also prints both snapshots' capacity estimate and the immutable skin mesh copy;
the new native render thread reserves a 256KiB stack plus kernel bookkeeping.
No additional texture, index, depth, or display allocation is made.

The brief's illustrative 12.3/5.4/1.1/1.7ms adds to 20.5ms, not its stated
17.8ms; att17's report actually says 17.90ms measured paced work. These are not a
matched timing vector. Their ideal pipeline bound is max(12.3,5.4+1.1,GPU), or
max(12.3,8.2)=12.3ms if the old wait is conservatively charged to render. This
excludes snapshot/dispatch cost, doubled normal work, contention and vblank;
60Hz vsync caps visible delivery. No Vita speedup is established by host timing.

## Proposed console arms (coordinator only; not executed here)

Use identical att17-compatible assets, checkpoint/chapter1_progress public input,
900 ticks at dt 1/30, autopilot paced, vsync1/display_buffers3, same grade/gamma/
scale, audit/profile/PMU/pad-record off. Run pipeline0 then pipeline1, repeat in
reverse order. Preserve overlay and every bit row, present rows and final GPU
notification drain. Require 900/900 identical gameplay rows and zero presentation
errors/drops. Compare min/median/p99 of tick/skin/submit/wait, pipeline snapshot/
join/cycle, whole serial frame, wall duration and present intervals over 301..900.
Check character/cull/door/camera images and camera turns. Repeat unpaced only if
throughput is needed: a paced30Hz run deliberately has idle time and cannot alone
demonstrate throughput gain. Acceptance and default enablement belong to a
future authorized console arm.

## att18 / DC integration assumption

Coordinator evidence after this branch started: att18 (`bc0c8cc`) regressed
paced frame median 17.9 -> 25.8ms with unchanged tick/skin/notification timings
across vsync/buffer arms. DC is investigating the final BeginScene display sync
and Finish interaction behind a presentation key. DA does not diagnose or fix
that regression and does not choose a BeginScene display-sync policy.

The skin-ring proof depends on context completion serials, never on display-sync
objects, buffer count, vblank or callback timing. Scanout safety remains the
presentation layer's responsibility: CS/DC must provide it with either policy.
`Finish` can still include a CS/DC presentation stall; pipelining does not remove
that dependency or establish that an 18ms budget is met. Merge DC's presentation
changes independently, preserving DA's completed-frame serial bookkeeping and
Finish-before-UI/scene-reuse invariant. Test pipeline0/1 with the **same** DC key,
asset set and scanout-safe mode. Treat the 12.3ms estimate as conditional CPU
modelling, never an explanation or prediction for att18. Hardware acceptance
must use the resolved presentation path; pipeline stays off until then.

## Console acceptance (after REVIEW-DA-FABLE.md)

This is **two skin slots plus `sceGxmFinish` before submit**, not the
three-slot fenced ring of ARCH-DECISION.md §3. Finish retires frame N-1
before skin N reuses its slot. The cost is that CPU submission cannot
overlap the previous frame's GPU work. A third slot buys nothing while
Finish stays. Moving to fences is a later change, with its own A/B.

The A/B is judged on the `game wall cycle` line (begin-to-begin minus the
pacing sleep, logged the same way in both modes) and on the present
intervals. It is not judged on `frame`: in pipeline 1, `frame` holds
max(tick, render).

Required arms, all on the same DC presentation key:
- **Paced pair, pipeline 0/1.** Bit rows must match. A paced L1 run sleeps
  ~15 ms per frame, so this pair cannot show a speedup by itself.
- **Unpaced pair, pipeline 0/1.** This pair is mandatory; it is the
  throughput comparison.
- **`skin_lanes` 2 vs 3 under pipeline 1.** The default under pipeline 1 is
  2: the render thread, two lanes and the game thread share three user
  cores at equal priority.
- **`skin_normals 0` pair**, so the skin column compares like with like.
  Pipeline 1 refreshes normals every frame; pipeline 0 alternates.

## att19 acceptance (2026-11-15, Vita, 9fa72b4)

Paced L1 route, vsync 1, 3 buffers, `present_sync gpu`, `present_log summary`:
| arm | wall cycle median / p99 | presents at ≥3 vblanks (of 600) | bit rows |
|---|---|---|---|
| pipeline 0 (gpusum) | 24.41 / 46.54 ms | 56 | 900 |
| pipeline 1, 2 lanes (pipe1g) | 17.98 / 39.13 ms | 28 | 900 |
| pipeline 1, 3 lanes (pipe1gl3) | 18.04 / 42.56 ms | 32 | 900 |
With `present_sync queue` every arm sits at 33.37 ms (drain waits for the flip).
Defaults from then on: `pipeline 1`, `present_sync gpu`, 2 skin lanes.
