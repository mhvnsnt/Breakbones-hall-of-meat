// Wave 3 gate — original, Muse Fringe. Run: node --test src/chimera-wave3/test/gate.test.mjs
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { triangleNormal, closestPointOnTriangle, sphereTriangleContact, boxTriangles,
  createLooseGear, stepLooseGear, createChairRig, createCageRig, createPinRig,
  propImpact, stepPropRig, resetPropRig, unicyclePedalContact, unicycleAnimPose,
  pogoAnimPose, createNearMiss, stepNearMiss, aabbClearance, ARENA_LAYOUTS,
  arenaDistinctness, createTheater, theaterRecord, theaterPlay, theaterStep,
  theaterScrub, theaterDuration, theaterExport, theaterImport, sixModeRetest,
  MODE_TUNING, SIX_MODES } from '../breakbones-wave3.mjs';
const DT = 1 / 60;

test('triangle collision: normal, closest point, penetration beyond radius', () => {
  const tri = [{x:-1,y:0,z:-1},{x:1,y:0,z:-1},{x:0,y:0,z:1}];
  const n = triangleNormal(...tri);
  assert.ok(Math.abs(Math.abs(n.y) - 1) < 1e-9);
  const cp = closestPointOnTriangle({x:0,y:2,z:0}, ...tri);
  assert.ok(Math.abs(cp.point.y) < 1e-9 && cp.bary.every(b => b >= 0));
  // Particle centre 0.05 above floor, radius 0.035: radius alone clears,
  // radius+thickness (0.065) must still resolve — gear never sinks in.
  const hit = sphereTriangleContact({x:0,y:0.05,z:0}, 0.035, tri, 0.03);
  assert.ok(hit && hit.penetration > 0.01 && hit.normal.y > 0.9);
  assert.equal(sphereTriangleContact({x:0,y:0.5,z:0}, 0.035, tri, 0.03), null);
  // Behind the face pushes out along face normal, not through.
  const behind = sphereTriangleContact({x:0,y:-0.02,z:0}, 0.035, tri, 0.03);
  assert.ok(behind.penetration > 0.04 && behind.normal.y < -0.9);
});

test('loose gear: verlet strip collides floor/wall/bumper with clearance', () => {
  const gear = createLooseGear(7, 0.11, 0.035);
  gear.particles.forEach((p, i) => { p.pos = {x:0,y:1-i*0.11,z:0}; p.prev = {...p.pos}; });
  const wall = boxTriangles({x:0.35,y:0.5,z:0}, {x:0.2,y:1.4,z:1.4});
  let out;
  for (let i = 0; i < 240; i++)
    out = stepLooseGear(gear, DT, [{x:0,y:1,z:0}], { floorY: 0, triangles: wall,
      wind: {x:14,y:0,z:0} });
  const clear = gear.radius + gear.thickness;
  for (const p of gear.particles.slice(1)) {
    assert.ok(p.pos.y >= clear - 1e-6, `floor clearance ${p.pos.y}`);
    assert.ok(p.pos.x <= 0.25 + 1e-6 || p.pos.y > 1.2, `wall penetration x=${p.pos.x} y=${p.pos.y}`);
  }
  const seg = Math.hypot(gear.particles[6].pos.x-gear.particles[5].pos.x,
    gear.particles[6].pos.y-gear.particles[5].pos.y);
  assert.ok(Math.abs(seg - 0.11) < 0.03, `segment holds ${seg}`);
  assert.ok(out.contacts >= 0);
});

