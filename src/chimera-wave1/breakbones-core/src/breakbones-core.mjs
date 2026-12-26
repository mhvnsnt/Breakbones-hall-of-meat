// Breakbones staging core — ORIGINAL code by Muse Fringe, 2026-12-26.
// Skate/BMX physics, camera, scoring and bail ("Hall of Meat" theme naming
// only, owner's universe). No commercial assets, code, animations, textures,
// meshes or audio are used, copied or referenced by this module.
// Deterministic fixed-step friendly: no Math.random, no wall-clock reads.

export const TUNING = Object.freeze({
  gravity: -22,            // gamey gravity, m/s^2
  pushAccel: 7.5,          // m/s^2 while pushing on ground
  pushCooldown: 0.45,      // s between push impulses
  maxPushSpeed: 11,        // m/s cap from pushing alone
  groundFriction: 0.35,    // 1/s exponential-ish drag on ground
  airDrag: 0.02,
  brakeDecel: 9,
  steerRate: 2.4,          // rad/s on ground at full steer
  airSteerRate: 0.7,
  ollieBaseVy: 5.2,        // m/s vertical pop, uncharged
  ollieChargeVy: 4.4,      // extra m/s at full charge
  ollieChargeTime: 0.55,   // s to full charge
  ollieForwardBoost: 0.6,
  grindSnapDist: 0.65,     // m horizontal snap radius to a rail
  grindSnapHeight: 0.55,   // m vertical window around rail height
  grindFriction: 0.12,
  grindPointsPerMeter: 90,
  manualPointsPerMeter: 55,
  manualMinSpeed: 2.5,
  balanceDrift: 0.55,      // balance meter drift rate while grinding/manual
  balanceCorrect: 2.6,     // player correction rate
  balanceLimit: 1,         // |balance| beyond this = bail
  landingRollLimit: 1.05,  // rad of roll tolerated on landing
  landingPitchLimit: 0.95, // rad of pitch tolerated on landing
  spinPointsPer180: 150,
  flipPointsPer360: 400,
  bailSettleSpeed: 0.4,
});

const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
const wrapAngle = (a) => {
  while (a > Math.PI) a -= Math.PI * 2;
  while (a < -Math.PI) a += Math.PI * 2;
  return a;
};
export const forwardOf = (yaw) => ({ x: Math.cos(yaw), z: Math.sin(yaw) });

export function createRider(opts = {}) {
  return {
    pos: { x: opts.x ?? 0, y: opts.y ?? 0, z: opts.z ?? 0 },
    vel: { x: opts.vx ?? 0, y: opts.vy ?? 0, z: opts.vz ?? 0 },
    yaw: opts.yaw ?? 0, pitch: 0, roll: 0,
    state: 'ground', // ground | air | grind | manual | bail | settled
    grounded: true,
    ollieCharge: 0, charging: false,
    pushTimer: 0,
    airTime: 0, airYawTotal: 0, airPitchTotal: 0,
    balance: 0, balanceDir: 1,
    grindRail: null, grindT: 0,
    combo: [], comboPoints: 0, comboMultiplier: 1,
    bankedScore: 0, bailScore: 0, bailBreakdown: null,
    events: [], time: 0,
  };
}

export function createRail(id, a, b) {
  const dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2];
  const length = Math.hypot(dx, dy, dz);
  return { id, a: { x: a[0], y: a[1], z: a[2] }, b: { x: b[0], y: b[1], z: b[2] },
           dir: { x: dx / length, y: dy / length, z: dz / length }, length };
}

const speed2d = (r) => Math.hypot(r.vel.x, r.vel.z);
export const riderSpeed = speed2d;

function addTrick(r, name, points) {
  r.combo.push({ name, points: Math.round(points) });
  r.comboPoints += Math.round(points);
  r.comboMultiplier = 1 + 0.5 * Math.max(0, r.combo.length - 1);
  r.events.push({ t: r.time, type: 'trick', name, points: Math.round(points) });
}

export function chargeOllie(r, dt) {
  if (r.state === 'bail' || r.state === 'settled') return 0;
  r.charging = true;
  r.ollieCharge = clamp(r.ollieCharge + dt / TUNING.ollieChargeTime, 0, 1);
  return r.ollieCharge;
}

export function releaseOllie(r) {
  if (!r.charging || !(r.grounded || r.state === 'grind' || r.state === 'manual')) return false;
  const f = forwardOf(r.yaw);
  r.vel.y = TUNING.ollieBaseVy + TUNING.ollieChargeVy * r.ollieCharge;
  r.vel.x += f.x * TUNING.ollieForwardBoost;
  r.vel.z += f.z * TUNING.ollieForwardBoost;
  const from = r.state;
  r.state = 'air'; r.grounded = false; r.grindRail = null;
  r.airTime = 0; r.airYawTotal = 0; r.airPitchTotal = 0; r.balance = 0;
  addTrick(r, from === 'grind' ? 'Grind Exit Ollie' : 'Ollie', 50 + 100 * r.ollieCharge);
  r.charging = false; r.ollieCharge = 0;
  r.events.push({ t: r.time, type: 'ollie', from });
  return true;
}

