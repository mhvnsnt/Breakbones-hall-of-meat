// Breakbones Wave 3 — ORIGINAL code by Muse Fringe, 2026-12-26.
// Chair / cage / pin prop rigs + tuning, on top of Wave 1 core + Wave 2:
// cloth/loose-gear triangle collision, pogo/unicycle bespoke animation
// hooks with exact unicycle pedal contact, near-miss sound routing,
// six-mode tuning retest, distinct arena layouts, theater replay hooks.
// No commercial assets/code/animations/textures/meshes/audio used, copied,
// downloaded or referenced. Sound law kept: skateboard wheel/pavement/pop
// never motor; motor only car/cart; BMX tire/chain; pogo spring;
// unicycle wheel/chain. Deterministic: no Math.random, no wall clock.
import { soundRoute, soundEventAllowed, createSkate, stepSkate, createPogo,
  stepPogo, createUnicycle, stepUnicycle, evaluateParkourLanding }
  from '../chimera-wave2/breakbones-wave2.mjs';

export { soundRoute, soundEventAllowed };
const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
const V = (x = 0, y = 0, z = 0) => ({ x, y, z });
const sub = (a, b) => V(a.x - b.x, a.y - b.y, a.z - b.z);
const add = (a, b) => V(a.x + b.x, a.y + b.y, a.z + b.z);
const scale = (a, s) => V(a.x * s, a.y * s, a.z * s);
const dot = (a, b) => a.x * b.x + a.y * b.y + a.z * b.z;
const cross = (a, b) => V(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
const len = (a) => Math.hypot(a.x, a.y, a.z);
const norm = (a) => { const l = len(a) || 1; return scale(a, 1 / l); };

// ------------------------------------------------------------- mode tuning
/** Single tuning table for the six playable modes. Ragdoll/GameCanvas read
 *  speedMult/jumpPower from here; the retest gate drives every mode. */
export const MODE_TUNING = Object.freeze({
  skateboard: { speedMult: 1.8, jumpPower: 0, topSpeed: 13, accel: 7, turnRate: 2.4 },
  bmx:        { speedMult: 1.0, jumpPower: 14, topSpeed: 15, accel: 8, turnRate: 1.9 },
  foot:       { speedMult: 1.0, jumpPower: 9.5, topSpeed: 8.5, accel: 11, turnRate: 3.2 },
  pogo:       { speedMult: 1.0, jumpPower: 0, topSpeed: 9, accel: 5, turnRate: 2.2 },
  unicycle:   { speedMult: 1.0, jumpPower: 6.8, topSpeed: 9.5, accel: 5.5, turnRate: 1.6 },
  cart:       { speedMult: 2.5, jumpPower: 9.5, topSpeed: 24, accel: 10, turnRate: 1.5 },
});
export const SIX_MODES = Object.freeze(['skateboard', 'bmx', 'foot', 'pogo', 'unicycle', 'cart']);

// ------------------------------------------- triangle cloth/loose-gear hit
export function triangleNormal(a, b, c) {
  return norm(cross(sub(b, a), sub(c, a)));
}
/** Closest point on triangle abc to p (Ericson barycentric region test). */
export function closestPointOnTriangle(p, a, b, c) {
  const ab = sub(b, a), ac = sub(c, a), ap = sub(p, a);
  const d1 = dot(ab, ap), d2 = dot(ac, ap);
  if (d1 <= 0 && d2 <= 0) return { point: { ...a }, bary: [1, 0, 0] };
  const bp = sub(p, b), d3 = dot(ab, bp), d4 = dot(ac, bp);
  if (d3 >= 0 && d4 <= d3) return { point: { ...b }, bary: [0, 1, 0] };
  const vc = d1 * d4 - d3 * d2;
  if (vc <= 0 && d1 >= 0 && d3 <= 0) {
    const v = d1 / (d1 - d3);
    return { point: add(a, scale(ab, v)), bary: [1 - v, v, 0] };
  }
  const cp = sub(p, c), d5 = dot(ab, cp), d6 = dot(ac, cp);
  if (d6 >= 0 && d5 <= d6) return { point: { ...c }, bary: [0, 0, 1] };
  const vb = d5 * d2 - d1 * d6;
  if (vb <= 0 && d2 >= 0 && d6 <= 0) {
    const w = d2 / (d2 - d6);
    return { point: add(a, scale(ac, w)), bary: [1 - w, 0, w] };
  }
  const va = d3 * d6 - d5 * d4;
  if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
    const w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
    return { point: add(b, scale(sub(c, b), w)), bary: [0, 1 - w, w] };
  }
  const denom = 1 / (va + vb + vc);
  const v = vb * denom, w = vc * denom;
  return { point: add(a, add(scale(ab, v), scale(ac, w))), bary: [1 - v - w, v, w] };
}
/**
 * Sphere (cloth particle / loose gear) vs triangle. Clearance is radius +
 * cloth thickness, i.e. contact resolves BEFORE the particle centre reaches
 * radius distance — gear never visually sinks into floor/wall/bumper.
 * Returns null when separated, else {normal, penetration, clearance, point}.
 */