test('chair rig: folds, splays, breaks and topples; reset restores', () => {
  const chair = createChairRig();
  let ev = propImpact(chair, 6, {x:0,y:0,z:-1});
  assert.equal(ev[0].type, 'chairFold');
  for (let i = 0; i < 120; i++) stepPropRig(chair, DT);
  assert.ok(chair.fold > 0.1 && chair.fold <= 0.6, `fold ${chair.fold}`);
  ev = propImpact(chair, 13, {x:0,y:0,z:-1});
  assert.equal(ev[0].type, 'chairBreak'); assert.ok(chair.broken);
  for (let i = 0; i < 240; i++) stepPropRig(chair, DT);
  assert.ok(chair.fold > 0.9, `broken folds flat ${chair.fold}`);
  assert.ok(Math.abs(chair.topple) > 0.8, `topples ${chair.topple}`);
  resetPropRig(chair);
  assert.equal(chair.broken, false); assert.equal(chair.fold, 0);
});

test('cage rig: panels flex/spring, latch blows door, hard hit breaks through', () => {
  const cage = createCageRig();
  let ev = propImpact(cage, 7, {x:0,y:0,z:-1});
  assert.equal(ev[0].type, 'cageRattle');
  for (let i = 0; i < 30; i++) stepPropRig(cage, DT);
  assert.ok(cage.flex.some(f => Math.abs(f) > 0.005), 'bars flex');
  for (let i = 0; i < 300; i++) stepPropRig(cage, DT);
  assert.ok(cage.flex.every(f => Math.abs(f) < 0.02), 'bars spring back');
  ev = propImpact(cage, 13, {x:0,y:0,z:-1});
  assert.equal(ev[0].type, 'cageDoor'); assert.ok(cage.latchBroken);
  for (let i = 0; i < 120; i++) stepPropRig(cage, DT);
  assert.ok(Math.abs(cage.door) > 0.2, `door swings ${cage.door}`);
  ev = propImpact(cage, 18, {x:0,y:0,z:-1});
  assert.equal(ev[0].type, 'cageBreak');
});

test('pin rig: hit chains through neighbours to a strike', () => {
  const pins = createPinRig();
  assert.equal(pins.pins.length, 10);
  propImpact(pins, 14, {x:0,y:0,z:0});
  let strike = false;
  for (let i = 0; i < 600; i++)
    strike ||= stepPropRig(pins, DT).some(e => e.type === 'strike');
  assert.ok(pins.downCount >= 7, `chain downs ${pins.downCount}`);
  assert.ok(strike && pins.score >= 4000, `strike score ${pins.score}`);
  const soft = createPinRig();
  assert.equal(propImpact(soft, 2, {x:0,y:0,z:0}).length, 0, 'soft touch no topple');
});

test('unicycle exact pedal contact + bespoke pose; pogo peg/bar pose', () => {
  for (let i = 0; i < 64; i++) {
    const a = (i / 64) * Math.PI * 4;
    const ped = unicyclePedalContact(a);
    // Feet exactly opposite on the crank circle, sole above pedal top.
    assert.ok(Math.abs((ped.footL.y - 0.03 - 0.34) + (ped.footR.y - 0.03 - 0.34)) < 1e-9);
    assert.ok(Math.abs(Math.hypot(ped.footL.y - 0.37, ped.footL.z) - 0.17) < 1e-9);
    assert.equal(ped.footL.x, -0.13); assert.equal(ped.footR.x, 0.13);
    const pose = unicycleAnimPose({ pedal: a, balance: 0.4, balanceVel: 0.2 }, i * DT);
    assert.deepEqual(pose.footL, ped.footL); assert.deepEqual(pose.footR, ped.footR);
    assert.ok(Math.abs(pose.windmill) > 0.5, 'arms windmill vs balance');
  }
  const crouch = pogoAnimPose({ compression: 1, grounded: true, lean: 0.5, vel: {y:0} });
  const stretch = pogoAnimPose({ compression: 0, grounded: false, lean: 0, vel: {y:12} });
  assert.equal(crouch.footL.y, 0.50); assert.equal(crouch.handL.x, -0.24);
  assert.ok(crouch.pelvis.y < stretch.pelvis.y - 0.25, 'crouch vs stretch');
  assert.ok(crouch.springScaleY < 0.6 && stretch.springScaleY === 1);
});