// Original Hall-of-Meat bail scoring. Multipliers are invented for this
// module: impact + airtime + rotation base, scaled by combo depth and
// airtime, plus half the unbanked combo converted to meat points.
export function computeBailScore({ impactSpeed, airTime, rotationDeg, comboCount, comboPoints }) {
  const base = Math.round(impactSpeed * 120 + airTime * 250 + rotationDeg * 2);
  const multiplier = 1 + 0.5 * comboCount + 0.25 * Math.min(airTime, 3);
  const comboConversion = Math.round(comboPoints * 0.5);
  const total = Math.round(base * multiplier) + comboConversion;
  return { base, multiplier: Number(multiplier.toFixed(3)), comboConversion, total,
           impactSpeed: Number(impactSpeed.toFixed(3)), airTime: Number(airTime.toFixed(3)),
           rotationDeg: Math.round(rotationDeg), comboCount };
}

export function triggerBail(r, reason) {
  if (r.state === 'bail' || r.state === 'settled') return null;
  const impactSpeed = Math.abs(Math.min(0, r.vel.y)) + speed2d(r) * 0.5;
  const rotationDeg = (Math.abs(r.airYawTotal) + Math.abs(r.airPitchTotal)) * 180 / Math.PI;
  r.bailBreakdown = computeBailScore({ impactSpeed, airTime: r.airTime, rotationDeg,
    comboCount: r.combo.length, comboPoints: r.comboPoints });
  r.bailScore = r.bailBreakdown.total;
  r.state = 'bail'; r.grounded = false; r.grindRail = null; r.charging = false;
  r.events.push({ t: r.time, type: 'bail', reason, score: r.bailScore });
  return r.bailBreakdown;
}

function bankCombo(r) {
  if (r.comboPoints <= 0) return 0;
  const banked = Math.round(r.comboPoints * r.comboMultiplier);
  r.bankedScore += banked;
  r.events.push({ t: r.time, type: 'bank', points: banked, multiplier: r.comboMultiplier });
  r.combo = []; r.comboPoints = 0; r.comboMultiplier = 1;
  return banked;
}

function nearestRailPoint(rail, p) {
  const t = clamp((p.x - rail.a.x) * rail.dir.x + (p.y - rail.a.y) * rail.dir.y +
                  (p.z - rail.a.z) * rail.dir.z, 0, rail.length);
  const point = { x: rail.a.x + rail.dir.x * t, y: rail.a.y + rail.dir.y * t,
                  z: rail.a.z + rail.dir.z * t };
  return { t, point, distXZ: Math.hypot(p.x - point.x, p.z - point.z) };
}

function tryStartGrind(r, rails) {
  for (const rail of rails) {
    const { t, point, distXZ } = nearestRailPoint(rail, r.pos);
    if (distXZ <= TUNING.grindSnapDist && Math.abs(r.pos.y - point.y) <= TUNING.grindSnapHeight
        && r.vel.y <= 2.5 && t > 0.05 && t < rail.length - 0.05) {
      r.state = 'grind'; r.grounded = false; r.grindRail = rail; r.grindT = t;
      r.pos.x = point.x; r.pos.y = point.y; r.pos.z = point.z;
      r.yaw = Math.atan2(rail.dir.z, rail.dir.x);
      const along = Math.max(speed2d(r), 3);
      r.vel.x = rail.dir.x * along; r.vel.z = rail.dir.z * along; r.vel.y = 0;
      r.balance = 0; r.balanceDir = (r.combo.length % 2 === 0) ? 1 : -1;
      r.roll = 0; r.pitch = 0;
      addTrick(r, `Grind ${rail.id}`, 100);
      r.events.push({ t: r.time, type: 'grind-start', rail: rail.id });
      return true;
    }
  }
  return false;
}