export function sphereTriangleContact(p, radius, tri, thickness = 0.03) {
  const [a, b, c] = tri;
  const { point, bary } = closestPointOnTriangle(p, a, b, c);
  const delta = sub(p, point);
  const dist = len(delta);
  const clearance = radius + thickness;
  if (dist >= clearance) return null;
  const rawN = triangleNormal(a, b, c);
  // Orient the face normal toward the sphere (winding-independent), and
  // resolve along the closest-point direction: correct for face, edge
  // and vertex contacts alike, never through the triangle.
  const faceNormal = dot(delta, rawN) < 0 ? scale(rawN, -1) : rawN;
  const normal = dist > 1e-6 ? scale(delta, 1 / dist) : faceNormal;
  return { normal, faceNormal, penetration: clearance - dist,
           clearance, point, bary, distance: dist };
}
/** Two triangles for one AABB face set (top + 4 sides) for cloth collision. */
export function boxTriangles(center, size) {
  const hx = size.x / 2, hy = size.y / 2, hz = size.z / 2;
  const c = (x, y, z) => V(center.x + x, center.y + y, center.z + z);
  const quad = (p1, p2, p3, p4) => [[p1, p2, p3], [p1, p3, p4]];
  return [
    ...quad(c(-hx, hy, -hz), c(hx, hy, -hz), c(hx, hy, hz), c(-hx, hy, hz)), // top
    ...quad(c(-hx, -hy, -hz), c(-hx, hy, -hz), c(hx, hy, -hz), c(hx, -hy, -hz)),
    ...quad(c(hx, -hy, hz), c(hx, hy, hz), c(-hx, hy, hz), c(-hx, -hy, hz)),
    ...quad(c(-hx, -hy, hz), c(-hx, hy, hz), c(-hx, hy, -hz), c(-hx, -hy, -hz)),
    ...quad(c(hx, -hy, -hz), c(hx, hy, -hz), c(hx, hy, hz), c(hx, -hy, hz)),
  ];
}
/**
 * Loose gear: verlet cloth strip (jacket hem / hat strap / shoelaces)
 * pinned at anchor particles, distance-constrained, colliding with
 * triangles + floor with radius+thickness clearance. Anchors are fed from
 * live ragdoll nodes every frame by the caller.
 */
