// M-Endorphin chimera prototype — active-ragdoll core.
//
// Original MIT-licensed code written for this project. No proprietary
// GTA / Euphoria / WWE 2K / Endorphin code or assets are used.
//
// Model: a humanoid is a set of verlet particles (joints) joined by
// distance constraints (bones + torso braces). "Motors" are positional
// springs that pull joints toward a target pose — strong while a
// character is running or standing, loosened when they bail / yield,
// so contact outcomes are produced by momentum and constraint solving,
// not by a canned animation clip.
//
// Collisions are capsule-vs-capsule between the two bodies' segments
// plus a ground plane with friction. Positional correction in verlet
// integration implicitly transfers velocity, which is what knocks the
// defender down.

export const JOINTS = [
  'pelvis', 'chest', 'head',
  'shL', 'elL', 'haL', 'shR', 'elR', 'haR',
  'hipL', 'kneeL', 'footL', 'hipR', 'kneeR', 'footR',
];

// Standing pose in character-local space: x = forward, y = up, z = left.
// Origin at the pelvis.
export const STAND = {
  pelvis: [0, 0, 0], chest: [0, 0.50, 0], head: [0.01, 0.80, 0],
  shL: [0, 0.44, 0.21], elL: [-0.02, 0.16, 0.26], haL: [0.04, -0.10, 0.27],
  shR: [0, 0.44, -0.21], elR: [-0.02, 0.16, -0.26], haR: [0.04, -0.10, -0.27],
  hipL: [0, -0.06, 0.11], kneeL: [0.01, -0.50, 0.12], footL: [0.05, -0.92, 0.12],
  hipR: [0, -0.06, -0.11], kneeR: [0.01, -0.50, -0.12], footR: [0.05, -0.92, -0.12],
};

const PARTICLE_RADIUS = {
  pelvis: 0.16, chest: 0.16, head: 0.13,
  shL: 0.09, elL: 0.07, haL: 0.07, shR: 0.09, elR: 0.07, haR: 0.07,
  hipL: 0.09, kneeL: 0.07, footL: 0.07, hipR: 0.09, kneeR: 0.07, footR: 0.07,
};
const PARTICLE_MASS = {
  pelvis: 3.2, chest: 3.0, head: 1.1,
  shL: 0.8, elL: 0.55, haL: 0.4, shR: 0.8, elR: 0.55, haR: 0.4,
  hipL: 1.0, kneeL: 0.7, footL: 0.5, hipR: 1.0, kneeR: 0.7, footR: 0.5,
};

// [jointA, jointB, stiffness] — bones are stiff, torso braces slightly soft.
const CONSTRAINTS = [
  ['pelvis', 'chest', 1], ['chest', 'head', 1],
  ['chest', 'shL', 1], ['chest', 'shR', 1], ['shL', 'shR', 1],
  ['shL', 'elL', 1], ['elL', 'haL', 1], ['shR', 'elR', 1], ['elR', 'haR', 1],
  ['pelvis', 'hipL', 1], ['pelvis', 'hipR', 1], ['hipL', 'hipR', 1],
  ['hipL', 'kneeL', 1], ['kneeL', 'footL', 1],
  ['hipR', 'kneeR', 1], ['kneeR', 'footR', 1],
  ['pelvis', 'shL', 0.65], ['pelvis', 'shR', 0.65],
  ['chest', 'hipL', 0.65], ['chest', 'hipR', 0.65],
  ['head', 'shL', 0.4], ['head', 'shR', 0.4],
];

// Capsule segments used for body-vs-body collision: [jointA, jointB, radius]
export const COLLISION_SEGMENTS = [
  ['pelvis', 'chest', 0.19], ['chest', 'head', 0.10], ['shL', 'shR', 0.10],
  ['shL', 'elL', 0.06], ['elL', 'haL', 0.05],
  ['shR', 'elR', 0.06], ['elR', 'haR', 0.05],
  ['hipL', 'kneeL', 0.095], ['kneeL', 'footL', 0.075],
  ['hipR', 'kneeR', 0.095], ['kneeR', 'footR', 0.075],
  ['hipL', 'hipR', 0.11],
];

