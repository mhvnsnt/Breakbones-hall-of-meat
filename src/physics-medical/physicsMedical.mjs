// Breakbones physics + medical/anatomy core. Muse Fringe, Jan 1 2027.
// Owner order Jan 1 19:42 CST: real physics body+general, gravity and
// non-gravity, moon level/mission, velocity scientific, real medical/
// anatomic injury, wired like the source bases pulled into bases/.
// Pure module, no Three.js/React. Savi/Spawn and repo game both consume.
// Numbers: gravity constants are physical. Fracture thresholds are
// game-tuned from published biomechanics ranges (see doc citations),
// NOT medical advice and NOT exact human tolerance for any person.

export const GRAVITY_PRESETS = {
  earth:  { g: 9.81,  label: 'Earth',       airDensity: 1.225 },
  moon:   { g: 1.62,  label: 'Moon',        airDensity: 0 },
  mars:   { g: 3.71,  label: 'Mars',        airDensity: 0.020 },
  europa: { g: 1.31,  label: 'Europa',      airDensity: 0 },
  titan:  { g: 1.35,  label: 'Titan',       airDensity: 5.3 },
  zeroG:  { g: 0,     label: 'Zero-G orbit', airDensity: 0 },
  jupiter:{ g: 24.79, label: 'Jupiter',     airDensity: 0.16 },
};

// Fall from rest: v = sqrt(2 g h), t = sqrt(2 h / g). Zero-g: no fall.
export function fallFromHeight(heightM, preset = 'earth') {
  const g = GRAVITY_PRESETS[preset].g;
  if (g === 0) return { velocity: 0, time: Infinity, preset };
  return { velocity: Math.sqrt(2 * g * heightM), time: Math.sqrt(2 * heightM / g), preset };
}
// Jump: hang time and apex for takeoff velocity v0.
export function jumpArc(v0, preset = 'earth') {
  const g = GRAVITY_PRESETS[preset].g;
  if (g === 0) return { apex: Infinity, hangTime: Infinity, preset };
  return { apex: v0 * v0 / (2 * g), hangTime: 2 * v0 / g, preset };
}
// Horizontal launch range, same height landing: R = v^2 sin(2a)/g.
export function launchRange(speed, angleDeg, preset = 'earth') {
  const g = GRAVITY_PRESETS[preset].g;
  if (g === 0) return Infinity;
  return speed * speed * Math.sin(2 * angleDeg * Math.PI / 180) / g;
}
export const kineticEnergy = (massKg, speed) => 0.5 * massKg * speed * speed;
export const momentum = (massKg, speed) => massKg * speed;
// Peak decel g stopping over distance d: a = v^2/(2d), g = a/9.81.
export function impactG(speed, stopDistanceM) {
  return (speed * speed / (2 * Math.max(stopDistanceM, 0.001))) / 9.81;
}
// Drag decel, quadratic: F=0.5 rho Cd A v^2. Moon/zero-g rho=0 => no drag.
export function dragDecel(speed, preset, massKg = 75, cdA = 0.7) {
  const rho = GRAVITY_PRESETS[preset].airDensity;
  return 0.5 * rho * cdA * speed * speed / massKg;
}
// Terminal velocity v_t = sqrt(2 m g / (rho CdA)); no air => none.
export function terminalVelocity(preset, massKg = 75, cdA = 0.7) {
  const { g, airDensity } = GRAVITY_PRESETS[preset];
  if (!airDensity || !g) return Infinity;
  return Math.sqrt(2 * massKg * g / (airDensity * cdA));
}

