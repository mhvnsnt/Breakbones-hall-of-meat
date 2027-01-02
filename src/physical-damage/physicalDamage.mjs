// Breakbones physical damage visuals — Muse Fringe, Jan 1 2027
// Owner: bone sticking out of skin, dent in head, physical damage /
// wear and tear like GTA6 / VR games. Damage state per region drives
// visuals (decals, morphs, bone protrusion, limp) AND the bill.
// Sources: GTA V ped damage packs/decals (registry), Blade & Sorcery
// wound/gore/armor-dent decals + dismemberment (registry), three.js
// DecalGeometry MIT vendored bases/physical-damage/three-decal/.
// No retail/GTA6/leaked code. Gore intensity is a player setting.

export const OWNER_DECISION = {
  // Jan 1 22:57 CST owner: head off counts ranked, shredded = Totaled.
  headOffRanked: true,
  shreddedTotaled: true,
  defaultGore: 'full', // 'full' | 'reduced' | 'off' player setting
};

export const REGIONS = [
  'head','neck','torso','pelvis',
  'upperArmL','forearmL','handL','upperArmR','forearmR','handR',
  'thighL','shinL','footL','thighR','shinR','footR',
];

// Damage tiers per region, ascending. Visual + function + bill each.
export const TIERS = [
  { id:'clean',    min:0,   visuals:[],                                  limp:0,    bill:0 },
  { id:'bruise',   min:8,   visuals:['bruiseDecal','reddening'],         limp:0.05, bill:900 },
  { id:'cut',      min:18,  visuals:['cutDecal','bloodSoak','scrape'],   limp:0.1,  bill:3400 },
  { id:'swelling', min:32,  visuals:['swellMorph','bruiseDecal','cutDecal'], limp:0.25, bill:9800 },
  { id:'fracture', min:50,  visuals:['swellMorph','bendMorph','bruiseDecal'], limp:0.55, bill:42000 },
  { id:'compound', min:72,  visuals:['boneProtrusion','bloodSoak','bendMorph','swellMorph'], limp:0.85, bill:118000 },
  { id:'crushed',  min:90,  visuals:['crushMorph','boneProtrusion','bloodSoak'], limp:1, bill:210000 },
];

// Head special: dent morph (depressed skull) instead of bend.
export const HEAD_TIERS = [
  { id:'clean', min:0, visuals:[], bill:0 },
  { id:'bruise', min:8, visuals:['bruiseDecal','blackEye'], bill:1200 },
  { id:'cut', min:18, visuals:['cutDecal','bloodSoak'], bill:4600 },
  { id:'swelling', min:32, visuals:['swellMorph','blackEye'], bill:13500 },
  { id:'dent', min:55, visuals:['dentMorph','bruiseDecal','bloodSoak'], bill:96000 },
  { id:'crushed', min:85, visuals:['crushMorph','dentMorph','bloodSoak'], bill:240000 },
];

// Wear and tear: clothing/gear damage tracks body damage, persists
// across runs until repaired at garage/shop (free starter repair).
export const WEAR = { tearAt: 25, shredAt: 65, dirtPerRun: 4, repairCostPerPoint: 12 };

export function tierFor(region, damage) {
  const table = region === 'head' ? HEAD_TIERS : TIERS;
  let t = table[0];
  for (const row of table) if (damage >= row.min) t = row;
  return t;
}

export function newBody() {
  const regions = {};
  for (const r of REGIONS) regions[r] = { damage: 0, severed: false, wear: 0 };
  return { regions, totaled: false, headOff: false };
}

