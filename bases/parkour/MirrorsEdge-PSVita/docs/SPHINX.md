# Sphinx host interpreter

Sphinx runs a selected NPC event package. The fight selector owns admission,
group assignment and package selection. The host runner owns the action cursor,
blocking actions, saved package contexts, fight variant and last-hit latch.
There is no world tick hook in this track.

## Compile at level activation

Call `sphinx::compile_level(linker, package)` while that level's instantiated
properties are available. The compiler reads AMR's reflected property storage
after the loader applies struct defaults, class defaults and archetype values.
A compile error returns a diagnostic without publishing an image. The optional
pawn-class filter is for accounting by family.

Keep one `shared_ptr<const Image>` per active level. The image contains flat
tables with relative indices and a local text pool.

- Asset keys use source package name and one-based export number. A synthesized
  reference uses its canonical object path. Keys retain duplicate exports even
  when their package tags are equal.
- Each pawn has ordered normal and health package lists. Each package has its
  tag, ordered slots and a record for metadata such as health thresholds. A
  null slot stays in the tape and fails if reached.
- Action records hold the cooked opcode and an operand or range into a typed
  side table. Condition records store the selector, signed extra parameter,
  comparison and signed comparison value in authored order.
- Agent configuration, fight dispatch lists, fight variants and nested
  subconditions retain reflected scalar, array, struct and asset values.
  Records retain their asset key and reflected outer, including fight agents
  owned by the same brain as the main family agent. Identical reflected field
  and array values share ranges. Pawn animation and reaction configuration
  travels with the definition. Navigation graph and mesh payloads stay with
  the navigation track.
- Image references remain valid after the linked export objects are freed.
  The image is an in-memory representation with native container storage.
  A serialized format and content hash are future cook work.

## Run a selected tape

1. Find the pawn and package IDs by asset key and create a brain with
   `Brain::create(image, pawn_id, handle, init)`. Supply a fresh nonzero
   generation each time a handle slot is reused. IDs are local to the image.
2. Use `start(package_id)` to enter an owned normal or health package.
   Call `step(dt, inputs, ports)` with a finite nonnegative delta in seconds.
   Supply the current target position, pawn position and yaw and current
   integer health. `Inputs` uses middleware scale 1 by default. Stock W1
   uses 100 Unreal units per meter.
3. When `step` returns `Transfer`, read the resolved package ID and
   call `enter_transfer()` when the external selector admits the request.
   A valid cooked cached index uses the current pawn's regular package order.
   Otherwise the name resolves case-insensitively against that order, with
   the first match chosen. A missing target fails with `UnknownPackage`.
   Return transfers save the next slot, and a non-return transfer clears the
   return stack. Drive `resume_saved()` after the child returns `Complete`.
4. A blocker advances the cursor before yielding `Blocked`. When its poll
   releases, immediate work can continue in the same `step`. WaitTime
   initializes on the first blocking poll and checks positivity before
   subtracting. A poll that subtracts to or past zero still reports
   `Blocked`. Exit and ordinary fall-through return `Boundary` at
   Count+1 and `Complete` on the next step. A variant change flagged to
   break returns `Complete` immediately.
5. The runner evaluates DistPlayer, AnglePlayer, SelfHpAbsolute,
   CheckCurrentConditionIndex and LastSequenceHitPlayer. DistPlayer truncates
   a single-precision 3D distance. AnglePlayer uses the engine's UE rotator
   conversion, the 65535 fold, and twice the truncated degree value. Other
   selectors call `QueryPort::condition` and fail if it has no answer.
   Unsupported comparators take the fail jump. RandomJump consumes one draw
   modulo the target count, or zero draws for an empty list. The local
   reproducible stream is a 32-bit LCG with multiplier 1664525 and increment
   1013904223. Its retail seed and stream are open.
6. The runner fails after 128 immediate nodes in one update if another
   immediate node would execute. The return stack grows on demand up to 224
   entries, keeping per-NPC state and its context payload within 2 KiB.
   Unhandled immediate actions and AttachAlice fail. An immediate action
   adapter can explicitly handle cosmetic effects or state-changing effects.
   Failure, cursor and action trace are available to the first-fight tape.

## Ports and callbacks

`AnimationPort::start` receives the clip index, rotation and lock settings,
and a token containing the owner generation and action sequence. The adapter
owns applying/saving those settings. On a successful start the runner clears
the latch if requested and waits for `deliver_anim_end(token, reason)`. The
next poll calls `release` so the adapter can restore temporary state.
Replacement and retirement cancel the active action. The adapter has the
authored switch flag for integration. Duplicate or stale end tokens are
ignored.

