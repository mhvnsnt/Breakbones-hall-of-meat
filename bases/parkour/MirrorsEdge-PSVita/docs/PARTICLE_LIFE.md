# Particle lifecycle (ARCH7 step 2)

`particle_life 1` in run.cfg (the default on this branch) or
`amr_world ... --particle-life 1` runs the authoritative particle lifecycle
on the game thread. `particle_life 0` keeps the old flag writes in the
particle natives and leaves every tape identical to the step 1 build.
`--particle-trace FILE` writes one line per lifecycle event.

Nothing here simulates appearance or renders. The lifecycle decides what
script can observe: component flags, the emitter pool and
`OnSystemFinished`.

## Component record

`src/core/particle_life.cpp` keeps one record per ParticleSystemComponent
that is not part of a class default object or archetype. Components that
are (for example the shared component of a spawned Emitter, since AMR does
not instance components on spawn) stay on the old flag writes.

- Activation follows the retail ActivateSystem, DeactivateSystem and SetActive
  guard (`bIsActive`, `bWasDeactivated`, `bWasCompleted`). Every
  ActivateSystem starts a new generation.
- SetTemplate resets the particles. A different template drops the emitter
  instances. The same template keeps them, as retail does.
- Instance slots follow the template's emitter array. Null and cooked-out
  emitters keep their slot as a null instance.
- SetLODLevel adds the LOD bias and clamps to the template range. Each
  emitter falls back to its LOD 0 when it has fewer levels. Automatic
  LOD would read the view distance. Until that is reverse engineered, the
  tape uses LOD 0 for automatic systems.
- The four parameter setters update the first entry with the same name and
  type, or append one. The None name is ignored.
- Warm-up ticks the component in float32 0.032 s steps (or WarmupTickRate)
  until the accumulated time reaches WarmupTime.
- Level actors attach their components before PreBeginPlay, and
  AttachComponent attaches pool components. Attaching runs the retail
  auto-activation. Components tick after the pre-async actors, in actor
  order, because Emitter and EmitterPool tick in TG_DuringAsyncWork.

## Completion

Each template carries the class the APT1 cook assigned. Without the cook,
the object graph gives FULL_SCALAR for KillHeight, LocationEmitter and
Trail2 emitters, UNCLASSIFIED for an unresolved spawn rate, and
LIFETIME_SCALAR otherwise.

- Every class runs the emitter clock exactly as UE3 does: SecondsSinceCreation,
  EmitterTime with legacy or new timing, loops, delays (first-loop-only and
  per-loop recalculation), the spawn fraction, bursts and per-particle
  RelativeTime.
- `TIME_BOUND` completes when the emitter clocks pass their duration times
  loops. A check compares that tick with the cook's T_done and with the
  lifetime drain. A disagreement is logged, and strict mode (tests) throws.
- `LIFETIME_SCALAR` and `NEVER_UNLESS_DEACTIVATED` track birth and lifetime
  per particle. After DeactivateSystem, a zero-loop emitter completes once
  its particles drain.
- `FULL_SCALAR` also tracks position and velocity, for the modules a kill
  depends on: Location, the sphere and cylinder primitives, Velocity,
  Acceleration, the over-life modules, AttractorPoint, KillHeight (strict
  comparison, so a particle exactly on the threshold survives) and
  LocationEmitter sibling reads. Trail2 blade births follow the edge
  displacement gate and the loop-spawn admission rule.
- `UNCLASSIFIED` reads the unresolved field as zero, logs the template once
  and throws in strict mode.

All draws (duration and delay ranges, rate, burst CountLow, lifetime,
seeded module streams, and the spatial draws of FULL_SCALAR) come from a
tape-side stream. The stream is seeded from the world seed, the activation
serial and the emitter slot. No visual RNG feeds it.

`OnSystemFinished` is dispatched synchronously in the component tick, once
per activation generation. After the callback returns, the retail
continuation still runs on the component: detach and hide when cached in a
pool, otherwise reset, then DeactivateSystem. A callback that reactivates
the component is therefore overridden, as in retail. A callback that
destroys the owner detaches the record, which stops further ticks.

## Pool

`EmitterPool.GetPooledComponent` pops the free list from the tail and
skips invalid entries. Without a reusable entry, it purges invalid active
entries. At the cap (MaxActiveEffects, 200 on AliceGameEmitterPool), it
recycles the first active entry, after a finish callback to a non-pool
delegate. Below the cap, it constructs a component from PSCTemplate. The
same template resets, force-kills and reactivates the component as just
attached. A different template resets the component to its archetype and
assigns the new template. `ReturnToPool` detaches the component, clears
its delegate and light environment, and appends it to the free list. The
script `OnParticleSystemFinished` removes the active entry.

## Retail assumptions to revisit

- Always rendered: the SecondsBeforeInactive gate reads render time, so
  the tape never applies it.
- The system detail mode is high and GEngine sprite caps are not applied.
- No attachment transforms exist for sockets. FULL_SCALAR positions use the
  owner and the component's relative transform.
- AnimTrail births need the notify sample routing of step 3. Until then they
  have none.