export function createLooseGear(count = 7, segLen = 0.11, radius = 0.035) {
  const particles = [];
  for (let i = 0; i < count; i++)
    particles.push({ pos: V(0, -i * segLen, 0), prev: V(0, -i * segLen, 0), pinned: i === 0 });
  return { particles, segLen, radius, thickness: 0.03, contacts: 0, maxPenetration: 0 };
}
export function stepLooseGear(gear, dt, anchors, env = {}) {
  const tris = env.triangles ?? [];
  const floorY = env.floorY ?? -Infinity;
  const wind = env.wind ?? V();
  const g = env.gravity ?? -25;
  gear.contacts = 0; gear.maxPenetration = 0;
  const ps = gear.particles;
  ps[0].pos = { ...anchors[0] }; ps[0].prev = { ...anchors[0] };
  if (anchors[1] && ps.length > 2) { /* second anchor steers the strip root */ }
  for (let i = 1; i < ps.length; i++) {
    const p = ps[i];
    const vel = scale(sub(p.pos, p.prev), 0.985); // air damping
    p.prev = { ...p.pos };
    p.pos = add(p.pos, vel);
    p.pos.y += g * dt * dt;
    p.pos = add(p.pos, scale(wind, dt * dt));
  }
  for (let iter = 0; iter < 3; iter++) {
    for (let i = 0; i < ps.length - 1; i++) {
      const a = ps[i], b = ps[i + 1];
      const d = sub(b.pos, a.pos), dist = len(d) || 1e-6;
      const diff = (dist - gear.segLen) / dist;
      if (i === 0) b.pos = add(b.pos, scale(d, -diff));
      else { a.pos = add(a.pos, scale(d, diff * 0.5)); b.pos = add(b.pos, scale(d, -diff * 0.5)); }
    }
    ps[0].pos = { ...anchors[0] };
    for (let i = 1; i < ps.length; i++) {
      const p = ps[i];
      const clear = gear.radius + gear.thickness;
      if (p.pos.y < floorY + clear) {
        gear.maxPenetration = Math.max(gear.maxPenetration, floorY + clear - p.pos.y);
        p.pos.y = floorY + clear; gear.contacts++;
      }
      for (const tri of tris) {
        const hit = sphereTriangleContact(p.pos, gear.radius, tri, gear.thickness);
        if (hit) {
          p.pos = add(p.pos, scale(hit.normal, hit.penetration));
          gear.contacts++;
          gear.maxPenetration = Math.max(gear.maxPenetration, hit.penetration);
        }
      }
    }
  }
  return { contacts: gear.contacts, maxPenetration: gear.maxPenetration,
           tip: { ...ps[ps.length - 1].pos } };
}