// input: { push, steer(-1..1), brake, chargeOllie, releaseOllie, grind,
//          manual, balance(-1..1), spin(-1..1), flip(-1..1), roll(-1..1), bail }
// world: { rails: [], groundHeight: (x,z)=>y }
export function stepRider(r, dt, input = {}, world = {}) {
  const rails = world.rails ?? [];
  const groundY = (world.groundHeight ?? (() => 0))(r.pos.x, r.pos.z);
  r.time += dt;
  r.pushTimer = Math.max(0, r.pushTimer - dt);

  if (input.bail) triggerBail(r, 'manual-bail');

  if (r.state === 'bail') {
    r.vel.y += TUNING.gravity * dt;
    r.pos.x += r.vel.x * dt; r.pos.y += r.vel.y * dt; r.pos.z += r.vel.z * dt;
    r.pitch += 6 * dt; r.roll += 4.5 * dt; // tumble
    if (r.pos.y <= groundY) {
      r.pos.y = groundY; r.vel.y = 0;
      const damp = Math.max(0, 1 - 3.2 * dt);
      r.vel.x *= damp; r.vel.z *= damp;
      if (speed2d(r) < TUNING.bailSettleSpeed) {
        r.state = 'settled';
        r.events.push({ t: r.time, type: 'settled', bailScore: r.bailScore });
      }
    }
    return r;
  }
  if (r.state === 'settled') return r;

  if (input.chargeOllie) chargeOllie(r, dt);
  if (input.releaseOllie) releaseOllie(r);

  if (r.state === 'grind' && r.grindRail) {
    const rail = r.grindRail;
    const along = Math.max(0, speed2d(r) * (1 - TUNING.grindFriction * dt));
    r.vel.x = rail.dir.x * along; r.vel.z = rail.dir.z * along; r.vel.y = rail.dir.y * along;
    const step = along * dt;
    r.grindT += step;
    r.pos.x = rail.a.x + rail.dir.x * r.grindT;
    r.pos.y = rail.a.y + rail.dir.y * r.grindT;
    r.pos.z = rail.a.z + rail.dir.z * r.grindT;
    r.comboPoints += Math.round(step * TUNING.grindPointsPerMeter);
    r.balance += (r.balanceDir * TUNING.balanceDrift + (input.balance ?? 0) * TUNING.balanceCorrect) * dt;
    if (Math.abs(r.balance) > TUNING.balanceLimit) { triggerBail(r, 'grind-balance'); return r; }
    if (r.grindT >= rail.length - 0.02) {
      r.state = 'air'; r.grindRail = null; r.airTime = 0; r.airYawTotal = 0; r.airPitchTotal = 0;
      r.vel.y = 0; r.events.push({ t: r.time, type: 'grind-end', rail: rail.id });
    }
    return r;
  }

  if (r.state === 'air') {
    r.airTime += dt;
    const spinRate = (input.spin ?? 0) * 5.2, flipRate = (input.flip ?? 0) * 4.6;
    r.yaw = wrapAngle(r.yaw + ((input.steer ?? 0) * TUNING.airSteerRate + spinRate) * dt);
    r.airYawTotal += spinRate * dt;
    r.pitch = wrapAngle(r.pitch + flipRate * dt);
    r.airPitchTotal += flipRate * dt;
    r.roll = wrapAngle(r.roll + (input.roll ?? 0) * 4.2 * dt);
    r.vel.y += TUNING.gravity * dt;
    const drag = Math.max(0, 1 - TUNING.airDrag * dt);
    r.vel.x *= drag; r.vel.z *= drag;
    r.pos.x += r.vel.x * dt; r.pos.y += r.vel.y * dt; r.pos.z += r.vel.z * dt;

    if (input.grind && tryStartGrind(r, rails)) return r;

    if (r.pos.y <= groundY && r.vel.y < 0) {
      r.pos.y = groundY;
      const badRoll = Math.abs(wrapAngle(r.roll)) > TUNING.landingRollLimit;
      const badPitch = Math.abs(wrapAngle(r.pitch)) > TUNING.landingPitchLimit;
      if (badRoll || badPitch) { triggerBail(r, badRoll ? 'landing-roll' : 'landing-pitch'); return r; }
      const spinDeg = Math.abs(r.airYawTotal) * 180 / Math.PI;
      const flipDeg = Math.abs(r.airPitchTotal) * 180 / Math.PI;
      if (spinDeg >= 150) addTrick(r, `${Math.round(spinDeg / 180) * 180} Spin`, (spinDeg / 180) * TUNING.spinPointsPer180);
      if (flipDeg >= 300) addTrick(r, 'Flip', (flipDeg / 360) * TUNING.flipPointsPer360);
      r.state = 'ground'; r.grounded = true; r.vel.y = 0; r.roll = 0; r.pitch = 0;
      r.events.push({ t: r.time, type: 'land', airTime: Number(r.airTime.toFixed(3)) });
      bankCombo(r);
      r.airTime = 0;
    }
    return r;
  }

  // ground / manual
  const wantManual = !!input.manual && speed2d(r) >= TUNING.manualMinSpeed;
  if (wantManual && r.state !== 'manual') {
    r.state = 'manual'; r.balance = 0; r.balanceDir = 1;
    addTrick(r, 'Manual', 75);
  } else if (!wantManual && r.state === 'manual') {
    r.state = 'ground'; r.pitch = 0; bankCombo(r);
  }

  r.yaw = wrapAngle(r.yaw + (input.steer ?? 0) * TUNING.steerRate * dt *
                    clamp(speed2d(r) / 6, 0.25, 1));
  const f = forwardOf(r.yaw);
  let along = r.vel.x * f.x + r.vel.z * f.z;
  const lateral = -r.vel.x * f.z + r.vel.z * f.x;

  if (input.push && r.pushTimer <= 0 && r.state === 'ground') {
    along = Math.min(TUNING.maxPushSpeed, along + TUNING.pushAccel * TUNING.pushCooldown);
    r.pushTimer = TUNING.pushCooldown;
    r.events.push({ t: r.time, type: 'push', speed: Number(along.toFixed(3)) });
  }
  if (input.brake) along = Math.max(0, along - TUNING.brakeDecel * dt);
  along *= Math.max(0, 1 - TUNING.groundFriction * dt * 0.25);
  const grip = Math.max(0, 1 - 10 * dt); // wheels grip: kill lateral slide fast
  r.vel.x = f.x * along - f.z * lateral * grip;
  r.vel.z = f.z * along + f.x * lateral * grip;
  r.vel.y = 0;
  r.pos.x += r.vel.x * dt; r.pos.z += r.vel.z * dt; r.pos.y = groundY;
  r.grounded = true;

  if (r.state === 'manual') {
    r.pitch = -0.38;
    r.comboPoints += Math.round(speed2d(r) * dt * TUNING.manualPointsPerMeter);
    r.balance += (r.balanceDir * TUNING.balanceDrift + (input.balance ?? 0) * TUNING.balanceCorrect) * dt;
    if (Math.abs(r.balance) > TUNING.balanceLimit) triggerBail(r, 'manual-balance');
  }
  return r;
}

