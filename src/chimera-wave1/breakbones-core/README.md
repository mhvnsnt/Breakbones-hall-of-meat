# Breakbones staging core — Muse Fringe, 2026-12-26

Original skate/BMX physics, camera, scoring and bail module, built in clean
staging OUTSIDE `chimera-wave1-dec26/breakbones/` (execution-risk flag on
that tree: nothing was processed, cloned, checked out or run inside it).
"Hall of Meat" is kept as naming/theme only, in the owner's universe.
Boundary honoured: no commercial assets, code, animations, textures,
meshes or audio downloaded or copied. All code, tuning numbers, trick
names and score multipliers here are original to this module.

## Files
- `src/breakbones-core.mjs` — the module (zero dependencies, deterministic,
  no `Math.random`, no wall-clock reads; fixed-step friendly).
- `test/gate.test.mjs` — gate tests (`node --test`).
- `proof/headless-proof.mjs` — headless simulation: push -> charge ollie ->
  grind -> grind-exit ollie -> spin/roll -> bail -> settle. Writes
  `proof/proof-result.json`, exits non-zero on failure.
- `package.json` — `npm run gate` / `npm run proof` equivalents.

## What the module does
- Rider states: `ground | air | grind | manual | bail | settled`.
- Push impulses with cooldown and a push speed cap; steering with lateral
  grip; brake.
- Ollie charge/release (charge scales pop height and points), from ground,
  manual or grind.
- Grind: rail segments (`createRail`), snap-on while airborne, per-meter
  points, balance meter with drift + player correction, balance bail,
  rail-end exit.
- Manual: pitch pose, per-meter points, same balance system, bank on exit.
- Air rotation: spin (yaw) and flip (pitch) with degree-based trick points,
  roll control; landing judged on roll/pitch tolerance.
- Combo scoring: trick list, points, multiplier `1 + 0.5*(tricks-1)`,
  banked on clean landing / manual exit.
- Bail / Hall-of-Meat scoring (original multipliers): base from impact
  speed, airtime and rotation degrees, scaled by `1 + 0.5*comboCount +
  0.25*min(airTime,3)`, plus half the unbanked combo converted to meat
  points. Full breakdown returned for HUD display. Tumble + friction
  settle after the bail.
- Camera: `follow`, `low-chase`, `orbit`, `bail-cam` (auto bail framing
  while bailing), frame-rate-independent smoothing, speed FOV kick.
- Events log on the rider (`push`, `ollie`, `grind-start/end`, `trick`,
  `land`, `bank`, `bail`, `settled`) for HUD/audio/animation hooks.

## API sketch
```js
import { createRider, createRail, stepRider, createCamera, updateCamera }
  from './src/breakbones-core.mjs';

const rider = createRider();
const world = { rails: [createRail('rail-1', [6, 0.45, 0], [18, 0.45, 0])],
                groundHeight: (x, z) => 0 };
const cam = createCamera('follow');
// each fixed step (e.g. 1/60):
stepRider(rider, dt, { push, steer, chargeOllie, releaseOllie, grind,
                       manual, balance, spin, flip, roll, brake, bail }, world);
updateCamera(cam, rider, dt); // cam.pos / cam.lookAt / cam.fov -> renderer
```

## Gate and proof
```
node --test test/gate.test.mjs     # 9 tests
node proof/headless-proof.mjs      # writes proof/proof-result.json
```

## Wiring steps for additive landing (ONLY once owner approves repo processing)
1. Owner go-ahead to process the Breakbones repo tree; re-verify the
   execution-risk flag is lifted before touching anything inside it.
2. Copy additively (no deletions, no overwrites of existing files):
   `src/breakbones-core.mjs` -> repo source tree (e.g. `src/physics/`),
   `test/gate.test.mjs` -> repo test tree with its import path updated,
   `proof/headless-proof.mjs` -> repo tools/proof tree likewise.
3. Wire input: map the game's existing input actions to the `stepRider`
   input object (push / steer / ollie charge+release / grind / manual /
   balance / spin / flip / roll / brake / bail). No input code is included
   here on purpose; the module is renderer- and engine-agnostic.
4. Wire rendering: drive the rider mesh transform from `rider.pos/yaw/
   pitch/roll` and the camera from `cam.pos/lookAt/fov`; author original
   animations against the state machine + events log (push cycle, crouch
   by `ollieCharge`, grind pose, manual pose, tumble). Do not import
   commercial animations.
5. Wire world data: build rails from the level's own rail/ledge objects
   via `createRail`, and pass the level's ground-height function.
6. Wire HUD: combo list/multiplier from `rider.combo*`, banked score,
   bail breakdown (`rider.bailBreakdown`) for the Hall-of-Meat tally.
7. Re-run the gate and headless proof inside the repo, then an in-engine
   play-test wave (push/ollie/grind/manual/bail on a real level) before
   calling it landed. Tune `TUNING` constants from play feel; they are
   exported frozen for exactly that.
8. Land on main with manifest/hashes per standing rules; zero deletions.

## Remains / blockers
- Blocked on owner go-ahead for any processing inside the flagged
  Breakbones tree; this staging module is ready to land additively.
- No renderer, meshes, animations, audio or level data here by design —
  those wire in at landing (steps 4-6) from the game's own material.
- Tuning is first-pass from headless numbers; needs in-engine play feel.

Signed: Muse Fringe