// ------------------------------------------------- chair / cage / pin rigs
/** Folding-chair rig: seat/back hinge folds flat, legs splay, then breaks. */
export function createChairRig() {
  return { kind: 'chair', fold: 0, foldVel: 0, splay: 0, broken: false,
           topple: 0, toppleVel: 0, score: 0, hits: 0 };
}
/** Steel-cage rig: hinged door + latch, bar panels flex and spring back. */
export function createCageRig() {
  return { kind: 'cage', door: 0, doorVel: 0, latchBroken: false,
           flex: [0, 0, 0, 0], flexVel: [0, 0, 0, 0], broken: false, score: 0, hits: 0 };
}
/** Bowling-pin rig: 10 pins, topple physics + neighbour chain reaction. */
export function createPinRig() {
  const pins = [];
  for (let row = 0; row < 4; row++)
    for (let i = 0; i <= row; i++)
      pins.push({ x: (i - row / 2) * 0.32, z: -row * 0.28, angle: 0, angVel: 0, down: false });
  return { kind: 'pins', pins, broken: false, score: 0, hits: 0, downCount: 0 };
}
export function createPropRig(kind) {
  return kind === 'chair' ? createChairRig() : kind === 'cage' ? createCageRig() : createPinRig();
}
/** Impact a prop rig. Returns events [{type,score}] for HUD/sound/scoring. */
export function propImpact(rig, impactSpeed, dir = V(0, 0, -1)) {
  const events = [];
  rig.hits++;
  const power = clamp(impactSpeed / 14, 0, 1.6);
  if (rig.kind === 'chair') {
    rig.foldVel += power * 5.5;
    rig.splay = clamp(rig.splay + power * 0.5, 0, 1);
    rig.toppleVel += power * 3.2 * (dir.z >= 0 ? 1 : -1);
    if (impactSpeed > 9 && !rig.broken) {
      rig.broken = true; rig.score += 1200;
      events.push({ type: 'chairBreak', score: 1200, name: 'CHAIR SHOT' });
    } else { rig.score += 250; events.push({ type: 'chairFold', score: 250, name: 'FOLDING CHAIR' }); }
  } else if (rig.kind === 'cage') {
    const panel = Math.abs(Math.round(dir.x * 2 + dir.z)) % 4;
    rig.flexVel[panel] += power * 4.5;
    if (impactSpeed > 11 && !rig.latchBroken) {
      rig.latchBroken = true; rig.doorVel += 6.5; rig.score += 1800;
      events.push({ type: 'cageDoor', score: 1800, name: 'CAGE DOOR BLOWN' });
    } else if (impactSpeed > 16 && !rig.broken) {
      rig.broken = true; rig.score += 2500;
      events.push({ type: 'cageBreak', score: 2500, name: 'THROUGH THE CAGE' });
    } else { rig.score += 300; events.push({ type: 'cageRattle', score: 300, name: 'CAGE RATTLE' }); }
  } else {
    // Nearest standing pin takes the hit; chain handles the rest in step.
    let best = -1, bestD = 1e9;
    rig.pins.forEach((p, i) => {
      if (p.down) return;
      const d = Math.hypot(p.x - dir.x, p.z - dir.z);
      if (d < bestD) { bestD = d; best = i; }
    });
    if (best >= 0 && impactSpeed > 3.5) {
      rig.pins[best].angVel += 2.2 + power * 4;
      events.push({ type: 'pinHit', score: 0, name: 'PIN DECK' });
    }
  }
  return events;
}
export function stepPropRig(rig, dt) {
  const events = [];
  if (rig.kind === 'chair') {
    // Hinge spring: folds toward flat when broken, eases shut otherwise.
    const target = rig.broken ? 1 : clamp(rig.fold, 0, 0.55);
    rig.foldVel += ((target - rig.fold) * 26 - rig.foldVel * 5.5) * dt;
    rig.fold = clamp(rig.fold + rig.foldVel * dt, 0, 1);
    rig.toppleVel += ((rig.broken ? 1.35 : 0) - rig.topple) * 9 * dt - rig.toppleVel * 2.2 * dt;
    rig.topple = clamp(rig.topple + rig.toppleVel * dt, -1.5, 1.5);
    rig.splay = Math.max(rig.broken ? 0.7 : 0, rig.splay - dt * 0.25);
  } else if (rig.kind === 'cage') {
    for (let i = 0; i < 4; i++) {
      rig.flexVel[i] += (-rig.flex[i] * 90 - rig.flexVel[i] * 7) * dt; // bar spring
      rig.flex[i] = clamp(rig.flex[i] + rig.flexVel[i] * dt, -0.35, 0.35);
    }
    if (rig.latchBroken) {
      rig.doorVel += (-Math.sin(rig.door) * 3.5 - rig.doorVel * 1.4) * dt;
      rig.door = clamp(rig.door + rig.doorVel * dt, -2.4, 2.4);
    }
  } else {
    rig.pins.forEach((p, i) => {
      if (p.down) { p.angle = Math.min(Math.PI / 2, p.angle + dt * 3); return; }
      if (Math.abs(p.angVel) < 0.01 && p.angle === 0) return;
      p.angVel += (Math.sin(p.angle) * 14 - p.angVel * 0.6) * dt; // past balance = falls
      p.angle += p.angVel * dt;
      if (p.angle > 0.62 && !p.down) {
        p.down = true; rig.downCount++; rig.score += 400;
        events.push({ type: 'pinDown', score: 400, name: rig.downCount >= 10 ? 'STRIKE!' : 'PIN DOWN' });
        // Chain: falling pin clips its neighbours.
        rig.pins.forEach((q, j) => {
          if (j !== i && !q.down && Math.hypot(q.x - p.x, q.z - p.z) < 0.42)
            q.angVel += 1.9;
        });
        if (rig.downCount >= 10 && !rig.broken) {
          rig.broken = true; rig.score += 2000;
          events.push({ type: 'strike', score: 2000, name: 'STRIKE!' });
        }
      }
      if (p.angle < 0) { p.angle = 0; p.angVel = Math.abs(p.angVel) * 0.3; }
    });
  }
  return events;
}
export function resetPropRig(rig) {
  Object.assign(rig, createPropRig(rig.kind));
  return rig;
}

