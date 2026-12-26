// Wave 2 gate — original, Muse Fringe. Run: node --test test/gate.test.mjs
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { soundRoute, soundEventAllowed, isMotorVehicle, createFlail, stepFlail,
  registerHit, createSkate, stepSkate, createPogo, stepPogo, createUnicycle,
  stepUnicycle, evaluateParkourLanding, parkourWallKick, createWave2Session,
  stepWave2Session } from '../breakbones-wave2.mjs';
const DT = 1 / 60;

test('sound law: skateboard wheel/pavement/pop, never motor or dirt-bike', () => {
  const r = soundRoute('skateboard', { speed: 9, grounded: true });
  assert.equal(r.motor, 0); assert.equal(r.motorAllowed, false);
  assert.ok(r.wheelPavement > 0);
  assert.deepEqual(r.allowed, ['wheelPavement', 'pop', 'wind']);
  assert.equal(soundEventAllowed('skateboard', 'pop'), true);
  assert.equal(soundEventAllowed('skateboard', 'motorRev'), false);
  for (const v of ['foot', 'bmx', 'pogo', 'unicycle', 'skateboard'])
    assert.equal(soundRoute(v, { speed: 20, grounded: true }).motor, 0, v);
  assert.ok(soundRoute('car', { speed: 12, grounded: true }).motor > 0);
  assert.ok(soundRoute('cart', { speed: 12, grounded: true }).motor > 0);
  assert.equal(isMotorVehicle('bmx'), false);
});

test('flail: gravity softens to terminal, limbs windmill, hit reaction kicks', () => {
  const f = createFlail();
  let out;
  for (let i = 0; i < 120; i++) out = stepFlail(f, DT, { bailed: true, vy: -45, speed: 20, muscle: 0 });
  assert.ok(out.gravity > -22 && out.gravity < -5, `gravity ${out.gravity}`);
  assert.ok(out.drag > 0.3);
  assert.ok(out.limbAccel.some(a => Math.abs(a.x) + Math.abs(a.z) > 5), 'limbs flail');
  registerHit(f, 8, 18, { x: 1, y: 0.4, z: 0 });
  const hit = stepFlail(f, DT, { bailed: true, vy: -5, speed: 8, muscle: 0.5 });
  assert.ok(hit.limbAccel[8].x > 40, `hit kick ${hit.limbAccel[8].x}`);
  const stiff = createFlail();
  for (let i = 0; i < 120; i++) stepFlail(stiff, DT, { bailed: true, vy: -20, speed: 20, muscle: 1 });
  assert.ok(stiff.intensity < f.intensity, 'muscle tension damps flail');
});

test('skate: push cooldown, charge ollie pop, kick trick, land banks combo', () => {
  const sk = createSkate(); let ev = [];
  ev = stepSkate(sk, DT, { push: true, grounded: true, speed: 0 });
  assert.equal(ev[0].type, 'push');
  ev = stepSkate(sk, DT, { push: true, grounded: true, speed: 0 });
  assert.equal(ev.length, 0, 'push cooldown gates strokes');
  for (let i = 0; i < 30; i++) stepSkate(sk, DT, { chargeHeld: true, grounded: true });
  assert.ok(sk.charge > 0.8);
  ev = stepSkate(sk, DT, { chargeHeld: false, grounded: true });
  assert.equal(ev[0].type, 'pop'); assert.ok(ev[0].vy > 8.5, `vy ${ev[0].vy}`);
  ev = stepSkate(sk, DT, { kick: 'kickflip', grounded: false });
  assert.equal(ev[0].name, 'Kickflip'); assert.ok(Math.abs(sk.boardFlip) > 6);
  ev = stepSkate(sk, DT, { landed: true, grounded: true });
  assert.equal(ev[0].type, 'land'); assert.ok(ev[0].banked > 300, `banked ${ev[0].banked}`);
});

test('pogo: bounces, charge raises bounce, over-lean bails', () => {
  const p = createPogo(); let bounces = 0, maxY = 0;
  for (let i = 0; i < 60 * 6; i++) {
    const ev = stepPogo(p, DT, { forward: 1, steer: 0 }, { groundY: 0 });
    bounces += ev.filter(e => e.type === 'springBoing').length;
    maxY = Math.max(maxY, p.pos.y);
  }
  assert.ok(bounces >= 3, `bounces ${bounces}`); assert.ok(maxY > 0.8, `apex ${maxY}`);
  assert.ok(p.pos.z < -3 || Math.abs(p.pos.x) > 3, 'travels');
  const q = createPogo(); q.grounded = false; q.pos.y = 0.05; q.vel.y = -6; q.lean = 1.1;
  const ev = stepPogo(q, DT, {}, { groundY: 0 });
  assert.ok(ev.some(e => e.type === 'bail'));
});

test('unicycle: pedal travels, balance correction holds, neglect bails', () => {
  const u = createUnicycle(); let bailed = false;
  for (let i = 0; i < 60 * 8; i++) {
    const ev = stepUnicycle(u, DT, { forward: 1, steer: u.balance * 1.4 + u.balanceVel * 0.35 }, { groundY: 0 });
    if (ev.some(e => e.type === 'bail')) bailed = true;
  }
  assert.equal(bailed, false); assert.ok(u.speed > 4); assert.ok(Math.abs(u.pos.z) > 10);
  const v = createUnicycle(); v.balance = 0.5; let vBail = false;
  for (let i = 0; i < 60 * 4 && !vBail; i++)
    vBail = stepUnicycle(v, DT, { forward: 0, steer: -1 }, { groundY: 0 }).some(e => e.type === 'bail');
  assert.ok(vBail, 'wrong correction bails');
});

test('parkour bail law: roll save window, hard fall bails, wall kick', () => {
  assert.equal(evaluateParkourLanding({ fallSpeed: 18 }).action, 'bail');
  assert.equal(evaluateParkourLanding({ fallSpeed: 13, roll: true }).action, 'roll');
  assert.equal(evaluateParkourLanding({ fallSpeed: 13 }).action, 'bail');
  assert.equal(evaluateParkourLanding({ fallSpeed: 5, speed: 6 }).action, 'land');
  assert.ok(parkourWallKick({ airborne: true, jumpPressed: true, wallDist: 0.8, heading: 0 }));
  assert.equal(parkourWallKick({ airborne: false, jumpPressed: true, wallDist: 0.8 }), null);
});

test('session wires Wave 1 camera + HUD + sound route from live snapshot', () => {
  const s = createWave2Session(); let out;
  for (let i = 0; i < 90; i++)
    out = stepWave2Session(s, DT, { vehicle: 'skateboard', pos: { x: i * 0.15, y: 0, z: 0 },
      vel: { x: 9, y: 0, z: 0 }, heading: -Math.PI / 2, grounded: true, bailed: false, speed: 9 });
  assert.equal(out.hud.label, 'SKATEBOARD');
  assert.equal(out.hud.motorAllowed, false);
  assert.ok(out.camera.fov > 62, `speed FOV ${out.camera.fov}`);
  assert.ok(out.sound.wheelPavement > 0 && out.sound.motor === 0);
  const bail = stepWave2Session(s, DT, { vehicle: 'pogo', pos: { x: 14, y: 2, z: 0 },
    vel: { x: 5, y: -8, z: 0 }, heading: 0, grounded: false, bailed: true, speed: 10 });
  assert.equal(bail.hud.label, 'POGO');
});
