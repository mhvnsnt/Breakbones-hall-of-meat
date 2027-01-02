// Breakbones partials completion — Muse Fringe, Jan 1 2027
// Sources: Skate 2/3 Hall of Meat stick cardinals (Up Cannonball,
// Down Spread Eagle, Left Torpedo, Right Judo Kick); GTA V/VI flight
// controls registry (W/S throttle, A/D yaw, stick pitch/roll, G gear,
// E VTOL/countermeasure — FlightControls GPL-3 registry only, no code);
// three-gamepad-controls MIT radial deadzone 0.12 rescale (vendored
// bases/partials); GTA V ped damage + Blade & Sorcery VR registry;
// three.js InstancedMesh/LOD/decal MIT already vendored earlier waves.

export const SOURCE_VALUES = {
  stickDeadzone: 0.12,          // radial, rescaled
  poseSectors: 8,
  sectorHysteresisDeg: 6,
  gripMedianMaxMm: 30,
  gripWorstMaxMm: 60,
  gripSettleMs: 120,
  planeStallMs: 28,             // m/s
  planeCruiseMs: 85,
  planeMaxMs: 140,
  parachuteMinDeployM: 60,
  digits: 20,                   // 10 fingers + 10 toes, individual
  districts: 9,
  minimapRangeM: 400,
  rendererTowers: 72,
  rendererBatches: 3,
};

// --- Stick: radial deadzone + 8-way pose sector with hysteresis ---
export function processStick(x, y, dz = SOURCE_VALUES.stickDeadzone) {
  const len = Math.hypot(x, y);
  if (len < dz) return { x: 0, y: 0, magnitude: 0, active: false };
  const scaled = Math.min(1, (len - dz) / (1 - dz));
  return { x: (x / len) * scaled, y: (y / len) * scaled, magnitude: scaled, active: true };
}
const SECTORS = ['right','upRight','up','upLeft','left','downLeft','down','downRight'];
export function poseSector(x, y, prev = null) {
  const s = processStick(x, y);
  if (!s.active) return null; // release = flail (Skate HoM law)
  let deg = Math.atan2(-y, x) * 180 / Math.PI; if (deg < 0) deg += 360;
  let idx = Math.round(deg / 45) % 8;
  if (prev) { // hysteresis: stay in prev sector within 22.5+6 deg of its center
    const prevIdx = SECTORS.indexOf(prev);
    let diff = Math.abs(deg - prevIdx * 45); if (diff > 180) diff = 360 - diff;
    if (diff <= 22.5 + SOURCE_VALUES.sectorHysteresisDeg) idx = prevIdx;
  }
  return SECTORS[idx];
}
export const SKATE_CARDINALS = { up: 'cannonball', down: 'spreadEagle', left: 'torpedo', right: 'judoKick' };

// --- Grip IK: two-bone solve, measured error, settle timing ---
export function solveTwoBone(root, target, l1, l2, poleSign = 1) {
  const dx = target.x - root.x, dy = target.y - root.y;
  let d = Math.hypot(dx, dy);
  const maxReach = l1 + l2 - 1e-6;
  const clamped = Math.min(d, maxReach);
  const ux = d ? dx / d : 1, uy = d ? dy / d : 0;
  const a = (l1*l1 - l2*l2 + clamped*clamped) / (2 * clamped || 1);
  const h = Math.sqrt(Math.max(0, l1*l1 - a*a));
  const elbow = { x: root.x + ux*a - uy*h*poleSign, y: root.y + uy*a + ux*h*poleSign };
  const hand = { x: root.x + ux*clamped, y: root.y + uy*clamped };
  return { elbow, hand, errorMm: Math.abs(d - clamped) * 1000, reachable: d <= maxReach };
}
export function gripGate(samplesMm) {
  const sorted = [...samplesMm].sort((a,b)=>a-b);
  const median = sorted[Math.floor(sorted.length/2)];
  const worst = sorted[sorted.length-1];
  return { median, worst, pass: median <= SOURCE_VALUES.gripMedianMaxMm && worst <= SOURCE_VALUES.gripWorstMaxMm };
}

// --- Plane: GTA-style flight model ---
export function planeStep(state, input, dt) {
  // input: throttle -1..1, pitch -1..1, roll -1..1, yaw -1..1, gear bool
  const speed = Math.max(0, Math.min(SOURCE_VALUES.planeMaxMs,
    state.speed + input.throttle * 18 * dt - (state.gearDown ? 2.5 : 0.6) * dt));
  const stalled = speed < SOURCE_VALUES.planeStallMs && state.altitude > 2;
  const lift = stalled ? -9.81 * 0.55 : Math.min(9.81, speed * speed / 220);
  const altitude = Math.max(0, state.altitude + (lift - 9.81 + input.pitch * speed * 0.06) * dt);
  const heading = state.heading + (input.roll * 0.55 + input.yaw * 0.3) * dt * (speed / SOURCE_VALUES.planeCruiseMs);
  return { speed, altitude, heading, stalled, gearDown: input.gear ?? state.gearDown,
    canEject: altitude >= SOURCE_VALUES.parachuteMinDeployM,
    crashEnergy: altitude === 0 && speed > 45 ? 'totaled-risk' : altitude === 0 ? 'survivable' : 'airborne' };
}

