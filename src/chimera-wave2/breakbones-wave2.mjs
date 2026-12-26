// Breakbones Wave 2 — ORIGINAL code by Muse Fringe, 2026-12-26.
// Wires the Wave 1 breakbones-core (camera/scoring/bail math) into the real
// game loop and adds: ragdoll flail + hit-reaction + gravity behaviour,
// per-vehicle sound routing, Skate-style push/kick/ollie/trick controls,
// pogo + unicycle modes, and on-foot parkour bail rules.
// No commercial assets, code, animations, textures, meshes or audio are
// used, copied, downloaded or referenced. All sound is synth-hook routing
// onto the repo's own procedural sound engine. Deterministic: no
// Math.random, no wall-clock reads.
import { createRider, createCamera, updateCamera, cycleCamera, TUNING }
  from '../chimera-wave1/breakbones-core/src/breakbones-core.mjs';

export { TUNING, cycleCamera };
const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));

// ---------------------------------------------------------------- vehicles
export const WAVE2_VEHICLES = Object.freeze(
  ['foot', 'skateboard', 'bmx', 'cart', 'car', 'pogo', 'unicycle']);
/** Motor sound exists ONLY for the car/cart. Never skateboard, never bike. */
export const isMotorVehicle = (v) => v === 'car' || v === 'cart';
export const VEHICLE_LABEL = Object.freeze({
  foot: 'PARKOUR', skateboard: 'SKATEBOARD', bmx: 'BMX', cart: 'CAR',
  car: 'CAR', pogo: 'POGO', unicycle: 'UNICYCLE',
});

// ------------------------------------------------------- sound routing law
// One route table decides every continuous + one-shot sound. The synth
// engine only plays what this returns, so a skateboard can never grow a
// motor and a dirt-bike sound can never appear anywhere in the game.
const ROUTES = {
  // wheel-on-pavement rumble + deck pop only. No motor, no chain.
  skateboard: ['wheelPavement', 'pop', 'wind'],
  bmx: ['tire', 'chain', 'wind'],
  foot: ['footstep', 'wind'],
  pogo: ['spring', 'wind'],
  unicycle: ['unicycleWheel', 'wind'],
  cart: ['motor', 'tire', 'wind'],
  car: ['motor', 'tire', 'wind'],
};
export function soundRoute(vehicle, { speed = 0, grounded = true, bailed = false } = {}) {
  const allowed = ROUTES[vehicle] ?? ROUTES.foot;
  const rolling = grounded && !bailed && speed > 0.8;
  const lvl = (name, v) => (allowed.includes(name) ? clamp(v, 0, 1) : 0);
  return {
    vehicle,
    allowed: [...allowed],
    motorAllowed: isMotorVehicle(vehicle),
    // Continuous channel levels 0..1 for the synth engine.
    motor: lvl('motor', bailed ? 0 : 0.25 + speed / 28),
    wheelPavement: lvl('wheelPavement', rolling ? speed / 16 : 0),
    tire: lvl('tire', rolling ? speed / 22 : 0),
    chain: lvl('chain', rolling ? speed / 30 : 0),
    footstep: lvl('footstep', rolling ? speed / 18 : 0),
    spring: lvl('spring', 0), // one-shot driven, see soundEventAllowed
    unicycleWheel: lvl('unicycleWheel', rolling ? speed / 18 : 0),
    wind: lvl('wind', speed / 34),
  };
}
/** One-shot gate: 'pop' skateboard-only, 'motorRev' car-only, etc. */
export function soundEventAllowed(vehicle, event) {
  const allowed = ROUTES[vehicle] ?? ROUTES.foot;
  switch (event) {
    case 'pop': return vehicle === 'skateboard';
    case 'pushTick': return vehicle === 'skateboard' || vehicle === 'foot';
    case 'motorRev': return isMotorVehicle(vehicle);
    case 'springBoing': return vehicle === 'pogo';
    case 'chainClick': return vehicle === 'bmx' || vehicle === 'unicycle';
    case 'footstep': return vehicle === 'foot';
    case 'landThud': case 'boneSnap': case 'whoosh': return true;
    default: return allowed.includes(event);
  }
}