test('near-miss routing: fast+close whooshes, contact/slow/bailed never, no motor', () => {
  const nm = createNearMiss();
  const hit = stepNearMiss(nm, DT, { vehicle: 'skateboard', speed: 14, clearance: 0.7 });
  assert.ok(hit.fired && hit.level > 0.3 && hit.event === 'nearMissWhoosh');
  assert.ok(!hit.route.includes('motor'), 'skate near-miss never motor');
  assert.equal(stepNearMiss(nm, DT, { vehicle: 'skateboard', speed: 14, clearance: 0.7 }).fired,
    false, 'cooldown');
  const nm2 = createNearMiss();
  assert.equal(stepNearMiss(nm2, DT, { vehicle: 'bmx', speed: 14, clearance: 0.1 }).fired, false);
  assert.equal(stepNearMiss(nm2, DT, { vehicle: 'bmx', speed: 3, clearance: 0.7 }).fired, false);
  assert.equal(stepNearMiss(nm2, DT, { vehicle: 'cart', speed: 14, clearance: 0.7, contact: true }).fired, false);
  assert.equal(stepNearMiss(nm2, DT, { vehicle: 'pogo', speed: 14, clearance: 0.7, bailed: true }).fired, false);
  assert.ok(stepNearMiss(nm2, DT, { vehicle: 'unicycle', speed: 12, clearance: 1.0 }).fired);
  assert.ok(Math.abs(aabbClearance({x:3,y:0,z:0},{x:0,y:0,z:0},{x:2,y:2,z:2}) - 2) < 1e-9);
});

test('arena layouts: 8 arenas, all signatures distinct, no shared placements', () => {
  const d = arenaDistinctness();
  assert.equal(d.arenas, 8);
  assert.equal(d.uniqueSignatures, 8);
  assert.ok(d.minPairDistance > 8, `min pair distance ${d.minPairDistance}`);
  for (const [id, l] of Object.entries(ARENA_LAYOUTS))
    for (const k of ['chair', 'cage', 'pins', 'ring'])
      assert.equal(l[k].length, 3, `${id}.${k}`);
});

test('theater: record, playback interpolate, scrub, loop, export/import', () => {
  const th = createTheater(600);
  for (let i = 0; i < 240; i++)
    theaterRecord(th, DT, { pos: {x:i*0.1,y:Math.sin(i/20),z:0}, vel: {x:6,y:0,z:0},
      heading: 0, vehicle: 'skateboard', bailed: i > 180, pose: 'none' });
  assert.ok(th.frames.length >= 70, `frames ${th.frames.length}`);
  assert.ok(theaterDuration(th) > 3.4);
  const mid = theaterScrub(th, 1.5);
  assert.ok(mid.pos.x > 8 && mid.pos.x < 10, `scrub interpolates x=${mid.pos.x}`);
  assert.equal(theaterPlay(th), true);
  th.playhead = theaterDuration(th) - 0.01;
  const looped = theaterStep(th, 0.1);
  assert.ok(th.playing && th.playhead < 0.2 && looped, 'loops');
  const json = theaterExport(th);
  const th2 = createTheater(600);
  assert.equal(theaterImport(th2, json), th.frames.length);
  assert.throws(() => theaterImport(th2, '{"nope":1}'));
});

test('six-mode retest: skate/BMX/foot/pogo/unicycle/car all pass + sound law', () => {
  const r = sixModeRetest();
  for (const m of SIX_MODES) assert.ok(r.results[m].ok, `${m}: ${JSON.stringify(r.results[m])}`);
  assert.ok(r.soundOk && r.ok);
  assert.equal(r.sound.skateboard.motor, 0);
  assert.ok(r.sound.cart.motor > 0, 'motor only car/cart');
  assert.deepEqual(Object.keys(MODE_TUNING).sort(), [...SIX_MODES].sort());
});
