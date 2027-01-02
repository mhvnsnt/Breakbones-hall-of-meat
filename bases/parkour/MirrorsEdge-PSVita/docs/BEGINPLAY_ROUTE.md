# Per-level BeginPlay routing (DW)

`run.cfg begin_route original|legacy` and host `--begin-route` select the
contract before adoption. The default is **original**: all common observed
lifecycle dispatches match the original, and the paced route retains 900 bit
rows, its 16 stops, checkpoint placement and zero script errors. Legacy retains
the former export order, global startup passes and interleaved streamed route.

Evidence: REPORT-DV, its BEGINPLAY_ORIGINAL_ORDER.md, and DW's private rerun
under `amr-data/dw-proof-20261116T044353Z`. Only the local X360 recompilation
was used for native behaviour. There is no PostLoad dispatcher (REPORT-DU).

## Contract and native address audit

* sub_825E6C80 walks the live level actor array twice, with bounds reloaded
  each iteration. Calls at 825E6D9C/825E6EF4 are native Pre/Begin respectively.
* `Engine.Level`'s cooked native tail starts with a transactional actor array:
  owner reference, signed count, then signed package actor references. W1 P's
  native tail begins at byte12: owner175, count90, first actor808=WorldInfo_2,
  null second slot. The previous linker scan incorrectly started CameraActor_0.
* Preserve null slots and use tombstones for destruction, not vector erasure.
  Adopt the whole level before callbacks. Spawn appends to the owning level;
  its immediate SetInitialState sets bScriptInitialized, so the live loops skip
  it. There is no extra once-only guard overriding that script-visible flag.
* The Pre and Begin loops skip dead/already script-initialized actors. Static
  actors route only with bRouteBeginPlayEvenIfStatic; skipped static actors
  are marked bScriptInitialized in the Begin pass. Engine.Actor.SetInitialState
  itself sets that flag (cooked script, 69 bytes), then selects InitialState/Auto.
* Native Pre/Begin wrappers sub_825E1E58/sub_825E1D18 test frame probe bits55/57.
  No frame means dispatch unconditionally. A current script state combines
  its probes with class probes and applies its IgnoreMask. Destruction after
  Post suppresses SetInitialState. There is no separate script BeginPlay.
* Enable/Disable sub_822F4518/sub_822F4648 alter an existing frame's probe mask;
  Enable only restores a class/state-permitted bit. This implementation covers
  the two lifecycle probes; other events retain their documented limitation.
  State transitions reset those overrides. No frame is allocated by Enable.
* Map caller sub_8277E9D8 invokes InitGame before routing (return8277EE00,
  route return8277EEA4). InitGame's BroadcastHandler/checkpoint helpers receive
  their own spawn closures before the route. GameInfo itself joins the route.
* Stream caller sub_8277BA88 returns from routing at8277BE00; sequence
  initialization follows at8277C0F4. Map sequence initialization follows at
  8277EEEC. Startup visits levels in adoption/stream-descriptor order, one
  complete route then that level's Kismet initialization/LevelLoaded. Levels
  pre-read for startup collision are withheld from actors() during earlier
  level callbacks and published as a complete level immediately before routing. Later
  stream commits reuse exactly the same actor route before add_level_package.

## Qualification and reproduction

`DW_HOST_TRACE=1 amr_world ...` emits route/native/script dispatch rows.
`DW_STATE_DUMP=/absolute/file.tsv` dumps first-tick properties, VM states and
actor order for attribution. Ordinary `--state-hash` retains DE's format;
its Object::state slot does not contain Vm's current state map, so this
separate witness is required to inspect actual state frames. Native-private
queues and latent closure bodies remain outside both hash witnesses.

DV's observer rejects low-address UFunction pointers; decode lifecycle calls
by their audited wrapper return PCs (825E1EC8/825E1D88/825E1DEC) rather than
misreading a zero function-name record. Duplicate Actor/UObject wrapper rows
are one dispatch. `tools/dw_compare_routes.py` compares Actor-wrapper rows,
common-actor projections, per-actor order and loaded-after-route placement.
The retained original includes overridden native methods and a fracture pool;
base hooks alone cannot enumerate every actor lifecycle. Remainders are
explicit in the comparison JSON. Host load ticks are not original wall-frame
parity; the deterministic load clock belongs to the subsequent architecture task.

WorldInfo's now-live spawned FractureManager reaches CreateFSMParts. Its native
wrapper sub_82A8A058 forwards to virtual slot1032. A logged partial handler
records the absent fracture-part pool/rigid bodies; it does not fabricate the
original's 50 FracturedStaticMeshPart actors. General component/base setup,
DefaultPhysicsVolume spawning, match-start scheduling and saved checkpoint
actor-registration remain under existing runtime qualifications.

## Package release (DZ)

Before startup package release and in both synchronous and deferred streaming
instantiation paths, `capture_level_actor_arrays` validates the transactional
owner, count and each reference using the same cooked reader as adoption.
The world retains only a per-level vector of signed 32-bit package references;
null slots and cooked order survive body/image/file release. Adoption resolves
that vector through the resident linker tables, without reopening the package.
This does not retain native tails or body blobs. The level object is the cache
owner. Unload removes its entry before linker objects are freed, so a reload
validates a fresh array even if the allocator reuses the old owner address.
Kismet, volume and checkpoint requests share those streaming paths. Legacy
routing does not capture arrays and retains its previous behavior.

Host reproduction: use `--begin-route original` with and without
`--release-packages`. `amr_stream_unload_probe --begin-route original` defaults
to releasing packages; `--keep-packages` runs the resident control.

Coordinator adoption: use DW's retained `references/original-v1/l1-240.hash`
and `w1-240.hash` for full-state consumers; preserve DE/DU legacy references.
Keep `--bit-ref amr-data/console-perf-e81d824/clean.log`: host snapshots are
not device captures. Regenerate candidate-bound caches and template/session
executable identities after merging; ensure generated `run.cfg` selects
`begin_route original` (or inherits the restored scenario default). Preserve
other template settings. Re-run make-session host gates before any separately
authorized hardware slot. DZ performs no device or staging acceptance.