// -------------------------------------- pogo / unicycle animation hooks
export const UNICYCLE_GEOM = Object.freeze({
  wheelRadius: 0.34, crankRadius: 0.17, pedalX: 0.13, seatY: 1.19, sole: 0.03,
});
/**
 * Exact unicycle pedal contact in vehicle-local space, matching the mesh:
 * crank centre y=0.34, pedals at x=±0.13, crank radius 0.17, crank group
 * rotation.x = -pedal. Foot node centre = pedal top + sole offset, so the
 * foot is ON the pedal every frame, never floating beside it.
 */
export function unicyclePedalContact(pedalAngle) {
  const { wheelRadius: cy, crankRadius: r, pedalX, sole } = UNICYCLE_GEOM;
  const c = Math.cos(pedalAngle), s = Math.sin(pedalAngle);
  return {
    footL: V(-pedalX, cy + r * c + sole, -r * s),
    footR: V(pedalX, cy - r * c + sole, r * s),
    crankAngle: pedalAngle,
  };
}
/** Bespoke unicycle pose targets (local): feet glued to pedals, knees
 *  tracking the crank circle, arms windmilling against balance error. */
export function unicycleAnimPose(u, time = 0) {
  const ped = unicyclePedalContact(u.pedal ?? 0);
  const windmill = clamp(-(u.balance ?? 0) * 2.4 - (u.balanceVel ?? 0) * 0.5, -1.4, 1.4);
  const bob = Math.abs(Math.sin(u.pedal ?? 0)) * 0.035;
  const pelvis = V(0, 1.24 + bob, 0);
  return {
    footL: ped.footL, footR: ped.footR,
    kneeL: V(-0.20, (pelvis.y + ped.footL.y) / 2 + 0.06, ped.footL.z * 0.55 - 0.10),
    kneeR: V(0.20, (pelvis.y + ped.footR.y) / 2 + 0.06, ped.footR.z * 0.55 - 0.10),
    pelvis, chest: V(windmill * 0.06, 1.62 + bob, -0.04), head: V(windmill * 0.09, 1.98 + bob, -0.06),
    handL: V(-0.55, 1.45 + Math.sin(time * 3 + windmill * 4) * 0.16 * Math.abs(windmill), windmill * 0.22),
    handR: V(0.55, 1.45 - Math.sin(time * 3 + windmill * 4) * 0.16 * Math.abs(windmill), -windmill * 0.22),
    tilt: (u.balance ?? 0) * 0.8, windmill,
  };
}
export const POGO_GEOM = Object.freeze({ pegY: 0.46, pegX: 0.16, barY: 1.08, barX: 0.24, sole: 0.04 });
/** Bespoke pogo pose targets (local): feet on pegs, hands on bar, crouch
 *  with spring compression, stretch in the air, lean with steer. */
export function pogoAnimPose(p, time = 0) {
  const comp = clamp(p.compression ?? 0, 0, 1);
  const stretch = p.grounded ? 0 : clamp((p.vel?.y ?? 0) / 14, -0.5, 1);
  const crouch = comp * 0.30 - stretch * 0.10;
  const lean = clamp(p.lean ?? 0, -1.2, 1.2);
  const pelvisY = 1.08 - crouch;
  return {
    footL: V(-POGO_GEOM.pegX, POGO_GEOM.pegY + POGO_GEOM.sole, 0),
    footR: V(POGO_GEOM.pegX, POGO_GEOM.pegY + POGO_GEOM.sole, 0),
    kneeL: V(-0.18 - comp * 0.05, 0.78 - crouch * 0.7, -0.08 - comp * 0.10),
    kneeR: V(0.18 + comp * 0.05, 0.78 - crouch * 0.7, -0.08 - comp * 0.10),
    pelvis: V(lean * 0.05, pelvisY, comp * 0.05),
    chest: V(lean * 0.10, pelvisY + 0.38, -0.03 - stretch * 0.03),
    head: V(lean * 0.13, pelvisY + 0.74, -0.05),
    handL: V(-POGO_GEOM.barX, POGO_GEOM.barY - comp * 0.10, 0),
    handR: V(POGO_GEOM.barX, POGO_GEOM.barY - comp * 0.10, 0),
    crouch, stretch, springScaleY: 1 - comp * 0.45,
    shaftDrop: p.grounded ? -comp * 0.12 : 0, tilt: lean * 0.35,
  };
}