// ---- Camera -------------------------------------------------------------
export const CAMERA_MODES = ['follow', 'low-chase', 'orbit', 'bail-cam'];
export function createCamera(mode = 'follow') {
  return { mode, pos: { x: -6, y: 3, z: 0 }, lookAt: { x: 0, y: 1, z: 0 }, fov: 62, orbitAngle: 0 };
}
export function cycleCamera(cam) {
  cam.mode = CAMERA_MODES[(CAMERA_MODES.indexOf(cam.mode) + 1) % CAMERA_MODES.length];
  return cam.mode;
}
export function updateCamera(cam, r, dt) {
  const f = forwardOf(r.yaw);
  const speed = speed2d(r);
  let desired, look, fov = 62 + clamp(speed - 6, 0, 8) * 1.6; // speed FOV kick
  if (cam.mode === 'low-chase') {
    desired = { x: r.pos.x - f.x * 4.2, y: r.pos.y + 1.1, z: r.pos.z - f.z * 4.2 };
    look = { x: r.pos.x + f.x * 3, y: r.pos.y + 0.8, z: r.pos.z + f.z * 3 };
  } else if (cam.mode === 'orbit') {
    cam.orbitAngle += dt * 0.5;
    desired = { x: r.pos.x + Math.cos(cam.orbitAngle) * 7, y: r.pos.y + 3.2,
                z: r.pos.z + Math.sin(cam.orbitAngle) * 7 };
    look = { x: r.pos.x, y: r.pos.y + 1, z: r.pos.z };
  } else if (cam.mode === 'bail-cam' || r.state === 'bail') {
    cam.orbitAngle += dt * 0.9;
    const dist = 6 + clamp(speed, 0, 10) * 0.5;
    desired = { x: r.pos.x + Math.cos(cam.orbitAngle) * dist, y: r.pos.y + 2.6,
                z: r.pos.z + Math.sin(cam.orbitAngle) * dist };
    look = { x: r.pos.x, y: r.pos.y + 0.6, z: r.pos.z };
    fov = 58;
  } else { // follow
    desired = { x: r.pos.x - f.x * 6.5, y: r.pos.y + 2.8, z: r.pos.z - f.z * 6.5 };
    look = { x: r.pos.x + f.x * 2, y: r.pos.y + 1.1, z: r.pos.z + f.z * 2 };
  }
  const k = 1 - Math.exp(-6 * dt); // frame-rate independent smoothing
  for (const axis of ['x', 'y', 'z']) {
    cam.pos[axis] += (desired[axis] - cam.pos[axis]) * k;
    cam.lookAt[axis] += (look[axis] - cam.lookAt[axis]) * k;
  }
  cam.fov += (fov - cam.fov) * k;
  return cam;
}