// --- Damage deformation: morph weights + individual digits + sever ---
export const DIGITS = [];
for (const side of ['L','R']) for (const kind of ['finger','toe'])
  for (let i = 1; i <= 5; i++) DIGITS.push(`${side}-${kind}-${i}`);
export function digitDamage(digit, forceN) {
  // finger fracture ~ 100-300N crush; toe ~ 400N; individual, never shared
  const threshold = digit.includes('finger') ? 220 : 420;
  if (forceN < threshold * 0.5) return { digit, state: 'bruised', bill: 450, morph: 0.15 };
  if (forceN < threshold) return { digit, state: 'fractured', bill: 4200, morph: 0.55 };
  if (forceN < threshold * 2.2) return { digit, state: 'compound', bill: 11800, morph: 0.85, protrusion: true };
  return { digit, state: 'severed', bill: 26000, morph: 1, severed: true };
}
export function morphWeights(regionDamage) {
  // true skin deformation weights (not attached meshes): dent/swell/twist
  const w = {};
  for (const [region, dmg] of Object.entries(regionDamage)) {
    const t = Math.min(1, dmg / 100);
    w[region] = { dent: +(t*t).toFixed(3), swell: +(Math.sin(t*Math.PI)*0.8).toFixed(3),
      twist: +(t*0.6).toFixed(3), protrusion: dmg >= 75 ? +((dmg-75)/25).toFixed(3) : 0 };
  }
  return w;
}
export function severPiece(part, velocity) {
  // clean separation: piece becomes independent physics body, stump capped
  return { part, independent: true, stumpCap: true,
    pieceVelocity: { x: velocity.x * 0.7, y: Math.abs(velocity.y) * 0.4 + 1.5, z: velocity.z * 0.7 },
    spinRadS: 6.5, ranked: part !== 'shredded', totalled: part === 'shredded' };
}

// --- Districts grid + plotted minimap + venues ---
export const DISTRICT_GRID = [
  ['trauma-row','switchback-hills','icu-express'],
  ['pinball-bowl','the-gauntlet','blind-side-rooftops'],
  ['split-decision-yards','last-call-strip','moon-exhibition'],
];
export function districtAt(x, z, cellM = 300) {
  const col = Math.max(0, Math.min(2, Math.floor((x + cellM*1.5) / cellM)));
  const row = Math.max(0, Math.min(2, Math.floor((z + cellM*1.5) / cellM)));
  return DISTRICT_GRID[row][col];
}
export function minimapBlip(player, target, headingRad, rangeM = SOURCE_VALUES.minimapRangeM) {
  const dx = target.x - player.x, dz = target.z - player.z;
  const dist = Math.hypot(dx, dz);
  const cos = Math.cos(-headingRad), sin = Math.sin(-headingRad);
  let mx = (dx*cos - dz*sin) / rangeM, mz = (dx*sin + dz*cos) / rangeM;
  const m = Math.hypot(mx, mz);
  const clamped = m > 1;
  if (clamped) { mx /= m; mz /= m; }
  return { x: +mx.toFixed(3), y: +mz.toFixed(3), distM: Math.round(dist), edgeClamped: clamped };
}
export function venueCollision(pos, venue) {
  // venue: {min:{x,y,z}, max:{x,y,z}, surface}
  const inside = pos.x >= venue.min.x && pos.x <= venue.max.x &&
    pos.y >= venue.min.y && pos.y <= venue.max.y && pos.z >= venue.min.z && pos.z <= venue.max.z;
  return { inside, surface: inside ? venue.surface : null };
}

// --- Renderer: instancing batches + frustum + LOD settings applied ---
export function rendererPlan(towers = SOURCE_VALUES.rendererTowers, batches = SOURCE_VALUES.rendererBatches) {
  const per = Math.ceil(towers / batches);
  return { drawCalls: batches, perBatch: per, instanced: true,
    frustumCulled: true, lodDistances: [60, 140, 500],
    pixelRatioCap: 1.5, shadowMap: 1024, shadowRangeM: 60,
    settingsApplied: true, popInCounter: true };
}
export function lodTier(distanceM) {
  if (distanceM < 60) return 0; if (distanceM < 140) return 1;
  if (distanceM < 500) return 2; return 3; // culled/unloaded ring
}