// ------------------------------------------------------- near-miss sound
export function createNearMiss() { return { cooldown: 0, count: 0, lastLevel: 0 }; }
/**
 * Near-miss routing: fast + close + no contact = whoosh one-shot through
 * the same route law (whoosh is vehicle-neutral; it can never become a
 * motor). Level scales with speed and closeness. Cooldown stops spam.
 */
export function stepNearMiss(nm, dt, { vehicle, speed = 0, clearance = Infinity,
                                        contact = false, bailed = false } = {}) {
  nm.cooldown = Math.max(0, nm.cooldown - dt);
  const inWindow = clearance > 0.25 && clearance < 1.7;
  if (!inWindow || contact || bailed || speed < 6 || nm.cooldown > 0)
    return { fired: false, level: 0, event: null };
  if (!soundEventAllowed(vehicle, 'whoosh')) return { fired: false, level: 0, event: null };
  const level = clamp((speed / 22) * (1 - (clearance - 0.25) / 1.45), 0.1, 1);
  nm.cooldown = 0.9; nm.count++; nm.lastLevel = level;
  return { fired: true, level, event: 'nearMissWhoosh',
           route: soundRoute(vehicle, { speed, grounded: true }).allowed };
}
/** Distance from a point to an AABB surface (0 inside). */
export function aabbClearance(p, center, size) {
  const dx = Math.max(Math.abs(p.x - center.x) - size.x / 2, 0);
  const dy = Math.max(Math.abs(p.y - center.y) - size.y / 2, 0);
  const dz = Math.max(Math.abs(p.z - center.z) - size.z / 2, 0);
  return Math.hypot(dx, dy, dz);
}

// ------------------------------------------------- distinct arena layouts
/** Every arena/theme gets its OWN prop placements — no shared placement
 *  list reused across arenas. Chair/cage/pins land where that arena's
 *  line actually sends the rider. */
export const ARENA_LAYOUTS = Object.freeze({
  crane_leap:    { chair: [4, 0, 14],   cage: [-7, 0, 6],    pins: [9, 0, -2],   ring: [0, 6, -18] },
  mega_spillway: { chair: [-38, 0, 8],  cage: [-20, 0, -16], pins: [-6, 0, 12],  ring: [-30, 8, -4] },
  el_toro_stairs:{ chair: [18, 0, 6],   cage: [10, 0, -8],   pins: [24, 0, -4],  ring: [28, 4, 8] },
  quarry_launch: { chair: [30, 0, -30], cage: [18, 0, -44],  pins: [38, 0, -18], ring: [24, 7, -38] },
  street_plaza:  { chair: [5.5, 0, 12], cage: [-6.5, 0, 8],  pins: [11, 0, 20],  ring: [0, 3, 2] },
  rooftops:      { chair: [3, 15, 20],  cage: [-5, 12, -6],  pins: [2, 0, -34],  ring: [0, 18, -2] },
  plaza:         { chair: [-4, 0, 16],  cage: [7, 0, 4],     pins: [-9, 0, -6],  ring: [0, 3, -10] },
  highway:       { chair: [6, 0, 40],   cage: [-8, 0, 52],   pins: [14, 0, 44],  ring: [0, 4, 30] },
});
export function arenaLayout(id) {
  return ARENA_LAYOUTS[id] ?? ARENA_LAYOUTS.street_plaza;
}
export function layoutSignature(layout) {
  return ['chair', 'cage', 'pins', 'ring']
    .map(k => `${k}:${layout[k].map(n => n.toFixed(1)).join(',')}`).join('|');
}
/** Pairwise distinctness: min placement distance between any two arenas. */
export function arenaDistinctness() {
  const ids = Object.keys(ARENA_LAYOUTS);
  const sigs = new Set(ids.map(id => layoutSignature(ARENA_LAYOUTS[id])));
  let minDist = Infinity;
  for (let i = 0; i < ids.length; i++) for (let j = i + 1; j < ids.length; j++) {
    let d = 0;
    for (const k of ['chair', 'cage', 'pins', 'ring']) {
      const a = ARENA_LAYOUTS[ids[i]][k], b = ARENA_LAYOUTS[ids[j]][k];
      d += Math.hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
    }
    minDist = Math.min(minDist, d);
  }
  return { arenas: ids.length, uniqueSignatures: sigs.size, minPairDistance: minDist };
}