`MovementPort` starts on the first PreAttackDist poll. Its request carries
scaled standoff, speed and tolerance together with the target handle and
authored refresh, facing and camera flags. The movement poll receives live
inputs. The adapter owns destination selection, refresh, collision and
timing, and reports pending, arrival, timeout, collision stop or route failure.
A terminal status releases the request exactly once.

`deliver_player_hit` accepts a matching owner generation and the three
post-contact eligibility gates. `deliver_damage` forwards a tagged
recipient and the damage payload to the caller's reaction policy. A missing
policy fails the tape. The caller orders callbacks and decides whether to
admit a reaction package. Ports and brains run on the same thread. Ports may
deliver an inline AnimEnd during animation startup. Keep the submitting ports
alive until release and call `retire()` before destroying them or unloading
the level. The brain holds the level image weakly.

## Host verification

```sh
cmake -S . -B build/host
cmake --build build/host --target amr_sphinx_compile amr_sphinx_fixture amr_unit_tests
build/host/amr_sphinx_compile /path/to/packages-all
build/host/amr_sphinx_compile /path/to/packages-all --inventory Chapter1_W1_VoT_05_NPC
ctest --test-dir build/host -R '^(unit|sphinx_tv.*)$' --output-on-failure
```

With a package directory alone, the compiler reports the first-fight package
and the W1 persistent package plus its 13 start-set companions. Explicit level
arguments override that list. CSV image sizes include table capacities and
the in-memory image header. Family rows are independent per-level projections
and may include shared definitions. The inventory mode prints tags, action
slot counts and class histograms by export.

The Python TV-0009 test reads the lab's JSON and uses the cooked intro graph
after destroying its linker. Set `AMR_SPHINX_PACKAGES` and `AMR_SPHINX_TV0009`
for package and fixture paths outside the standard workspace layout.

## Host fight integration

The same fight runtime is built for host and Vita. The host fixtures below
exercise that shared implementation.

The loaded KynapseWorld creates a World-owned service in BeginPlay. The
service publishes one Sphinx image per activated level. A pawn's KynapseHandle
submits an entity in Init and registers it in Add. The runtime creation callback
completes synchronously on Add and updates a compatible controller once
possession is visible. The Kismet configuration path repopulates ConfigObjects
and dispatches the cooked OnConfigSphinxAgent handler. The handler activates
the existing brain, and Kismet handles Out independently.

For worlds with this service, Kismet runs after the world clock update
and before actor ticks. The UE3 reference places sequence UpdateOp before the
pre-physics actor group. Sphinx steps after AnimTree. The active executor
services the animation wait before normal fight input. Subconditions precede
ordinary selection, and a pending transfer precedes idle selection. The
20-record message lane drains in insertion order in the blackboard phase,
after the continuing executor and normal agent input, then the animation
controller updates. Live producer order and the actual hit reaction need a
same-update retail capture.

REQ-0013 supplies roster placement, initial elapsed seeding, weighted
selection, shuffle ordering, and the per-package trigger counter lifetime.
The world has separate NPC and shuffle streams. The host team slot refresh
records roster indices when shuffle is enabled. Full team socket geometry
and additional DoomGeneral event producers remain outside the first-fight
path. The attacking count uses the live marker written by AnnounceInFightProcess
for each eligible team member, including the caller when marked.

REQ-0014 supplies the movement field writes, candidate offsets, timeout and
refresh. The host uses its baked A* and AiMesh graph and its existing
collision world. The grounded adapter requests walking from PHYS_None and
preserves modes already in effect. The exact intro timing is pending REQ-0016.
Pawn physics owns movement and uses GroundSpeed as the divisor for DesiredSpeed.
The bridge keeps all three authored RotationRate axes and wraps its ordinary
rotation steps. Ground probes use the cylinder height and 25 UU arrival radius.
Headless visibility uses the live POV with the pawn's authored FOV as a
fallback and a forward cone inside the capture. Receiver differences include
procedural look-at pose, attachment placement, particles and weapon contact.
The NPC dynamic animation branch uses the cooked clip index and the pawn's
OnAnimEnd callback. A missing blend receiver falls back to the authored
sequence length.

