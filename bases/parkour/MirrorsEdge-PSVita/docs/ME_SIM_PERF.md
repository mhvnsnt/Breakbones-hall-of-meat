# ME_SIM_PERF — SP00 live simulation cost

Branch `t3/optimize-sp00-simulation-cost`. Deterministic host replay of the
first 600 ticks of the SP00 live session (movement, jump, slide, Kismet and
the UnrealScript VM) in a Release `-O2` host build, used to profile and cut
the per-tick cost of the four phases that dominate the Vita frame:
`RootCollision`, `RootAnimTree`, `RootScript`, `RootKismet`.

## Harness

`tests/unit/test_me_sim_perf.cpp` is opt-in because the cooked packages are
private:

```
ME_SIM_PERF_REPLAY=1 ME_DATA_ROOT=<data root> ./amr_unit_tests me_sim_perf
```

It boots `me-course7-pack` + `me-course7-alc` (overridable with
`ME_SIM_PERF_PACK` / `ME_SIM_PERF_ALC`), scripts a jump and a slide, measures
600 ticks after warmup and prints per-phase millisecond means plus FNV hashes
of the pawn state, camera trace, challenge state and VM step counters. The
replay is bit-deterministic: identical hashes across runs and machines.

Golden hashes (baseline and optimized builds must match exactly):

```
ME_SIM_PERF_HASH rows=600 pawn=4aadc184450e1abb camera=f7fe8f21d8921ade challenge=f21d14b1b2135091 vm=c73ae696d02f74fe
ME_SIM_PERF_STATE pos=3644.59546,-7903.98047,5915.75244 vel=0,0,0 move=1 phys=1 track=3 states=10806 jump=1 slide=1 errors=0 missing=0
```

## What was optimized

### 1. Collision: motion-candidate validation keyed on collision writes (`actor_collision.cpp`, `vm.cpp`, `world.cpp`)

`TouchBroadphase::motion_candidates()` validated its cached snapshot by
re-reading every collision-relevant guard word of every actor — 5375 guard
reads per validation, ~4000 validations per 600 ticks, i.e. roughly a third
of the entire collision phase spent proving that nothing had changed.

Collision-relevant state only mutates through a handful of paths, and all of
them now funnel into `actor_collision_note_write()`:

* `Vm` object/bool stores to `CollideActors` / `bCollideActors` /
  `CollisionComponent` (`EX_Let`, `EX_LetBool`),
* `World::set_bool` / `World::set_object` writes of the same properties,
* the existing structural invalidations (spawn/destroy/move) were already
  covered by the broadphase epochs.

Validation now compares one epoch counter. Probe before/after over the same
replay:

```
before: validations=3959 rebuilds=5  guard_scans/val=5375.4 validate_us=27921.95 (total)
after:  validations=3922 rebuilds=42 guard_scans/val=0.0    validate_us=0.00
```

(The 42 rebuilds are genuine content changes; the guard scan is gone.)

### 2. AnimTree: cached property resolution in the sequence tick (`animtree.cpp`, `animtree.h`)

`advance_sequences` iterated ~86 sequence nodes per skeletal component per
tick (only ~2.5 of them active) and re-resolved `bPlaying`, `bLooping`,
`Rate` and `CurrentTime` through the name table and the class property list
for every node — three components per frame. Class layouts never change once
linked, so the four `Property` pointers are now resolved once per node and
cached in `AnimSequenceState`; the values themselves are still re-read from
the object every tick, preserving the exact sync semantics with script-side
writes.

AnimTree section timings (microseconds per tree tick, instrumented build):

```
section         before   after
owner_state      0.34     0.26
selectors        4.38     3.71
visit_weights    4.23     3.75
advance_seq     12.16     7.95   (-35%)
build_pose      34.79    32.84   (FP kernel, unchanged by design)
root_motion      0.45     0.49
```

`build_pose` is dominated by the floating-point pose kernel itself (~2.6
active leaves x 94 bones x ~79 sampled tracks per tree tick). Because the
verification requires bit-identical bone transforms, that arithmetic must be
evaluated in the same order with the same rounding; it was deliberately left
untouched. The distribution counters (`ME_ANIM_PROBE=1`):

```
seq_nodes=86.0 active=2.5 ensures=1.5 notifies=1.5 eval=45.9 leaves=2.6 bones/leaf=94.3 tracks/leaf=79.0
```

## Measured host impact

Host timings are noisy; figures are medians of repeated 600-tick runs of the
same binary interleaved with the frozen baseline binary
(`wt-sim60-build/baseline/amr_unit_tests_baseline`). Milliseconds per tick:

```
phase        baseline   optimized   delta
tick total    ~0.44       ~0.37      ~-16%
collision     ~0.13       ~0.10      ~-21%
anim          ~0.12       ~0.11      ~-12%
script        ~0.13       ~0.11      ~-20% (includes nested collision)
kismet        ~0.035      ~0.032     (untouched)
```

Host timings understate the Vita benefit: the eliminated work is memory-
latency-bound pointer chasing and redundant property scans, which cost
several times more on the Cortex-A9 than on the host. The collision guard
scan alone was ~35% of the collision phase by direct measurement.

Golden hashes after both optimizations: unchanged (see above), and the
state line shows identical position, movement/physics state, 10806 movement
state transitions, jump=1 slide=1, zero event errors, zero missing natives.

## What was tried and rejected

* **Kismet impulse-scan elision** (`kismet.cpp` is outside the owned scope):
  gating the per-tick output-impulse scan on write/activation counters
  diverged the replay (`SP00 intro did not reach the jump prompt`) because
  impulses can be parked on inactive sequences and become visible through
  activation paths the counters did not cover. Reverted; the scan is
  behaviorally subtle and the phase is the smallest of the four (1.56 ms of
  18.6 ms on device). A correct version needs write coverage inside the
  VM property stores for sequence objects, i.e. cooperation with the
  Kismet owner.