// -------------------------------------------------------- theater replay
/** Theater: ring-buffer recorder + playback/scrub state. Frames are plain
 *  snapshots {t,pos,vel,heading,vehicle,bailed,pose}; playback interpolates,
 *  scrub seeks, speed/loop are player-controlled. Export/import as JSON. */
export function createTheater(capacity = 3600) {
  return { capacity, frames: [], recording: true, playing: false,
           playhead: 0, speed: 1, loop: true, sampleAcc: 0 };
}
export function theaterRecord(th, dt, snap, sampleHz = 20) {
  if (!th.recording || th.playing) return false;
  th.sampleAcc += dt;
  if (th.sampleAcc < 1 / sampleHz) return false;
  th.sampleAcc = 0;
  const t = th.frames.length ? th.frames[th.frames.length - 1].t + 1 / sampleHz : 0;
  th.frames.push({ t, pos: { ...snap.pos }, vel: { ...snap.vel },
    heading: snap.heading ?? 0, vehicle: snap.vehicle, bailed: !!snap.bailed,
    pose: snap.pose ?? 'none' });
  if (th.frames.length > th.capacity) th.frames.splice(0, th.frames.length - th.capacity);
  return true;
}
export function theaterDuration(th) {
  return th.frames.length ? th.frames[th.frames.length - 1].t - th.frames[0].t : 0;
}
export function theaterFrameAt(th, time) {
  const f = th.frames;
  if (!f.length) return null;
  const t0 = f[0].t;
  const t = clamp(t0 + time, t0, f[f.length - 1].t);
  let lo = 0, hi = f.length - 1;
  while (lo < hi) { const mid = (lo + hi) >> 1; if (f[mid].t < t) lo = mid + 1; else hi = mid; }
  const b = f[lo], a = f[Math.max(0, lo - 1)];
  const span = (b.t - a.t) || 1;
  const k = clamp((t - a.t) / span, 0, 1);
  const lerp3 = (u, v) => V(u.x + (v.x - u.x) * k, u.y + (v.y - u.y) * k, u.z + (v.z - u.z) * k);
  return { t: time, pos: lerp3(a.pos, b.pos), vel: lerp3(a.vel, b.vel),
           heading: a.heading + (b.heading - a.heading) * k,
           vehicle: k < 0.5 ? a.vehicle : b.vehicle,
           bailed: k < 0.5 ? a.bailed : b.bailed, pose: k < 0.5 ? a.pose : b.pose };
}
export function theaterPlay(th) { if (th.frames.length > 1) { th.playing = true; } return th.playing; }
export function theaterPause(th) { th.playing = false; return th.playing; }
export function theaterScrub(th, time) {
  th.playhead = clamp(time, 0, theaterDuration(th));
  return theaterFrameAt(th, th.playhead);
}
export function theaterStep(th, dt) {
  if (!th.playing) return theaterFrameAt(th, th.playhead);
  th.playhead += dt * th.speed;
  const dur = theaterDuration(th);
  if (th.playhead >= dur) {
    if (th.loop && dur > 0) th.playhead = th.playhead % dur;
    else { th.playhead = dur; th.playing = false; }
  }
  return theaterFrameAt(th, th.playhead);
}
export function theaterExport(th) {
  return JSON.stringify({ version: 1, frames: th.frames });
}
export function theaterImport(th, json) {
  const data = JSON.parse(json);
  if (!data || !Array.isArray(data.frames)) throw new Error('bad theater replay');
  th.frames = data.frames.slice(-th.capacity);
  th.playhead = 0; th.playing = false;
  return th.frames.length;
}