// ------------------------------------------- ragdoll flail / hit / gravity
export function createFlail() {
  return { phase: 0, intensity: 0, hitNode: -1, hitPower: 0, hitDir: { x: 0, y: 1, z: 0 },
           gravity: TUNING.gravity, drag: 0.12, time: 0 };
}
export function registerHit(flail, nodeIndex, impactSpeed, dir = { x: 0, y: 1, z: 0 }) {
  const len = Math.hypot(dir.x, dir.y, dir.z) || 1;
  flail.hitNode = nodeIndex;
  flail.hitPower = clamp(impactSpeed / 18, 0, 1.6);
  flail.hitDir = { x: dir.x / len, y: dir.y / len, z: dir.z / len };
  return flail.hitPower;
}
const FLAIL_NODES = [0, 4, 6, 8, 10, 11, 12]; // head, hands, feet, elbows
/**
 * Per-substep ragdoll behaviour. Gravity softens toward terminal velocity
 * (fast falls stop accelerating instead of rocketing), air drag grows with
 * fall speed, limbs flail harder the faster/less controlled the fall, and
 * a registered hit throws the struck limb (and its neighbours) along the
 * impact direction with a decaying reaction. Muscle tension damps flail:
 * stiff body = controlled, limp body = full Hall of Meat windmill.
 */
export function stepFlail(flail, dt, { bailed = true, vy = 0, speed = 0, muscle = 0.85 } = {}) {
  flail.time += dt;
  const fall = clamp(-vy / 52, 0, 1); // 0..1 toward terminal
  flail.gravity = bailed ? TUNING.gravity * (1 - 0.72 * fall * fall) : TUNING.gravity;
  flail.drag = 0.08 + 0.55 * fall * fall;
  const target = bailed ? clamp(speed / 22, 0, 1) * (1.15 - 0.75 * clamp(muscle, 0, 1)) : 0;
  flail.intensity += (target - flail.intensity) * Math.min(1, dt * 3.5);
  flail.phase += dt * (5.5 + speed * 0.55);
  flail.hitPower = Math.max(0, flail.hitPower - dt * 2.6);
  const limbAccel = new Array(13).fill(null).map(() => ({ x: 0, y: 0, z: 0 }));
  if (bailed && flail.intensity > 0.01) {
    for (const idx of FLAIL_NODES) {
      const a = flail.phase + idx * 1.7;
      const amp = 26 * flail.intensity * (idx === 0 ? 0.35 : 1);
      limbAccel[idx] = { x: Math.sin(a) * amp, y: Math.sin(a * 1.31 + 1.2) * amp * 0.55,
                         z: Math.cos(a * 0.87) * amp };
    }
  }
  if (flail.hitPower > 0.01 && flail.hitNode >= 0) {
    const kick = 90 * flail.hitPower;
    for (const idx of [flail.hitNode, flail.hitNode - 1, flail.hitNode + 1]) {
      if (idx < 0 || idx > 12) continue;
      const s = idx === flail.hitNode ? 1 : 0.45;
      limbAccel[idx].x += flail.hitDir.x * kick * s;
      limbAccel[idx].y += Math.abs(flail.hitDir.y) * kick * 0.7 * s;
      limbAccel[idx].z += flail.hitDir.z * kick * s;
    }
  }
  return { gravity: flail.gravity, drag: flail.drag, intensity: flail.intensity, limbAccel };
}

// ------------------------------------------------- skate push/kick/tricks
export const SKATE_TRICKS = Object.freeze({
  kickflip: { name: 'Kickflip', points: 250, flipAxis: 'roll', turns: 1 },
  heelflip: { name: 'Heelflip', points: 250, flipAxis: 'roll', turns: -1 },
  shoveit: { name: 'Pop Shove-It', points: 200, flipAxis: 'yaw', turns: 1 },
  ollie: { name: 'Ollie', points: 100, flipAxis: 'pitch', turns: 0 },
});
export function createSkate() {
  return { charge: 0, charging: false, pushTimer: 0, boardFlip: 0, boardSpin: 0,
           trick: null, trickTimer: 0, combo: [], comboPoints: 0, banked: 0, prevChargeHeld: false };
}
/**
 * Skate-style control state machine. Hold charge to crouch (ollie charge),
 * release to pop; kick buttons pop a named flip trick; push strokes are
 * cooldown-gated impulses. Returns events for physics/sound/HUD to consume:
 * {type:'push'|'pop'|'trick'|'land', ...}. Pure: caller applies impulses.
 */
