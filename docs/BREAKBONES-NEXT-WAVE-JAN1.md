# Breakbones next wave Jan 1 2027 — Muse Fringe

Owner: keep working. Audit base v158 `spawn/game/` 440 files, spawn head
3488440, repo main f8951310. Zero deletions. No GTA code held or claimed.

## Exact gaps in v158

### Occupied jack
- `spawn/game/foot.js` street(): car spawns empty, no driver occupant
  entity seated. Enter calls `doorSequence` without `occupied:true`.
- `spawn/game/walk.js` jack (KeyJ) is parked coupe steal by distance.
- `spawn/game/locomotion.js` doorSequence occupied route exists as data
  (doorOpen/pullDriverOut/sit/doorClose) but nothing in game reaches it.
- No locked/window smash, driver comply/flee/fight, witness heat.

### Paired throw
- `spawn/game/rise.js`: GRAB/THROW buttons return `PAIR TEST LOCKED`.
- `spawn/game/statsCombat.js`: grappleThrow paired:true is frame data
  only. `foot.js` fight() is single-body target rotation, no shared
  clock, shared root, contact frame, or receiver timeline.

### Contact IK
- `locomotion.js` footPlants() returns targets, comment says CCD solves,
  but `foot.js` stand() poses procedural bone rotations. No solver call.
- Hand-to-handle, seat transition (sin lerp), foot slide: unmeasured.
  Savi v158 partials named foot/seat IK approximate. Correct.

### Story chapter 2
- `story.js` CHAPTERS ch2 Spots and Sponsors missions exist as data.
- `rise.js` generic: any chapter bill completes missions[0], same yard
  lesson every chapter, sponsor choice has no effect on cash/heat/respect.
- No spot objectives, film-a-line combo/photo check, sponsor table.

### Rendering
- `city.js`: 72 towers (4x9x2, 3 kinds). `sphereVisible` called with one
  fake plane `[0,0,1,RENDER_SETTINGS.cameraFar]`, not camera frustum.
- LOD tier by `hypot(x,z)` world origin at build, camera only in step().
- `planInstancing` groups computed, then every lot spawned individual:
  instancing planner never becomes instanced draw calls.
- `active[]` never unloads; tier reassigned but object never rebuilt.
- StreamingManager build() spawns inside preload ring, so reveal state
  gates nothing visually. Budget cost 0.8ms is declared, not measured.
  Velocity lookahead vz only. RENDER_SETTINGS not applied in spawn tree.
- Audit numbers (gate): camera [0,18,20] yaw 0: 62 visible, 10 culled,
  tiers [8,26,28,0], draw calls 62 individual -> 3 instanced kinds.

## Bases pulled actual files
- jsantell/THREE.IK MIT head cdd3650: FABRIK multi-chain/effector src
  8 files vendored `bases/next-wave/three-ik/`.
- upf-gti/IK-threejs MIT head 7898f4a: CCD/FABRIK IKSolver + docs
  3 files vendored `bases/next-wave/ik-threejs/`. Models not pulled.
- Envi-Scripts/envi-carjack head 76a45d1: FiveM occupied driver removal,
  window smash sync. NO LICENSE upstream: registry reference only,
  zero code vendored. System shape only: remove driver, smash, sync.

## Wired proven repo-side
`src/next-wave/nextWave.mjs`, gate `src/next-wave/test/next-wave-gate.mjs`
PASS 31 checks:
- Analytic two-bone IK arm/leg, FABRIK chain root-locked, unreachable
  target honest error. Foot plant pelvis drop locks plant, slide 0.
  Hand-to-handle grip within 30mm snowball median gate.
- Occupied jack unit: approach/speed gates, locked window smash,
  hand-to-handle, door, grab shoulder, pull driver paired, sit, close.
  Owned car never jack, parked steal separate route, driver
  comply/flee/fight, witness heat 12 vs 4, Grand Theft Auto achievement.
- Paired throw audit: shared clock/root step-in, contact 300-650ms,
  hand median 0mm worst 0mm in model, penetration 0 frames >10mm,
  foot slide 4mm, facing dot 1, end sync 12mm/2deg. Gate PASS.
  Model numbers only: in-engine film decides, per snowball method.
- Chapter 2 playable logic: spot-check 3 spots, film-a-line combo
  150,000 + photo freeze required, sponsor-offer style 3. Choice
  effects: local-shop +$25,000 cash +10 respect; big-brand +$90,000
  +15 heat -10 respect; stay-independent +20 respect +1 style.
- Rendering fixes: real frustum planes camera yaw/FOV, LOD by camera,
  instancing 62 -> 3 draw calls at audit camera, unload 560m, rebuild
  on tier change, build hidden reveal ring, x+z lookahead, apply
  RENDER_SETTINGS pixelRatio 1.5/shadow 1024/warmup/KTX2/atlas.

## Savi pack
`crossgame-packs/breakbones-next-wave-jan1/` zip + direction. Proof film:
occupied jack driver pull-out, paired throw contact, hand grip + foot
plant close, chapter 2 spot/film/sponsor choice, boot menu instant +
city no pop-in. No burned labels. Publish update, report version/plays.

Gaps plain: Spawn wiring via Savi not yet public. Driver NPC, paired
clips, IK fitting on real rig, sponsor NPC/table, instanced towers in
Spawn renderer all Savi-side. Repo gate is model proof, not film proof.
— Muse Fringe