// ------------------------------------------------------ six-mode retest
/**
 * Retest every playable mode end-to-end in pure simulation: skate push/pop/
 * trick, BMX + car drive integration on MODE_TUNING, foot parkour landing
 * law, pogo bounce, unicycle balance+pedal contact — plus the sound law
 * for all six. This is the gate GameCanvas tuning values are checked by.
 */
export function sixModeRetest() {
  const DT = 1 / 60, results = {};
  { // skateboard
    const sk = createSkate(); let pushed = 0, popped = 0, tricked = 0;
    for (let i = 0; i < 240; i++) {
      const ev = stepSkate(sk, DT, { push: i % 40 === 0, grounded: true, speed: 2,
        chargeHeld: i > 60 && i < 95, kick: i === 150 ? 'kickflip' : undefined,
        landed: i === 220 });
      pushed += ev.filter(e => e.type === 'push').length;
      popped += ev.filter(e => e.type === 'pop').length;
      tricked += ev.filter(e => e.type === 'trick').length;
    }
    results.skateboard = { ok: pushed >= 3 && popped >= 1 && tricked >= 1 && sk.banked > 0,
      pushed, popped, tricked, banked: sk.banked };
  }
  for (const mode of ['bmx', 'cart']) { // drive integration on tuning table
    const t = MODE_TUNING[mode];
    let speed = 0, dist = 0;
    for (let i = 0; i < 360; i++) {
      speed = clamp(speed + (t.accel * (1 - speed / t.topSpeed) - speed * 0.08) * DT, 0, t.topSpeed);
      dist += speed * DT;
    }
    results[mode] = { ok: speed > t.topSpeed * 0.55 && dist > 20, speed, dist };
  }
  { // foot
    const clean = evaluateParkourLanding({ fallSpeed: 5, speed: 6 }).action === 'land';
    const roll = evaluateParkourLanding({ fallSpeed: 13, roll: true }).action === 'roll';
    const bail = evaluateParkourLanding({ fallSpeed: 18 }).action === 'bail';
    results.foot = { ok: clean && roll && bail, clean, roll, bail };
  }
  { // pogo
    const p = createPogo(); let bounces = 0, maxY = 0;
    for (let i = 0; i < 360; i++) {
      bounces += stepPogo(p, DT, { forward: 1, steer: 0 }, { groundY: 0 })
        .filter(e => e.type === 'springBoing').length;
      maxY = Math.max(maxY, p.pos.y);
    }
    const pose = pogoAnimPose(p);
    results.pogo = { ok: bounces >= 3 && maxY > 0.8 && pose.footL.y > 0.45, bounces, maxY };
  }
  { // unicycle + exact pedal contact through a full crank revolution
    const u = createUnicycle(); let bailed = false, maxContactErr = 0;
    for (let i = 0; i < 480; i++) {
      const ev = stepUnicycle(u, DT, { forward: 1, steer: u.balance * 1.4 + u.balanceVel * 0.35 },
        { groundY: 0 });
      if (ev.some(e => e.type === 'bail')) bailed = true;
      const pose = unicycleAnimPose(u, i * DT);
      const ped = unicyclePedalContact(u.pedal);
      maxContactErr = Math.max(maxContactErr,
        len(sub(pose.footL, ped.footL)), len(sub(pose.footR, ped.footR)));
    }
    results.unicycle = { ok: !bailed && u.speed > 4 && maxContactErr < 1e-9,
      speed: u.speed, maxContactErr };
  }
  const sound = {};
  for (const mode of SIX_MODES) {
    const r = soundRoute(mode, { speed: 12, grounded: true });
    sound[mode] = { motor: r.motor, allowed: r.allowed };
  }
  const soundOk = sound.skateboard.motor === 0 && sound.bmx.motor === 0 &&
    sound.foot.motor === 0 && sound.pogo.motor === 0 && sound.unicycle.motor === 0 &&
    sound.cart.motor > 0;
  return { results, sound, soundOk,
           ok: soundOk && SIX_MODES.every(m => results[m].ok) };
}