const sub = (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const add = (a, b) => [a[0] + b[0], a[1] + b[1], a[2] + b[2]];
const scale = (a, s) => [a[0] * s, a[1] * s, a[2] * s];
const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const len = (a) => Math.hypot(a[0], a[1], a[2]) || 1e-9;

export class Ragdoll {
  // place(localPose, root, pitch, facing) -> world positions, supplied by caller.
  constructor(worldPose, massScale = 1) {
    this.p = {}; this.prev = {}; this.invMass = {}; this.radius = {};
    for (const j of JOINTS) {
      this.p[j] = [...worldPose[j]];
      this.prev[j] = [...worldPose[j]];
      this.invMass[j] = 1 / (PARTICLE_MASS[j] * massScale);
      this.radius[j] = PARTICLE_RADIUS[j];
    }
    this.constraints = CONSTRAINTS.map(([a, b, stiff]) => ({
      a, b, stiff, rest: len(sub(STAND[a], STAND[b])),
    }));
    this.targets = null;      // world-space pose targets for motors
    this.motorK = {};         // per-joint motor strength (at 60 Hz reference)
    for (const j of JOINTS) this.motorK[j] = 0;
  }

  setVelocity(v, dt) {
    for (const j of JOINTS) this.prev[j] = sub(this.p[j], scale(v, dt));
  }

  integrate(dt, gravity) {
    // extra damping low to the ground: rolling resistance on the mat
    const damp = this.p.pelvis[1] < 0.55 ? 0.9982 : 0.999;
    for (const j of JOINTS) {
      const p = this.p[j], prev = this.prev[j];
      let vx = (p[0] - prev[0]) * damp;
      let vy = (p[1] - prev[1]) * damp;
      let vz = (p[2] - prev[2]) * damp;
      const maxStep = 5.2 * dt; // speed cap: keeps contact impulses sane
      const stepLen = Math.hypot(vx, vy, vz);
      if (stepLen > maxStep) {
        const s = maxStep / stepLen;
        vx *= s; vy *= s; vz *= s;
      }
      prev[0] = p[0]; prev[1] = p[1]; prev[2] = p[2];
      p[0] += vx; p[1] += vy + gravity * dt * dt; p[2] += vz;
    }
  }

  applyMotors(dt) {
    if (!this.targets) return;
    for (const j of JOINTS) {
      const k60 = this.motorK[j];
      if (k60 <= 0) continue;
      // Convert a per-1/60s pull factor to this substep's pull factor.
      const k = 1 - Math.pow(1 - Math.min(k60, 0.95), dt * 60);
      const p = this.p[j], t = this.targets[j];
      p[0] += (t[0] - p[0]) * k;
      p[1] += (t[1] - p[1]) * k;
      p[2] += (t[2] - p[2]) * k;
    }
  }

  solveConstraints() {
    for (const c of this.constraints) {
      const pa = this.p[c.a], pb = this.p[c.b];
      const d = sub(pb, pa);
      const dist = len(d);
      const wa = this.invMass[c.a], wb = this.invMass[c.b];
      const diff = ((dist - c.rest) / dist) * c.stiff;
      const sa = diff * (wa / (wa + wb)), sb = diff * (wb / (wa + wb));
      pa[0] += d[0] * sa; pa[1] += d[1] * sa; pa[2] += d[2] * sa;
      pb[0] -= d[0] * sb; pb[1] -= d[1] * sb; pb[2] -= d[2] * sb;
    }
  }

  collideGround(friction = 0.65) {
    for (const j of JOINTS) {
      const p = this.p[j], prev = this.prev[j], r = this.radius[j];
      if (p[1] < r) {
        p[1] = r;
        // Friction: bleed horizontal velocity while in ground contact.
        prev[0] += (p[0] - prev[0]) * friction;
        prev[2] += (p[2] - prev[2]) * friction;
        if (prev[1] > p[1]) prev[1] = p[1]; // no bounce
      }
    }
  }

  centroid() {
    const c = [0, 0, 0];
    for (const j of JOINTS) { c[0] += this.p[j][0]; c[1] += this.p[j][1]; c[2] += this.p[j][2]; }
    return scale(c, 1 / JOINTS.length);
  }
}

// Closest points between segments p1-q1 and p2-q2.
// Returns {c1, c2, u, v} with barycentric params u, v in [0,1].
function closestSegmentPoints(p1, q1, p2, q2) {
  const d1 = sub(q1, p1), d2 = sub(q2, p2), r = sub(p1, p2);
  const a = dot(d1, d1), e = dot(d2, d2), f = dot(d2, r);
  let s, t;
  if (a <= 1e-9 && e <= 1e-9) { s = 0; t = 0; }
  else if (a <= 1e-9) { s = 0; t = Math.min(1, Math.max(0, f / e)); }
  else {
    const c = dot(d1, r);
    if (e <= 1e-9) { t = 0; s = Math.min(1, Math.max(0, -c / a)); }
    else {
      const b = dot(d1, d2), denom = a * e - b * b;
      s = denom > 1e-9 ? Math.min(1, Math.max(0, (b * f - c * e) / denom)) : 0;
      t = (b * s + f) / e;
      if (t < 0) { t = 0; s = Math.min(1, Math.max(0, -c / a)); }
      else if (t > 1) { t = 1; s = Math.min(1, Math.max(0, (b - c) / a)); }
    }
  }
  return { c1: add(p1, scale(d1, s)), c2: add(p2, scale(d2, t)), u: s, v: t };
}

// Resolve capsule collisions between two ragdolls. Returns total
// penetration corrected this call and the deepest contact point, so the
// caller can detect the hit moment and fire effects / motor yield.
export function collideRagdolls(A, B, dt = 1 / 960, applyImpulse = false) {
  let totalPen = 0, deepest = 0, contactPoint = null, deepestContact = null;
  for (const [a1, a2, ra] of COLLISION_SEGMENTS) {
    for (const [b1, b2, rb] of COLLISION_SEGMENTS) {
      const { c1, c2, u, v } = closestSegmentPoints(A.p[a1], A.p[a2], B.p[b1], B.p[b2]);
      const d = sub(c1, c2);
      const dist = len(d);
      const minDist = ra + rb;
      if (dist >= minDist) continue;
      const pen = minDist - dist;
      const n = scale(d, 1 / dist); // points from B toward A
      const wa = (1 - u) * (1 - u) * A.invMass[a1] + u * u * A.invMass[a2];
      const wb = (1 - v) * (1 - v) * B.invMass[b1] + v * v * B.invMass[b2];
      const corrA = pen * (wa / (wa + wb));
      const corrB = pen * (wb / (wa + wb));
      const push = (body, j, w, amt, sign) => {
        body.p[j][0] += n[0] * amt * w * sign;
        body.p[j][1] += n[1] * amt * w * sign;
        body.p[j][2] += n[2] * amt * w * sign;
      };
      push(A, a1, 1 - u, corrA, 1); push(A, a2, u, corrA, 1);
      push(B, b1, 1 - v, corrB, -1); push(B, b2, v, corrB, -1);
      totalPen += pen;
      if (pen > deepest) {
        deepest = pen;
        contactPoint = scale(add(c1, c2), 0.5);
        deepestContact = { a1, a2, b1, b2, u, v, n, wa, wb };
      }
    }
  }
  if (applyImpulse && deepestContact) {
    // Velocity impulse along the contact normal, applied once on the
    // deepest contact: this is the actual momentum transfer. Positional
    // correction alone is cancelled by the pose motors; changing verlet
    // velocity (via prev) is not. Applying it per segment pair would
    // stack many times over and launch the defender.
    const { a1, a2, b1, b2, u, v, n, wa, wb } = deepestContact;
    const vel = (body, j) => scale(sub(body.p[j], body.prev[j]), 1 / dt);
    const vA = add(scale(vel(A, a1), 1 - u), scale(vel(A, a2), u));
    const vB = add(scale(vel(B, b1), 1 - v), scale(vel(B, b2), v));
    const vn = dot(sub(vA, vB), n);
    if (vn < 0) {
      const jImp = Math.min(-1.05 * vn / (wa + wb), 40) * 0.05;
      const kick = (body, j, w, sign) => {
        const dv = jImp * w * body.invMass[j] * sign;
        body.prev[j][0] -= n[0] * dv * dt;
        body.prev[j][1] -= n[1] * dv * dt;
        body.prev[j][2] -= n[2] * dv * dt;
      };
      kick(A, a1, 1 - u, 1); kick(A, a2, u, 1);
      kick(B, b1, 1 - v, -1); kick(B, b2, v, -1);
    }
  }
  return { totalPen, deepest, contactPoint };
}
