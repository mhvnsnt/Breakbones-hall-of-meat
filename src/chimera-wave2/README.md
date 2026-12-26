# Breakbones Wave 2 wiring — Muse Fringe, 2026-12-26

Original code only. No commercial assets/code/audio copied or downloaded.
Hall of Meat look/materials untouched; everything below is additive wiring
on top of the existing game and the Wave 1 `breakbones-core`.

## What is wired into the real game

- **Game loop / camera / HUD**: `GameCanvas` steps `stepWave2Session` every
  frame from the live ragdoll snapshot. That drives the Wave 1 camera
  (speed FOV kick applied to the real Three.js camera, bail-cam orbit while
  bailed, `N` cycles follow/low-chase/orbit/bail-cam) and the HUD snapshot
  (mode label, trick/combo, charge/compression meter, balance meter)
  rendered by `GameHUD`, plus vehicle-switch pills in the HUD.
- **Ragdoll flail / hit-reaction / gravity**: `RagdollPhysics` bail
  integration uses `stepFlail` — gravity softens toward terminal velocity,
  air drag grows with fall speed, limbs windmill with speed and are damped
  by muscle tension, and `handleBoneImpact` registers a hit reaction that
  recoils the struck limb.
- **Per-vehicle sound routing**: one route law in `breakbones-wave2.mjs`
  decides every continuous/one-shot sound in `soundEngine`.
  Skateboard = wheel-on-pavement + deck pop only, never motor, never
  dirt-bike. BMX = tire/chain. Foot = footsteps. Pogo = spring.
  Unicycle = wheel/chain. Motor synth exists only for car/cart.
  All synth hooks on the repo's own procedural engine; no audio files.
- **Skate controls**: `W` push strokes (cooldown-gated), hold/release
  `Space` charged ollie pop, `J/K/L` kickflip/heelflip/pop shove-it
  (grounded pop + board flip/spin animation, air tricks too), combo
  banked on landing, shown in HUD.
- **Pogo mode** (`P` key, menu card, HUD pill): spring compression,
  hold-to-charge bounce, air lean/steer, over-lean landing bail, spring
  mesh compresses, boing synth.
- **Unicycle mode** (`U` key, menu card, HUD pill): inverted-pendulum
  balance corrected with steer input, pedal drive, hop, landing wobble,
  balance-limit bail, wheel/crank spin + balance tilt mesh.
- **On-foot parkour bail**: landing law (clean / sprint breakfall roll /
  Hall-of-Meat bail), wall-kick off walls while airborne, existing
  vault/flips/ledge systems untouched.
- Vehicle keys: `O` skateboard, `P` pogo, `U` unicycle, `Y` parkour.

## Gate / proof

- `node --test src/chimera-wave2/test/gate.test.mjs` — 7/7
- `node --test src/chimera-wave1/breakbones-core/test/gate.test.mjs` — 9/9
- `node src/chimera-wave2/proof/headless-proof.mjs` — simulation proof
  (same steppers/session the game calls; not a WebGL render proof).
  Result in `proof/proof-result.json`.