## Verification

* Determinism: golden hashes identical before/after each optimization
  (exact match, no ULP drift).
* `amr_unit_tests`: 1158 cases, 0 failures (host, Release).
* `me_parkour_probe`: 19/19 SP00 parkour cases pass with 0 VM errors and 0
  missing natives (jump runjump slide crouch reaction turn vent vault fence
  wall gap grab vertical climb roll spring beam zip challenge).
* Vita cross-compile (`ME_VITA=ON`, VitaSDK, Release): see below.

## Reproducing

```
cmake --build <build> --target amr_unit_tests me_parkour_probe
ME_SIM_PERF_REPLAY=1 ME_DATA_ROOT=$D ./amr_unit_tests me_sim_perf
for c in jump runjump slide crouch reaction turn vent vault fence wall gap \
         grab vertical climb roll spring beam zip challenge; do
  ./me_parkour_probe $D/me-course7-pack $D/me-course7-alc $c
done
```

## Pass 2: AnimTree flat tables and VM operator inlining

Branch `t3/animtree-vm-collision-optimization` from `84ec5ef`. Same harness,
same golden hashes; all figures bit-exact on the replay above.

### 3. AnimTree: dense node tables (`animtree.cpp`)

`AnimTreeRuntime::Impl` kept ~20 `std::map<Object*, ...>` / `std::set<Object*>`
containers (`kinds`, `children`, `blends`, `seq_states`, `tick_weights`,
`mask_inputs`, `per_bone` ...) that pointer-chased through a red-black tree on
every weight visit, sequence tick and pose build. Every node now gets a dense
index at tree bind time and all hot per-node state lives in flat vectors
indexed by it (`node_indices` keeps a compact `Object* -> int` lookup only for
the external/init entry points). Child traversal uses dense child index lists.
No floating-point arithmetic was touched; the same values are read in the same
order.

### 4. AnimTree: selector/owner property cache and sequence bindings

Selector nodes re-resolved `bPlaying`, rate and owner properties through the
name table on every tick. Pass 2 adds a per-object direct-mapped property
cache (`cached_object_prop` / `cached_float` / `cached_bool` / `cached_byte` /
`cached_vec`) so repeated lookups are one array probe, and caches the sequence
binding resolution (`node_sequence_name`, `mesh_to_comp` / `comp_to_mesh`
quaternions) instead of recomputing them per evaluation. Values are still
re-read from the live objects, so script-side writes keep their exact
semantics.

### 5. VM: inline hot Core operators (`vm.cpp`, `vm.h`)

In the unprofiled interpreter path the hottest trivial Core natives now have
an inline fast form in the dispatch switch: float `Multiply/Add/Subtract` and
comparisons, int comparisons, `MultiplyEqual/AddEqual/SubtractEqual_Float`,
vector add/subtract/multiply, `Multiply_VectorFloat`, `Multiply_FloatVector`,
bool equality, unary minus, `Abs`, `Square`. The inline forms read their
operands through the same `get_float`/`get_int`/`get_struct` step machinery
(same bytecode traversal, same `stats_.steps` increments) and only skip the
indirect native-call frame. `steps`, `calls` and `native_calls` are unchanged
(the `vm` FNV hash covers them every tick). `copy_var` also gained memcpy
fast paths for trivially copyable structs and scalar/bool/byte copies.
The inlining is compiled out of the profiled path (`perf::on` /
`perf::exclusive_on`) so per-native profiling keeps working.

### Pass 2 measured host impact

Interleaved medians of 4+4 runs, frozen `84ec5ef` baseline binary vs optimized
binary, each on its own cooked pack (`me-course8-*` vs `wt-sim60-p2-opt-*`):

```
phase        baseline   optimized   delta
tick total    0.3766     0.3349      -11.1%
world         0.3702     0.3289      -11.2%
collision     0.1036     0.0982       -5.2%  (unchanged code; noise)
anim          0.1073     0.0813      -24.3%
script        0.1065     0.1020       -4.2%
kismet        0.0333     0.0296      -10.9%  (unchanged code; noise)
```

Golden hashes after pass 2: unchanged, bit-for-bit, on freshly recooked AMB1
and ALC3 packages. As in pass 1, the eliminated work is pointer chasing and
indirect calls, which cost several times more on the Cortex-A9 than on the
host.

### Pass 2: what was tried and rejected

* **Spatial broadphase for actor traces** (`actor_collision.cpp`): a grid
  index over actor AABBs, refreshed by watch-word polling, filtering the
  motion-candidate scan per swept query volume. Measured a clear regression
  (collision ~0.22-0.24 ms/tick vs ~0.10 ms baseline) and was reverted.
  Reasons: the scan it replaced is already short (~13 candidates per query
  after the pass-1 snapshot filter), most collision actors near the pawn are
  brush/model geometry that had to stay in the always-tested fallback lane
  (their AABB depends on rotation, which no write hook covers), and the
  per-query watch-word poll cost more than the scan it saved. A correct
  epoch-based invalidation does not exist because script writes to `Location`
  are not hooked anywhere; adding that hooking is a world/VM-owner change,
  not a collision-local one.
* **Level BVH memory layout**: the remaining collision cost is dominated by
  legitimate narrow-phase FP work (52 of 54 collision queries per tick are
  level geometry traces). Reordering triangles or the BVH traversal changes
  hit-selection tie-breaks and FP rounding, so the kernel was left untouched
  by design, same as the pose kernel.
