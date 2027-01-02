# Activation ordering and immutable-default audit

## Ordering: established facts and remaining identification gap

The behaviour reference is the local recompiled executable, not the UE3
reference implementation. No gameplay order changes are made by DU.
`World::begin_play` primes streaming, snapshots actors, runs a whole-list
PreBeginPlay pass, then a whole-list PostBeginPlay/SetInitialState pass,
then Kismet level-start. `adopt_streamed_level` appends each actor immediately
before its PreBeginPlay/PostBeginPlay/SetInitialState closure. Subsequent actors
are absent from enumeration during the earlier actor's callbacks. Kismet package
registration and streamed LevelLoaded dispatch happen after all these closures.
This is an observable map-start versus streamed-path asymmetry, not an established
match to the original. BeginPlay here names that closure, not an extra script
function called BeginPlay.

Read `sub_82585628` in generated `alice_recomp.161.cpp`: the NotifyMatchStarted
wrapper decodes three boolean arguments, walks the world's level array, then
each level's sequence array, invoking a sequence virtual dispatch with all three
flags. This independently supports dispatch over already attached levels, rather
than a notification limited to the persistent level. Existing Kismet code emits
startup LevelLoaded outputs 0/1 and late-load output 0. The recompiled loop alone
does not prove those output indices or its order relative to actor callbacks.

The existing native inventory/compatibility matrix contains no identified
ULevel::RouteBeginPlay/SetLoaded body. DU has NOT established a trustworthy
recompiled address for that non-native route, its callers, or the actor callback
virtual slots. Therefore original per-actor versus multi-pass ordering remains
UNRESOLVED. In particular the prior STREAMING.md prose is not sufficient proof.
Do not freeze changed reference hashes or alter gameplay on the basis of the
current interleaving. The required next evidence is an identified recompiled
RouteBeginPlay and map-start/stream caller chain (or original execution trace).
No unofficial engine implementation was used as behavioural evidence.

## Default writers: positive blockers, not an immutability certificate

The host W1 240-tick census records net property changes before config (-3),
after instantiation (-2), after startup (-1), and per tick (0 onward).
131 changed property observations: three at runtime tick 0 and the rest at
initialization/startup. No later net template-property changes were observed on
this bounded stationary playerstart route. A second 240-tick walking arm records
253 observations, including 125 runtime changes: ribbon/hair PerturbAmplitude
changes repeatedly from tick 32 onward. Cooked bytecode reference scanning finds
AlicePawn.Tick, ResetClothHair, AddMorphWindEffect, SetHairInfoToHairComponent,
and the float/hover/vent/wind-volume ApplyWind functions among its writer
candidates (GetHairInfoFromHairComponent is a reader). The scan identifies
references, not a dynamic per-instruction attribution. Neither route exercises
every W1 action.

Positive mutable-template examples:

* Wonderland pawn skeletal template: Materials during startup; Owner,
  Animations and bAnimTreeInitialised at tick 0. `AnimTreeInstance::initialize`
  writes those three runtime properties in animtree.cpp. This component is
  shared through the pawn's archetype pointer, so freezing its property image
  would change later loads/clones.
* Wonderland upper-body template: ParentAnimComponent at startup, consistent
  with native SetParentAnimComponent (natives_engine.cpp).
* Wonderland clothing/hair components: attachment/template references and
  visibility at startup. Umbrella skeletal template: Owner, bAttached,
  HiddenGame and HiddenEditor. AttachComponent/DetachComponent and visibility
  natives write into the passed component, without rejecting archetype flags.
* CDO properties change in config application. `apply_config` explicitly
  propagates superclass config/default deltas to subclasses. A cook made before
  this phase is not equivalent to the current runtime's default values.

Other static write-capable paths: VM assignment and array mutation can target
CDO/default-object lvalues; MeshComponent.SetMaterial grows/writes Materials;
MaterialInstance.SetParent and parameter setters mutate shared material objects;
SetAnimTreeTemplate writes the component template reference. None enforces
immutability of the receiver. Script component initialization may pass archetype
components into these natives. New-object/default-copy paths read those live
values; they must not silently switch to an offline frozen copy.

The census uses semantic property hashes and includes nested script arrays,
strings, delegates and object references. Same-value stores, transient writes
reverted within a tick, unflagged shared objects and native-private state are
not certified. The static path census identifies candidates, not proven callers
for every individual observation. No closed-world writer whitelist or full W1
play coverage is claimed. The positive evidence alone blocks blanket immutable
cooked defaults; isolate/copy mutable template closures or keep a legacy path.
