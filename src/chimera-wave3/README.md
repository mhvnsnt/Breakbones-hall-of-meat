# Breakbones Wave 3 — chair/cage/pin rigs and tuning — Muse Fringe, 2026-12-26

Original code only. No commercial assets/code/animations/textures/meshes/
audio copied, downloaded or uploaded. Hall of Meat look untouched; sound
law kept (skateboard wheel/pavement/pop never motor, motor only car/cart,
BMX tire/chain, pogo spring, unicycle wheel/chain). Everything below is
wired into the real game, not left as a standalone module.

## What is wired in

- **Chair rig** (`DestructiblesManager`): folding chair with hinged back,
  splaying legs, break + topple on hard impact, metal-clang synth, reset.
- **Cage rig**: steel cage, 4 bar panels flex/spring on impact, latch
  blows the hinged door open, harder hit breaks through.
- **Pin rig**: 10-pin deck, topple physics with neighbour chain reaction,
  PIN DOWN / STRIKE scoring events + pin-deck clack synth.
- **Cloth/loose-gear collision**: verlet strip pinned at the pelvis in
  `RagdollPhysics`, sphere-vs-triangle contact (closest point, oriented
  face normal, penetration) against nearby collider triangles + floor,
  resolved at radius + cloth-thickness clearance so gear never sinks into
  floor/wall/bumper. Rendered as a points strip on the body.
- **Pogo/unicycle bespoke animation**: pose hooks drive ragdoll nodes —
  pogo feet on pegs, hands on bar, compression crouch / air stretch;
  unicycle feet glued to exact pedal contact (crank centre 0.34, radius
  0.17, pedals x=±0.13, matching the mesh), knees tracking the crank
  circle, arms windmilling against balance error. Mesh spring/tilt also
  read the same pose hooks.
- **Near-miss sound routing**: `GameCanvas` measures closest collider
  clearance every frame; fast + close + no contact fires a whoosh through
  the route law (vehicle-neutral, never motor), cooldown-gated, HUD
  "NEAR MISS!" flash.
- **Six-mode tuning + retest**: one `MODE_TUNING` table (skate/BMX/foot/
  pogo/unicycle/car) now sources ragdoll speed multiplier + jump power;
  `sixModeRetest()` drives all six modes + sound law in the gate.
- **Arena/layout distinctness**: 8 arenas/themes each carry their own
  chair/cage/pins/ring placements (no shared placement list);
  `DestructiblesManager.setArena(activeSpot.id)` re-places the rigs per
  arena. Gate asserts 8/8 unique signatures, min pair distance > 8 m.
- **Theater replay**: always-on 20 Hz recorder in `GameCanvas`; `M`
  toggles playback (physics paused, body posed from recorded frames),
  `,`/`.` scrub ±1 s, loop playback, HUD replay readout, JSON
  export/import in the module.

## Gate / proof

- `node --test src/chimera-wave3/test/gate.test.mjs` — 10/10
- `node --test src/chimera-wave2/test/gate.test.mjs` — 7/7
- `node --test src/chimera-wave1/breakbones-core/test/gate.test.mjs` — 9/9
- `node src/chimera-wave3/proof/headless-proof.mjs` — simulation proof
  (same steppers the game calls; not a WebGL render proof).
  Result in `proof/proof-result.json`.
- `npm run build` (vite) — see commit message for result.

## Remaining unused/unfinished in this lane

Zero buildable items from the Wave 3 list remain unwired. Not in scope /
not buildable repo-side: Spawn/Savi publishing and owner play-test verdict
(repo-side only per owner order); WebGL visual verdict needs his device.