export function stepSkate(sk, dt, input = {}) {
  const events = [];
  const grounded = !!input.grounded;
  sk.pushTimer = Math.max(0, sk.pushTimer - dt);
  sk.trickTimer = Math.max(0, sk.trickTimer - dt);
  if (sk.trickTimer === 0) sk.trick = null;
  // Board flip animation value decays back to flat after a trick.
  sk.boardFlip *= Math.max(0, 1 - 3.2 * dt);
  sk.boardSpin *= Math.max(0, 1 - 3.2 * dt);

  if (input.push && grounded && sk.pushTimer <= 0) {
    sk.pushTimer = TUNING.pushCooldown;
    events.push({ type: 'push', dv: 1.75 * Math.pow(Math.max(0, 1 - (input.speed ?? 0) / 8.5), 0.6) });
  }
  const held = !!input.chargeHeld;
  if (held && grounded) {
    sk.charging = true;
    sk.charge = clamp(sk.charge + dt / TUNING.ollieChargeTime, 0, 1);
  }
  if (!held && sk.prevChargeHeld && sk.charging && grounded) {
    const vy = 5.4 + 4.6 * sk.charge; // crouch-charge pop, game gravity 25
    events.push({ type: 'pop', vy, charge: sk.charge, trick: 'ollie' });
    sk.combo.push('Ollie'); sk.comboPoints += 100 + Math.round(100 * sk.charge);
    sk.trick = 'Ollie'; sk.trickTimer = 1.1;
    sk.charging = false; sk.charge = 0;
  }
  if (!grounded) { sk.charging = false; sk.charge = 0; }
  sk.prevChargeHeld = held;

  if (input.kick && SKATE_TRICKS[input.kick]) {
    const t = SKATE_TRICKS[input.kick];
    if (grounded) events.push({ type: 'pop', vy: 6.6, charge: 0.5, trick: input.kick });
    if (t.flipAxis === 'roll') sk.boardFlip = t.turns * Math.PI * 2;
    if (t.flipAxis === 'yaw') sk.boardSpin = t.turns * Math.PI;
    sk.combo.push(t.name); sk.comboPoints += t.points;
    sk.trick = t.name; sk.trickTimer = 1.2;
    events.push({ type: 'trick', trick: input.kick, name: t.name, points: t.points });
  }
  if (input.landed && sk.comboPoints > 0) {
    const banked = Math.round(sk.comboPoints * (1 + 0.5 * Math.max(0, sk.combo.length - 1)));
    sk.banked += banked;
    events.push({ type: 'land', banked, combo: [...sk.combo] });
    sk.combo = []; sk.comboPoints = 0;
  }
  if (input.bailed) { sk.combo = []; sk.comboPoints = 0; sk.trick = null; }
  return events;
}

// ------------------------------------------------------------------- pogo
export function createPogo() {
  return { pos: { x: 0, y: 0, z: 0 }, vel: { x: 0, y: 0, z: 0 }, heading: 0,
           compression: 0, grounded: true, charge: 0, lean: 0, bounces: 0, prevChargeHeld: false };
}
/** Pogo: spring compression on landing, hold-to-charge bigger bounce,
 *  steer/lean in the air, over-lean on landing = bail. Caller owns pos sync. */
