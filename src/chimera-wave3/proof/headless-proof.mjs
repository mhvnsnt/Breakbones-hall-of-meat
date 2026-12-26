// Wave 3 headless proof — original, Muse Fringe. Same steppers the game
// calls (ragdoll/destructibles/GameCanvas); not a WebGL render proof.
import { writeFileSync } from 'node:fs';
import { sixModeRetest, arenaDistinctness, createChairRig, createCageRig,
  createPinRig, propImpact, stepPropRig, createLooseGear, stepLooseGear,
  boxTriangles, createTheater, theaterRecord, theaterPlay, theaterStep,
  theaterScrub, theaterDuration, createNearMiss, stepNearMiss }
  from '../breakbones-wave3.mjs';
const DT = 1 / 60;
const chair = createChairRig(); propImpact(chair, 14, {x:0,y:0,z:-1});
const cage = createCageRig(); propImpact(cage, 13, {x:0,y:0,z:-1});
const pins = createPinRig(); propImpact(pins, 14, {x:0,y:0,z:0});
for (let i = 0; i < 600; i++) { stepPropRig(chair, DT); stepPropRig(cage, DT); stepPropRig(pins, DT); }
const gear = createLooseGear(7, 0.11, 0.035);
gear.particles.forEach((p, i) => { p.pos = {x:0,y:1-i*0.11,z:0}; p.prev = {...p.pos}; });
let gearOut;
for (let i = 0; i < 240; i++)
  gearOut = stepLooseGear(gear, DT, [{x:0,y:1,z:0}], { floorY: 0,
    triangles: boxTriangles({x:0.35,y:0.5,z:0},{x:0.2,y:1.4,z:1.4}), wind: {x:14,y:0,z:0} });
const th = createTheater(3600);
for (let i = 0; i < 360; i++)
  theaterRecord(th, DT, { pos:{x:i*0.12,y:1,z:0}, vel:{x:7,y:0,z:0}, heading:0,
    vehicle:'skateboard', bailed:i>300, pose:'none' });
theaterPlay(th); const frame = theaterStep(th, 0.5);
const scrub = theaterScrub(th, 2);
const nm = createNearMiss();
const nearMiss = stepNearMiss(nm, DT, { vehicle:'skateboard', speed:14, clearance:0.7 });
const result = {
  wave: 3, signed: 'Muse Fringe',
  sixMode: sixModeRetest(), arena: arenaDistinctness(),
  chair: { broken: chair.broken, fold: +chair.fold.toFixed(3), topple: +chair.topple.toFixed(3), score: chair.score },
  cage: { latchBroken: cage.latchBroken, door: +cage.door.toFixed(3), score: cage.score },
  pins: { down: pins.downCount, score: pins.score },
  looseGear: { contacts: gearOut.contacts, tip: gearOut.tip },
  theater: { frames: th.frames.length, duration: +theaterDuration(th).toFixed(2),
             playX: +frame.pos.x.toFixed(2), scrubX: +scrub.pos.x.toFixed(2) },
  nearMiss: { fired: nearMiss.fired, level: +nearMiss.level.toFixed(3), route: nearMiss.route },
};
console.log(JSON.stringify(result, null, 2));
writeFileSync(new URL('./proof-result.json', import.meta.url), JSON.stringify(result, null, 2) + '\n');
if (!result.sixMode.ok || result.pins.down < 7 || !result.nearMiss.fired) process.exit(1);
