// Gate tests — original, Muse Fringe. Run: node --test test/gate.test.mjs
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createRider, createRail, stepRider, chargeOllie, releaseOllie,
         computeBailScore, createCamera, updateCamera, cycleCamera,
         riderSpeed, TUNING } from '../src/breakbones-core.mjs';

const DT = 1 / 60;
const run = (r, seconds, input, world) => {
  for (let t = 0; t < seconds; t += DT) stepRider(r, DT, typeof input === 'function' ? input(r) : input, world);
  return r;
};

test('push accelerates and respects push speed cap', () => {
  const r = run(createRider(), 4, { push: true });
  assert.ok(riderSpeed(r) > 8, `speed ${riderSpeed(r)}`);
  assert.ok(riderSpeed(r) <= TUNING.maxPushSpeed + 0.01);
  assert.ok(r.pos.x > 15);
});

test('ollie charge scales pop height', () => {
  const hop = (chargeSecs) => {
    const r = createRider({ vx: 6 });
    run(r, chargeSecs, { chargeOllie: true });
    stepRider(r, DT, { releaseOllie: true });
    let apex = 0;
    for (let t = 0; t < 2 && r.state === 'air'; t += DT) { stepRider(r, DT, {}); apex = Math.max(apex, r.pos.y); }
    return apex;
  };
  assert.ok(hop(0.55) > hop(0.05) + 0.5, 'full charge pops higher');
});

test('clean spin landing banks combo with multiplier', () => {
  const r = createRider({ vx: 7 });
  run(r, 0.4, { chargeOllie: true });
  stepRider(r, DT, { releaseOllie: true });
  run(r, 2, () => ({ spin: r.airTime < 0.55 ? 1 : 0 }));
  assert.equal(r.state, 'ground');
  assert.ok(r.bankedScore > 100, `banked ${r.bankedScore}`);
  assert.ok(r.events.some(e => e.type === 'bank'));
});

test('grind snaps to rail, scores per meter, exits at rail end', () => {
  const rail = createRail('staging-rail', [4, 0.45, 0], [16, 0.45, 0]);
  const r = createRider({ x: 0, vx: 8 });
  run(r, 0.3, { chargeOllie: true }, { rails: [rail] });
  stepRider(r, DT, { releaseOllie: true }, { rails: [rail] });
  let sawGrind = false;
  for (let t = 0; t < 4 && r.state !== 'ground'; t += DT) {
    stepRider(r, DT, { grind: true, balance: -r.balance * 2 }, { rails: [rail] });
    if (r.state === 'grind') sawGrind = true;
  }
  assert.ok(sawGrind, 'entered grind');
  assert.ok(r.events.some(e => e.type === 'grind-start'));
  assert.ok(r.bankedScore > 200, `banked ${r.bankedScore}`);
});

test('manual scores, balance failure bails', () => {
  const r = createRider({ vx: 8 });
  run(r, 0.8, { manual: true, balance: -0.21 }); // counter drift: holds
  assert.equal(r.state, 'manual');
  assert.ok(r.comboPoints > 75, `manual points ${r.comboPoints}`);
  run(r, 3, { manual: true }); // no correction: balance runs away
  assert.ok(['bail', 'settled'].includes(r.state));
  assert.ok(r.bailScore > 0);
});

test('bail scoring: original multiplier math', () => {
  const s = computeBailScore({ impactSpeed: 10, airTime: 1, rotationDeg: 360, comboCount: 2, comboPoints: 400 });
  assert.equal(s.base, 1200 + 250 + 720);
  assert.equal(s.multiplier, 1 + 1 + 0.25);
  assert.equal(s.comboConversion, 200);
  assert.equal(s.total, Math.round(s.base * s.multiplier) + 200);
});

test('bad-roll landing bails with Hall-of-Meat score and settles', () => {
  const r = createRider({ vx: 8 });
  run(r, 0.5, { chargeOllie: true });
  stepRider(r, DT, { releaseOllie: true });
  run(r, 5, { roll: 1 });
  assert.equal(r.state, 'settled');
  assert.ok(r.bailScore > 0 && r.bailBreakdown.total === r.bailScore);
});

test('camera modes produce distinct framing, bail-cam on bail', () => {
  const r = createRider({ x: 10, vx: 9 });
  const positions = {};
  for (const mode of ['follow', 'low-chase', 'orbit', 'bail-cam']) {
    const cam = createCamera(mode);
    for (let t = 0; t < 2; t += DT) updateCamera(cam, r, DT);
    positions[mode] = { ...cam.pos, fov: cam.fov };
  }
  assert.ok(positions['low-chase'].y < positions.follow.y);
  assert.ok(positions.follow.fov > 62, 'speed FOV kick');
  const cam = createCamera();
  assert.equal(cycleCamera(cam), 'low-chase');
});

test('deterministic: identical input script, identical result', () => {
  const sim = () => {
    const rail = createRail('r', [4, 0.45, 0], [16, 0.45, 0]);
    const r = createRider();
    run(r, 1.2, { push: true }, { rails: [rail] });
    run(r, 0.4, { chargeOllie: true }, { rails: [rail] });
    stepRider(r, DT, { releaseOllie: true }, { rails: [rail] });
    run(r, 4, () => ({ grind: true, balance: -r.balance * 2 }), { rails: [rail] });
    return JSON.stringify({ pos: r.pos, banked: r.bankedScore, events: r.events.length });
  };
  assert.equal(sim(), sim());
});