export function stepPogo(p, dt, input = {}, env = {}) {
  const events = [];
  const groundY = env.groundY ?? 0;
  p.heading -= (input.steer ?? 0) * 2.2 * dt;
  p.lean = clamp(p.lean + ((input.steer ?? 0) * 1.6 - p.lean * 2.2) * dt, -1.2, 1.2);
  const fwd = { x: -Math.sin(p.heading), z: -Math.cos(p.heading) };
  if (input.chargeHeld && p.grounded) p.charge = clamp(p.charge + dt / 0.6, 0, 1);
  const released = !input.chargeHeld && p.prevChargeHeld;
  p.prevChargeHeld = !!input.chargeHeld;

  if (p.grounded) {
    p.compression = clamp(p.compression + dt * 6, 0, 1);
    const wantBounce = released || (input.forward ?? 0) > 0.1 || p.bounces === 0;
    if (p.compression >= 0.55 && wantBounce) {
      const power = 6.4 + 6.2 * p.charge + Math.max(0, input.forward ?? 0) * 1.6;
      p.vel.y = power;
      const drive = 2.2 + Math.max(0, input.forward ?? 0) * 5.2;
      p.vel.x = fwd.x * drive; p.vel.z = fwd.z * drive;
      p.grounded = false; p.bounces++; p.charge = 0;
      events.push({ type: 'springBoing', power });
    } else if (p.compression >= 1 && !wantBounce) {
      p.vel.x *= Math.max(0, 1 - 4 * dt); p.vel.z *= Math.max(0, 1 - 4 * dt);
    }
    p.pos.y = groundY;
  } else {
    p.compression = Math.max(0, p.compression - dt * 5);
    p.vel.y += TUNING.gravity * dt;
    // Air lean nudges travel direction, pogo-style.
    p.vel.x += fwd.x * (input.forward ?? 0) * 3.2 * dt;
    p.vel.z += fwd.z * (input.forward ?? 0) * 3.2 * dt;
    p.pos.x += p.vel.x * dt; p.pos.y += p.vel.y * dt; p.pos.z += p.vel.z * dt;
    if (p.pos.y <= groundY && p.vel.y < 0) {
      p.pos.y = groundY;
      if (Math.abs(p.lean) > 0.95) { events.push({ type: 'bail', reason: 'pogo-lean' }); }
      else {
        p.grounded = true; p.compression = 0.25; p.vel.y = 0;
        events.push({ type: 'land', impact: 6 });
      }
    }
  }
  if (p.grounded) { p.pos.x += p.vel.x * dt; p.pos.z += p.vel.z * dt; }
  return events;
}

// --------------------------------------------------------------- unicycle
export function createUnicycle() {
  return { pos: { x: 0, y: 0, z: 0 }, vel: { x: 0, y: 0, z: 0 }, heading: 0,
           speed: 0, balance: 0.12, balanceVel: 0, grounded: true, wheelSpin: 0, pedal: 0 };
}
/** Unicycle: inverted-pendulum balance the player constantly corrects with
 *  steer input, pedal drive, hop on jump, balance past the limit = bail. */
export function stepUnicycle(u, dt, input = {}, env = {}) {
  const events = [];
  const groundY = env.groundY ?? 0;
  const pedal = input.forward ?? 0;
  u.speed = clamp(u.speed + pedal * 5.5 * dt - u.speed * 0.35 * dt, -3, 9.5);
  u.heading -= (input.steer ?? 0) * (1.1 + Math.abs(u.speed) * 0.12) * dt;
  // Pendulum: gravity pulls balance over, steer corrects, speed stabilises.
  const stability = 1 - clamp(Math.abs(u.speed) / 14, 0, 0.55);
  u.balanceVel += (Math.sin(u.balance) * 3.4 * stability
    - (input.steer ?? 0) * 4.6 - u.balanceVel * 0.9) * dt;
  u.balance += u.balanceVel * dt;
  if (Math.abs(u.balance) > 0.85) {
    events.push({ type: 'bail', reason: 'unicycle-balance' });
    u.balance = clamp(u.balance, -0.85, 0.85); u.balanceVel = 0;
  }
  const fwd = { x: -Math.sin(u.heading), z: -Math.cos(u.heading) };
  if (input.jump && u.grounded) {
    u.vel.y = 6.8; u.grounded = false;
    events.push({ type: 'hop' });
  }
  if (!u.grounded) {
    u.vel.y += TUNING.gravity * dt;
    u.pos.y += u.vel.y * dt;
    if (u.pos.y <= groundY && u.vel.y < 0) {
      u.pos.y = groundY; u.vel.y = 0; u.grounded = true;
      u.balance += (u.speed > 4 ? 0.22 : 0.1); // landing wobble to correct
      events.push({ type: 'land', impact: 5 });
    }
  } else u.pos.y = groundY;
  u.vel.x = fwd.x * u.speed; u.vel.z = fwd.z * u.speed;
  u.pos.x += u.vel.x * dt; u.pos.z += u.vel.z * dt;
  u.wheelSpin += (u.speed / 0.34) * dt;
  u.pedal += (u.speed / 0.34) * dt;
  return events;
}

