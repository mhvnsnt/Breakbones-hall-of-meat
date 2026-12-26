// Wave 2 headless proof — drives the same session/steppers the game loop
// calls (GameCanvas -> stepWave2Session, RagdollPhysics -> steppers).
// Honest scope: proves simulation behaviour + wiring contracts, not WebGL
// rendering. Run: node proof/headless-proof.mjs
import { writeFileSync } from 'node:fs';
import { soundRoute, createSkate, stepSkate, createPogo, stepPogo,
  createUnicycle, stepUnicycle, createFlail, stepFlail, registerHit,
  evaluateParkourLanding, createWave2Session, stepWave2Session }
  from '../breakbones-wave2.mjs';
const DT = 1 / 60;
const out = {};

// Skate run: push, charge ollie, kickflip, land bank
const sk = createSkate(); let speed = 0, events = [];
for (let i = 0; i < 180; i++) {
  const ev = stepSkate(sk, DT, { push: i < 120, grounded: true, speed });
  for (const e of ev) if (e.type === 'push') speed += e.dv;
  events.push(...ev.map(e => e.type));
}
for (let i = 0; i < 33; i++) stepSkate(sk, DT, { chargeHeld: true, grounded: true });
const pop = stepSkate(sk, DT, { chargeHeld: false, grounded: true })[0];
const trick = stepSkate(sk, DT, { kick: 'kickflip', grounded: false })[0];
const land = stepSkate(sk, DT, { landed: true, grounded: true })[0];
out.skate = { pushSpeed: +speed.toFixed(2), popVy: +pop.vy.toFixed(2), trick: trick.name, banked: land.banked };

// Pogo + unicycle travel
const p = createPogo(); let bounces = 0, apex = 0;
for (let i = 0; i < 60 * 8; i++) {
  bounces += stepPogo(p, DT, { forward: 1, steer: Math.sin(i / 40) * 0.3 }, { groundY: 0 })
    .filter(e => e.type === 'springBoing').length;
  apex = Math.max(apex, p.pos.y);
}
out.pogo = { bounces, apex: +apex.toFixed(2), travelled: +Math.hypot(p.pos.x, p.pos.z).toFixed(1) };
const u = createUnicycle(); let uniBail = false;
for (let i = 0; i < 60 * 8; i++)
  uniBail ||= stepUnicycle(u, DT, { forward: 1, steer: u.balance * 1.4 + u.balanceVel * 0.35 }, { groundY: 0 })
    .some(e => e.type === 'bail');
out.unicycle = { bailed: uniBail, speed: +u.speed.toFixed(2), travelled: +Math.abs(u.pos.z).toFixed(1) };

// Flail/gravity/hit + parkour + sound law + session camera/HUD
const f = createFlail(); let fo;
for (let i = 0; i < 120; i++) fo = stepFlail(f, DT, { bailed: true, vy: -45, speed: 20, muscle: 0 });
registerHit(f, 8, 18, { x: 1, y: 0.4, z: 0 });
const hit = stepFlail(f, DT, { bailed: true, vy: -5, speed: 8, muscle: 0.5 });
out.flail = { gravityAtTerminal: +fo.gravity.toFixed(2), drag: +fo.drag.toFixed(2),
  intensity: +fo.intensity.toFixed(2), hitKickX: +hit.limbAccel[8].x.toFixed(1) };
out.parkour = { hardFall: evaluateParkourLanding({ fallSpeed: 18 }).action,
  rollSave: evaluateParkourLanding({ fallSpeed: 13, roll: true }).action,
  noRoll: evaluateParkourLanding({ fallSpeed: 13 }).action };
out.sound = Object.fromEntries(['skateboard', 'bmx', 'foot', 'pogo', 'unicycle', 'cart']
  .map(v => { const r = soundRoute(v, { speed: 10, grounded: true });
    return [v, { allowed: r.allowed, motor: +r.motor.toFixed(2) }]; }));
const s = createWave2Session(); let sess;
for (let i = 0; i < 90; i++)
  sess = stepWave2Session(s, DT, { vehicle: 'skateboard', pos: { x: i * 0.15, y: 0, z: 0 },
    vel: { x: 9, y: 0, z: 0 }, heading: -Math.PI / 2, grounded: true, bailed: false, speed: 9 });
out.session = { hud: sess.hud, cameraFov: +sess.camera.fov.toFixed(1), cameraMode: sess.camera.mode };

console.log(JSON.stringify(out, null, 2));
writeFileSync(new URL('./proof-result.json', import.meta.url), JSON.stringify(out, null, 2) + '\n');
