// Headless proof — original, Muse Fringe.
// Simulates push -> charge ollie -> grind -> exit ollie -> spin/roll -> bail
// (Hall-of-Meat scoring) -> settle, printing and saving a JSON result.
// Run: node proof/headless-proof.mjs
import { writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createRider, createRail, stepRider, createCamera, updateCamera, riderSpeed }
  from '../src/breakbones-core.mjs';

const DT = 1 / 60;
const rail = createRail('staging-rail', [6, 0.45, 0], [18, 0.45, 0]);
const world = { rails: [rail] };
const r = createRider();
const cam = createCamera('follow');
const visited = [];
let phase = 'push';
let maxSpeed = 0, apex = 0;

for (let step = 0; step < 60 * 20 && r.state !== 'settled'; step++) {
  if (!visited.includes(r.state)) visited.push(r.state);
  let input = {};
  if (phase === 'push') {
    input = { push: true };
    if (r.pos.x > 2.2) phase = 'charge';
  } else if (phase === 'charge') {
    input = { chargeOllie: true };
    if (r.pos.x > 3.6) { input = { releaseOllie: true, grind: true }; phase = 'grind'; }
  } else if (phase === 'grind') {
    input = { grind: true, balance: -r.balance * 2.2 };
    if (r.state === 'grind' && r.pos.x > 13) phase = 'exit-charge';
    if (r.state === 'ground') phase = 'exit-charge';
  } else if (phase === 'exit-charge') {
    input = { chargeOllie: true, balance: -r.balance * 2.2 };
    if (r.state === 'air') phase = 'air-bail';
    else if (r.ollieCharge > 0.7) { input = { releaseOllie: true }; phase = 'air-bail'; }
  } else if (phase === 'air-bail') {
    input = { spin: 1, roll: 1 }; // over-rotate: guaranteed meat
  }
  stepRider(r, DT, input, world);
  updateCamera(cam, r, DT);
  maxSpeed = Math.max(maxSpeed, riderSpeed(r));
  apex = Math.max(apex, r.pos.y);
}
if (!visited.includes(r.state)) visited.push(r.state);

const result = {
  proof: 'breakbones push-ollie-grind-bail headless simulation',
  signed: 'Muse Fringe',
  visitedStates: visited,
  events: r.events,
  maxSpeed: Number(maxSpeed.toFixed(2)),
  apex: Number(apex.toFixed(2)),
  finalPos: { x: Number(r.pos.x.toFixed(2)), y: Number(r.pos.y.toFixed(2)), z: Number(r.pos.z.toFixed(2)) },
  bankedScore: r.bankedScore,
  bailScore: r.bailScore,
  bailBreakdown: r.bailBreakdown,
  camera: { mode: cam.mode, fov: Number(cam.fov.toFixed(1)) },
  pass: visited.includes('grind') && visited.includes('bail') && r.state === 'settled' && r.bailScore > 0,
};
const out = join(dirname(fileURLToPath(import.meta.url)), 'proof-result.json');
writeFileSync(out, JSON.stringify(result, null, 2) + '\n');
console.log(JSON.stringify(result, null, 2));
console.log(`proof-result.json written: ${out}`);
if (!result.pass) process.exit(1);