// ------------------------------------------------------------ parkour bail
/** On-foot landing law: clean land, sprint/roll save, or Hall-of-Meat bail. */
export function evaluateParkourLanding({ fallSpeed = 0, speed = 0, roll = false, sprint = false } = {}) {
  if (fallSpeed > 16) return { action: 'bail', reason: 'parkour-fall', severity: 1 };
  if (fallSpeed > 11) {
    return (roll || sprint)
      ? { action: 'roll', reason: 'breakfall-roll', severity: 0.4 }
      : { action: 'bail', reason: 'parkour-hard-landing', severity: 0.75 };
  }
  if (fallSpeed > 8.5 && speed < 1.5 && !roll) return { action: 'stumble', reason: 'dead-drop', severity: 0.3 };
  return { action: 'land', reason: 'clean', severity: 0 };
}
/** Wall-kick: airborne + jump + wall close ahead = kick off it, keep flow. */
export function parkourWallKick({ airborne, jumpPressed, wallDist = Infinity, heading = 0 } = {}) {
  if (!airborne || !jumpPressed || wallDist > 1.1) return null;
  return { impulse: { x: Math.sin(heading) * 5.5, y: 7.2, z: Math.cos(heading) * 5.5 },
           name: 'Wall Kick', points: 150 };
}

// ------------------------------------------- session: loop/HUD/camera wire
export function createWave2Session() {
  return { rider: createRider(), camera: createCamera('follow'), skate: createSkate(),
           flail: createFlail(), time: 0, lastTrick: '', comboPoints: 0 };
}
/**
 * One call per real game frame from GameCanvas. Feeds the live ragdoll
 * snapshot through the Wave 1 rider/camera (bail-cam orbit + speed FOV),
 * the sound-route law, and builds the HUD snapshot. Physics itself stays
 * in RagdollPhysics; this is the wiring layer that makes Wave 1 live.
 */
export function stepWave2Session(s, dt, snap, input = {}) {
  s.time += dt;
  const r = s.rider;
  r.pos.x = snap.pos.x; r.pos.y = snap.pos.y; r.pos.z = snap.pos.z;
  r.vel.x = snap.vel.x; r.vel.y = snap.vel.y; r.vel.z = snap.vel.z;
  r.yaw = Math.atan2(-Math.cos(snap.heading), -Math.sin(snap.heading));
  r.state = snap.bailed ? 'bail' : snap.grounded ? 'ground' : 'air';
  r.grounded = !!snap.grounded;
  if (input.cycleCamera) cycleCamera(s.camera);
  const cam = updateCamera(s.camera, r, dt);
  const route = soundRoute(snap.vehicle, { speed: snap.speed, grounded: snap.grounded, bailed: snap.bailed });
  const hud = {
    vehicle: snap.vehicle,
    label: VEHICLE_LABEL[snap.vehicle] ?? snap.vehicle.toUpperCase(),
    cameraMode: cam.mode,
    fov: Math.round(cam.fov),
    trick: snap.trick ?? s.skate.trick ?? '',
    combo: [...s.skate.combo],
    comboPoints: s.skate.comboPoints,
    banked: s.skate.banked,
    ollieCharge: s.skate.charge,
    balance: snap.balance ?? 0,
    compression: snap.compression ?? 0,
    sound: route.allowed.join('+'),
    motorAllowed: route.motorAllowed,
  };
  return { hud, camera: cam, sound: route };
}