// Anatomy map: 13 bill bones in src/physics/ragdoll.ts INITIAL_BONES ->
// medical name, ICD-10 fracture family, segment mass kg (75kg adult,
// de Leva segment fractions rounded), fracture energy threshold J and
// force range N (published-range game tuning), bill cost range USD
// (US hospital charge ranges, doc-cited; game bill uses midpoint-ish).
export const ANATOMY = {
  skull:      { medical:'Cranium (skull vault)', icd10:'S02', mass:5.0, fracEnergyJ:120, forceN:[4500,14100], cost:[25000,65000], organ:'concussion / intracranial' },
  cervical:   { medical:'Cervical vertebrae C1-C7', icd10:'S12', mass:1.2, fracEnergyJ:90, forceN:[3000,5000], cost:[35000,90000], organ:'spinal cord risk' },
  ribcage:    { medical:'Sternum + ribs 1-12', icd10:'S22', mass:9.0, fracEnergyJ:70, forceN:[1200,5900], cost:[12000,32000], organ:'pneumothorax / lung contusion' },
  spine:      { medical:'Thoracic + lumbar vertebrae', icd10:'S22/S32', mass:14.0, fracEnergyJ:220, forceN:[4000,8000], cost:[45000,120000], organ:'spinal cord risk' },
  pelvis:     { medical:'Pelvic ring + sacrum', icd10:'S32', mass:11.0, fracEnergyJ:200, forceN:[4000,7500], cost:[25000,65000], organ:'hemorrhage risk' },
  l_clavicle: { medical:'Left clavicle + humerus', icd10:'S42', mass:2.0, fracEnergyJ:45, forceN:[4500,7600], cost:[9000,22000], organ:null },
  r_clavicle: { medical:'Right clavicle + humerus', icd10:'S42', mass:2.0, fracEnergyJ:45, forceN:[4500,7600], cost:[9000,22000], organ:null },
  l_radius:   { medical:'Left radius + ulna (forearm/wrist)', icd10:'S52', mass:1.1, fracEnergyJ:30, forceN:[1448,2752], cost:[6000,16000], organ:null },
  r_radius:   { medical:'Right radius + ulna (forearm/wrist)', icd10:'S52', mass:1.1, fracEnergyJ:30, forceN:[1448,2752], cost:[6000,16000], organ:null },
  l_femur:    { medical:'Left femur', icd10:'S72', mass:10.5, fracEnergyJ:180, forceN:[5000,8230], cost:[20000,55000], organ:'fat embolism risk' },
  r_femur:    { medical:'Right femur', icd10:'S72', mass:10.5, fracEnergyJ:180, forceN:[5000,8230], cost:[20000,55000], organ:'fat embolism risk' },
  l_tibia:    { medical:'Left tibia + fibula', icd10:'S82', mass:3.5, fracEnergyJ:90, forceN:[4110,8450], cost:[12000,32000], organ:null },
  r_tibia:    { medical:'Right tibia + fibula', icd10:'S82', mass:3.5, fracEnergyJ:90, forceN:[4110,8450], cost:[12000,32000], organ:null },
};
// 36-bone ABIN rig (src/skate-bases/abin36.mjs) maps onto these 13 bill
// regions by name prefix: Head/Neck->skull/cervical, Spine/Chest->spine/
// ribcage, Hips->pelvis, Arm/ForeArm/Hand L/R->clavicle/radius,
// UpLeg/Leg/Foot L/R->femur/tibia. Exact ABIN names stay file-given.
export function abinToBillBone(abinName) {
  const n = abinName.toLowerCase();
  const side = n.includes('left') || n.includes('_l_') || n.endsWith('_l') ? 'l_' : 'r_';
  if (n.includes('head')) return 'skull';
  if (n.includes('neck')) return 'cervical';
  if (n.includes('chest') || n.includes('rib')) return 'ribcage';
  if (n.includes('spine')) return 'spine';
  if (n.includes('hip') || n.includes('pelvis')) return 'pelvis';
  if (n.includes('shoulder') || n.includes('arm') && !n.includes('forearm')) return side + 'clavicle';
  if (n.includes('forearm') || n.includes('hand')) return side + 'radius';
  if (n.includes('upleg') || n.includes('thigh')) return side + 'femur';
  if (n.includes('leg') || n.includes('foot') || n.includes('shin')) return side + 'tibia';
  return null;
}

// Joint dislocation: torque past limit, joint by joint (Nm, game-tuned
// from ROM/ligament literature ranges in doc).
export const JOINTS = {
  shoulder:{ romDeg:180, dislocateTorqueNm:60,  cost:[4000,12000], icd10:'S43' },
  elbow:   { romDeg:145, dislocateTorqueNm:45,  cost:[3500,10000], icd10:'S53' },
  wrist:   { romDeg:85,  dislocateTorqueNm:18,  cost:[2500,8000],  icd10:'S63' },
  hip:     { romDeg:120, dislocateTorqueNm:110, cost:[8000,22000], icd10:'S73' },
  knee:    { romDeg:135, dislocateTorqueNm:70,  cost:[7000,20000], icd10:'S83' },
  ankle:   { romDeg:50,  dislocateTorqueNm:35,  cost:[3000,9000],  icd10:'S93' },
  neck:    { romDeg:80,  dislocateTorqueNm:25,  cost:[15000,45000],icd10:'S13' },
};