Action 27, ModifyRotateAndSpeed, follows REQ-0024. It sets the entity's
movement-override flag, copies `SetRotation` verbatim to the pawn's
RotationRate and the GoTo cached rate, and writes `SetSpeed` times
`World_OneMeter` as the GoTo speed. An omitted speed is a real zero. The
action does not block. SPEC-W1-grunt-attached-anim-and-interrupts fixes
when `SequencePackageFinshed` restores the current variant's rotator and
converted speed: a normal finish, the receiving end of a transfer, a resume,
entering a health, death or accepted subcondition package, and the fight
cancel after the target is lost. The transfer sender, a stopped animation,
damage enqueue and a rejected subcondition leave the override. A resume then
reinstalls the pawn rate and GoTo speed saved with that context, without
re-arming the flag. TV-0024 and TV-0025 are covered by the
`sphinx_tv0024_*` and `sphinx_tv0025_*` unit cases.

Action 41, PlayAnimOnAttachedActor, plays
`AnimationParaConfigs[AnimIndex]` of the live `NPCAttachedActors[ActorID]`
actor on its cached `AnimBlendNodes[BlendNodeIndex]` through the configured
slot player with configtype -1. A missing actor, bad index or empty node
skips playback; the action never spawns and never blocks. A rejected
animation start traces its reason, and an `OnAnimEnd` for a node other than
the active one is traced as ignored.

Clip, socket, bone and skeletal-control names come back from image text
through `NameTable::make_split`, which applies UE3 FName number splitting.
`Grunt_Min_die_2` is the name `Grunt_Min_die` with number 3, as the cooked
`SequenceName` stores it.

The movement bridge ends as `CUnrealAction::ApplyEntityAction` does: a
pawn still in PHYS_None gets PHYS_Walking through the actor physics setter
(SPEC-W1-sphinx-movement step 3). The wave-2 grunts spawn in PHYS_None with
no authored SetPhysics, so their first approach makes them walk.

The wave-2 receivers follow SPEC-W1-wave2-sphinx-closure. Action 10 calls
the pawn's `LockTargetsSet(LockIndex, bEnabled)` script. Action 19 repacks
the node's flags into the pawn's five `bSkipEffectWhen*Damaged` bits on
retail-numbered words. Retail packs the node's bools MSB-first (master 31,
BlockVorpalBlade 30 .. BlockNPCProject 26), so the repack's reads of bits 29,
28, 27, 27 and 25 give each skip flag the next weapon's Block flag, keep
TeapotCannon's own, and leave the NPCProject skip false. This is retail
behaviour, confirmed by REQ-0027: the adapter `0x82293700` reads `+0x40` of the
serialized node itself, and the retail bool linker packs it MSB-first. Action
28 calls the pawn's `ToggleSkeletalControl` script. Action 29 sets or clears
the attack-process bit of the current event package, and the general
cleanup clears the leaving package's bit. The teammate count reads those
bits. Action 39 marks the attached actor awake, writes both HP fields only
for HP > 0 and calls `LockTargetsSet` on its lock socket. Deactivation keeps
the instance and its HP.

Actions 40 (ToggleAttachedActorHidden) and 42 (SetHideSelf) go through the
pawn's attached-actor visibility setter and visibility helper in
`npc_notifies.cpp`, shared with the HidePawn and SetHideNPCAttachActor
notifies (SPEC-W1-grunt-spawn-notifies).

On host builds with `AMR_FIGHT_DIAGNOSTICS=ON` (the default), set
`AMR_SPHINX_TRACE=1` for per-NPC package, slot, condition, RNG, movement,
animation and position rows on stderr. Run separately with
`AMR_SPHINX_PROFILE=1` to time brain, route work, movement input writes and
associated pawn physics. Neither diagnostic is built for Vita. Both targets
report the name of a reached unsupported node or condition. The data-backed CTest witnesses are TV-0009,
TV-0009-fight-runtime, TV-0013 and TV-0014.

To check replay parity without the diagnostics, build a second host
`amr_world` with `-DAMR_FIGHT_DIAGNOSTICS=OFF` and configure that build with
`-DAMR_W1_FIGHT_REFERENCE_WORLD=/path/to/diagnostics-build/amr_world`.
`ctest -R w1_fight_portable_parity` then compares the two against the same
W1 fight fixtures used by `w1_fight_package_release`. It checks pawn bits,
Kismet and streaming events, and UI bits in both package modes. This tests
the shared code with the Vita fight defines, not ARM execution.