// Apply an impact: region, energy kJ, kind blunt|cut|pierce|blast|burn.
// Returns events (tier changes) for decal/morph spawning.
export function applyImpact(body, region, energyKJ, kind = 'blunt') {
  const events = [];
  if (body.totaled) return events;
  const r = body.regions[region];
  if (!r || r.severed) return events;
  const kindMul = { blunt: 1, cut: 1.35, pierce: 1.5, blast: 1.2, burn: 0.8 }[kind] ?? 1;
  const before = tierFor(region, r.damage).id;
  r.damage = Math.min(100, r.damage + energyKJ * 6 * kindMul);
  r.wear = Math.min(100, r.wear + energyKJ * 5);
  const after = tierFor(region, r.damage);
  if (after.id !== before) events.push({ region, tier: after.id, visuals: after.visuals });
  if (kind === 'cut' && energyKJ >= 9 && region !== 'torso' && region !== 'pelvis') {
    sever(body, region, events);
  }
  return events;
}

export function sever(body, region, events = []) {
  const r = body.regions[region];
  if (!r || r.severed) return events;
  r.severed = true; r.damage = 100;
  if (region === 'head') body.headOff = true;
  events.push({ region, tier: 'severed', visuals: ['stumpCap','bloodSoak'] });
  return events;
}

// Shredded into pieces (point-blank blast etc): Totaled, unranked.
export function shred(body) { body.totaled = true; return body; }

// Limp/guard from worst leg/arm damage: drives walk anim + grip.
export function impairment(body) {
  const leg = Math.max(body.regions.thighL.damage, body.regions.shinL.damage,
                       body.regions.thighR.damage, body.regions.shinR.damage);
  const arm = Math.max(body.regions.upperArmL.damage, body.regions.forearmL.damage,
                       body.regions.upperArmR.damage, body.regions.forearmR.damage);
  return {
    limp: Math.min(1, leg / 100),
    guardArm: arm >= 50,
    gripPenalty: Math.min(0.8, arm / 125),
    speedMul: 1 - Math.min(0.45, leg / 220),
  };
}

// Bill: sum region tier bills + severed surcharge. Head-off ranked
// per owner ruling; shredded Totaled = $0 ranked.
export const SEVER_BILL = { head: 385000, handL: 92000, handR: 92000, footL: 88000, footR: 88000 };
export function bill(body) {
  if (body.totaled && OWNER_DECISION.shreddedTotaled) return { total: 0, ranked: false, lines: [] };
  const lines = [];
  for (const region of REGIONS) {
    const r = body.regions[region];
    if (r.severed) {
      const amt = SEVER_BILL[region] ?? 148000;
      lines.push({ region, label: region === 'head' ? 'Decapitation' : 'Amputation ' + region, amount: amt });
    } else {
      const t = tierFor(region, r.damage);
      if (t.bill > 0) lines.push({ region, label: t.id + ' ' + region, amount: t.bill });
    }
  }
  return { total: lines.reduce((s, l) => s + l.amount, 0), ranked: true, lines };
}

// Decal budget: GTA wound cap lesson (15 -> mods raised to 150);
// pool per rider, oldest fade first, wounds dry over time.
export const DECAL_POOL = { maxPerRider: 96, drySeconds: 240, fadeSeconds: 30 };
export function decalPlan(body, gore = OWNER_DECISION.defaultGore) {
  if (gore === 'off') return [];
  const plan = [];
  for (const region of REGIONS) {
    const r = body.regions[region];
    const visuals = r.severed ? ['stumpCap','bloodSoak'] : tierFor(region, r.damage).visuals;
    for (const v of visuals) {
      if (gore === 'reduced' && (v === 'boneProtrusion' || v === 'bloodSoak')) continue;
      plan.push({ region, visual: v, kind: v.endsWith('Decal') || v === 'bloodSoak' ? 'decal' : 'morph' });
    }
  }
  return plan.slice(0, DECAL_POOL.maxPerRider);
}

// Healing between runs: hospital resets body, wear persists till repair.
export function hospitalReset(body) {
  for (const r of REGIONS) { body.regions[r].damage = 0; body.regions[r].severed = false; }
  body.totaled = false; body.headOff = false;
  return body;
}
export function repairWear(body, points) {
  let cost = 0;
  for (const r of REGIONS) {
    const cut = Math.min(body.regions[r].wear, points);
    body.regions[r].wear -= cut; cost += cut * WEAR.repairCostPerPoint;
  }
  return cost;
}