// Impact assessment for one body region. energyShare = fraction of body
// KE taken by region (contact patch). Severity 0 none..4 shattered.
export function assessImpact({ boneId, speed, stopDistanceM = 0.05, energyShare = 0.25, bodyMassKg = 75 }) {
  const a = ANATOMY[boneId];
  if (!a) throw new Error('unknown bone ' + boneId);
  const ke = kineticEnergy(bodyMassKg, speed) * energyShare;
  const g = impactG(speed, stopDistanceM);
  const ratio = ke / a.fracEnergyJ;
  const severity = ratio < 0.4 ? 0 : ratio < 0.8 ? 1 : ratio < 1.6 ? 2 : ratio < 3 ? 3 : 4;
  const type = ['none','bruise/sprain','fracture','compound fracture','shattered'][severity];
  const bill = severity < 2 ? Math.round(400 + ratio * 1200)
    : Math.round(a.cost[0] + (a.cost[1] - a.cost[0]) * Math.min(1, (ratio - 0.8) / 2.2));
  return { boneId, medical: a.medical, icd10: a.icd10, speed, keJ: Math.round(ke),
    peakG: Math.round(g * 10) / 10, ratio: Math.round(ratio * 100) / 100,
    severity, type, bill, organRisk: severity >= 3 ? a.organ : null };
}

// Organ / soft-tissue line items triggered by region severity + peak g.
export const ORGAN_LINES = [
  { id:'concussion', when:(r)=>r.boneId==='skull'&&r.severity>=2, label:'Concussion workup + CT head', cost:6800, icd10:'S06' },
  { id:'pneumothorax', when:(r)=>r.boneId==='ribcage'&&r.severity>=3, label:'Pneumothorax chest tube', cost:14500, icd10:'S27' },
  { id:'cord', when:(r)=>(r.boneId==='cervical'||r.boneId==='spine')&&r.severity>=3, label:'Spinal cord monitoring + MRI', cost:28000, icd10:'S14/S24' },
  { id:'hemorrhage', when:(r)=>r.boneId==='pelvis'&&r.severity>=3, label:'Pelvic hemorrhage control + transfusion', cost:32000, icd10:'S35' },
  { id:'embolism', when:(r)=>r.boneId.includes('femur')&&r.severity>=4, label:'Fat embolism ICU watch', cost:21000, icd10:'T79.1' },
];
export function hospitalBill(assessments) {
  const lines = assessments.filter(r => r.severity > 0)
    .map(r => ({ label: `${r.medical} ${r.type}`, icd10: r.icd10, cost: r.bill }));
  for (const o of ORGAN_LINES)
    if (assessments.some(o.when)) lines.push({ label: o.label, icd10: o.icd10, cost: o.cost });
  lines.push({ label: 'ER trauma activation + imaging', icd10: '-', cost: 9500 });
  return { lines, total: lines.reduce((s, l) => s + l.cost, 0) };
}

// Windshield ejection: occupant keeps vehicle speed, glass + landing stop.
export function windshieldEjection(vehicleSpeed, seatbelt = false) {
  if (seatbelt) return { ejected: false, retainedSpeed: 0,
    note: 'belt + airbag ride-down, occupant decel with cabin' };
  const glassLoss = 0.85; // laminated glass takes ~15% speed, game tuning
  const exitSpeed = vehicleSpeed * glassLoss;
  const regions = ['skull','ribcage','l_radius','r_radius','l_femur','r_femur'];
  const hits = regions.map((boneId, i) => assessImpact({
    boneId, speed: exitSpeed, stopDistanceM: 0.04,
    energyShare: [0.3,0.3,0.12,0.12,0.2,0.2][i] }));
  return { ejected: true, exitSpeed: Math.round(exitSpeed*10)/10,
    exitKmh: Math.round(exitSpeed*3.6), keJ: Math.round(kineticEnergy(75, exitSpeed)),
    hits, bill: hospitalBill(hits) };
}

// Moon mission design constants (owner: moon level/mission).
export const MOON_MISSION = {
  name: 'Hall of Meat: Moon', preset: 'moon', g: 1.62,
  suitMassKg: 55, // EVA suit adds mass, same weight less: KE up, fall slower
  features: ['crater rim mega ramp','lander bail','rover windshield ejection',
    'low-g parkour','earthrise scoreboard','no-air no-drag launches'],
  scoringNote: 'Same height = slower impact on Moon, so score comes from ' +
    'launch speed, airtime, rotations and suit-mass KE, not fall height alone.',
};
export function moonVsEarth(heightM) {
  return { earth: fallFromHeight(heightM,'earth'), moon: fallFromHeight(heightM,'moon'),
    mars: fallFromHeight(heightM,'mars'), zeroG: fallFromHeight(heightM,'zeroG') };
}
