
export const OWNER_DECISION = {
  // Owner undecided Jan 1 22:48; defaults below, flip = one-line change.
  survivedAmputationCountsBill: true,   // limb off, lived -> big bill line
  headSeveredCountsBill: true,
  shreddedCountsBill: false,            // direct blast shred -> totaled
  aircraftAllowed: true,                // planes/helis in, crash rules below
};

export const TOUCH_RULES = {
  minTargetDp: 48,          // Android/iOS minimum touch target
  primaryButtonDp: 72,      // mount + bail, biggest, right thumb arc
  secondaryButtonDp: 56,
  centerClearPct: 55,       // middle of screen never covered in gameplay
  opacityIdle: 0.55, opacityActive: 0.9,
  safeAreaInsetDp: 16,
  leftStick: 'floating-origin', // stick spawns where left thumb lands
};

export const CONTEXTS = ['foot', 'board', 'rideable', 'vehicle', 'aircraft', 'airborne', 'parachute'];

export const BUTTONS = [
  { id: 'mount', dp: 72, corner: 'right-low', actions: {
      foot: 'mount-nearest', board: 'step-off', rideable: 'dismount',
      vehicle: 'exit-door', aircraft: 'exit-or-eject', airborne: 'none',
      parachute: 'cut-away' } },
  { id: 'bail', dp: 72, corner: 'right-mid', actions: {
      foot: 'dive-bail', board: 'bail', rideable: 'bail', vehicle: 'bail-side-or-top',
      aircraft: 'bail-parachute', airborne: 'pose-release-flail', parachute: 'none' } },
  { id: 'jump', dp: 56, corner: 'right-low-2', actions: {
      foot: 'jump-climb', board: 'ollie', rideable: 'hop', vehicle: 'handbrake',
      aircraft: 'gear', airborne: 'none', parachute: 'flare' } },
  { id: 'run', dp: 56, corner: 'right-mid-2', actions: {
      foot: 'sprint-hold', board: 'push', rideable: 'pedal-throttle', vehicle: 'throttle',
      aircraft: 'throttle', airborne: 'none', parachute: 'dive' } },
  { id: 'focus', dp: 56, corner: 'right-top', actions: {
      foot: 'focus', board: 'focus', rideable: 'focus', vehicle: 'focus',
      aircraft: 'focus', airborne: 'focus', parachute: 'focus' } },
  { id: 'taunt', dp: 56, corner: 'left-top', actions: {
      foot: 'taunt', board: 'taunt', rideable: 'taunt', vehicle: 'taunt-horn',
      aircraft: 'taunt', airborne: 'taunt', parachute: 'taunt' } },
];

export function tauntInput({ holdMs, swipe = null, lastTaunt }) {
  if (holdMs < 220) return { fire: lastTaunt, via: 'tap-last' };
  const dir = swipe && ['up', 'down', 'left', 'right'].includes(swipe) ? swipe : null;
  return dir ? { fire: `loadout-${dir}`, via: 'hold-radial' } : { fire: null, via: 'wheel-open' };
}

export function stickAction(context, angleDeg, magnitude) {
  if (magnitude < 0.35) return { action: context === 'airborne' ? 'flail' : 'idle' };
  if (context !== 'airborne') return { action: 'move', angleDeg, magnitude };
  const dirs = ['right', 'up-right', 'up', 'up-left', 'left', 'down-left', 'down', 'down-right'];
  const idx = Math.round(((angleDeg % 360) + 360) % 360 / 45) % 8;
  return { action: 'pose', slot: dirs[idx] };
}

export const MOUNTABLES = [
  { id: 'skateboard', kind: 'board', mountVerb: 'step on', radiusM: 1.6, bailStyle: 'board-bail' },
  { id: 'bmx', kind: 'rideable', mountVerb: 'get on', radiusM: 1.8, bailStyle: 'bike-bail' },
  { id: 'bicycle', kind: 'rideable', mountVerb: 'get on', radiusM: 1.8, bailStyle: 'bike-bail' },
  { id: 'motorcycle', kind: 'rideable', mountVerb: 'get on', radiusM: 2.0, bailStyle: 'bike-bail' },
  { id: 'pogo', kind: 'rideable', mountVerb: 'get on', radiusM: 1.4, bailStyle: 'pogo-bail' },
  { id: 'unicycle', kind: 'rideable', mountVerb: 'get on', radiusM: 1.4, bailStyle: 'unicycle-bail' },
  { id: 'wheelchair', kind: 'rideable', mountVerb: 'get in', radiusM: 1.6, bailStyle: 'wheelchair-bail' },
  { id: 'car', kind: 'vehicle', mountVerb: 'get in', radiusM: 2.6, bailStyle: 'door-or-top' },
  { id: 'convertible', kind: 'vehicle', mountVerb: 'get in', radiusM: 2.6, bailStyle: 'top-kept' },
  { id: 'plane', kind: 'aircraft', mountVerb: 'get in', radiusM: 3.5, bailStyle: 'eject-parachute' },
  { id: 'helicopter', kind: 'aircraft', mountVerb: 'get in', radiusM: 3.5, bailStyle: 'bail-parachute' },
];

export function resolveMount(candidates, facingDeg) {
  const ok = candidates.filter(c => {
    const m = MOUNTABLES.find(x => x.id === c.id);
    if (!m || c.distanceM > m.radiusM) return false;
    const diff = Math.abs(((c.bearingDeg - facingDeg + 540) % 360) - 180);
    return diff <= 75;
  }).sort((a, b) => a.distanceM - b.distanceM);
  if (!ok.length) return { mount: null, prompt: null };
  const c = ok[0], m = MOUNTABLES.find(x => x.id === c.id);
  return {
    mount: c.id, kind: m.kind, bailStyle: m.bailStyle,
    prompt: `${c.occupied && !c.owned ? 'Jack' : m.mountVerb} ${c.name || c.id}`,
    jack: !!(c.occupied && !c.owned),
    parachuteAutoEquip: m.kind === 'aircraft', // GTA rule
  };
}

export function mountButton({ context, speedKmh, altitudeM = 0, holdMs }) {
  const moving = speedKmh > 8;
  if (context === 'aircraft') {
    if (altitudeM > 25 || speedKmh > 60 || holdMs >= 350)
      return { action: 'eject', parachute: true, clearMs: 900 };
    return { action: 'exit-door' };
  }
  if (moving && holdMs >= 250) return { action: 'bail', style: context };
  if (moving) return { action: 'prompt-hold-to-bail' };
  return { action: context === 'foot' ? 'mount' : 'dismount-or-exit' };
}

export const AIRCRAFT = {
  plane: { stallKmh: 95, cruiseKmh: 220, ejectorSeat: true, fuelFireDelayS: 6 },
  helicopter: { stallKmh: 0, cruiseKmh: 160, ejectorSeat: false, fuelFireDelayS: 5 },
  parachuteMinDeployM: 60,      // below this, opening does not save you
  parachuteDescentMs: 5.5,
  freefallTerminalMs: 53,       // spread-eagle pose brakes below this (poses wave)
};

export function aircraftCrash({ type, impactKmh, angleDeg, fuelPct }) {
  const energy = impactKmh * Math.sin(Math.max(angleDeg, 4) * Math.PI / 180);
  if (energy >= 130) return { outcome: 'totaled-impact', billCounts: false, category: 'totaled' };
  const fire = fuelPct > 15 && energy >= 45;
  return {
    outcome: fire ? 'crash-fire-escape-window' : 'crash-survivable',
    billCounts: true, category: 'bone-bill',
    escapeWindowS: fire ? AIRCRAFT[type].fuelFireDelayS : null,
    severity: Math.min(1, energy / 130),
  };
}

export function blastPsi({ yieldKg, distanceM, confined = false }) {
  const d = Math.max(distanceM, 0.5);
  const scaled = d / Math.cbrt(Math.max(yieldKg, 0.01));
  let psi = 340 / Math.pow(scaled + 1.2, 2.2); // game curve through CDC anchors
  if (confined) psi *= 1.8; // inside vehicle/building is worse (CDC)
  return Math.round(psi * 10) / 10;
}

export const BLAST_TIERS = [
  { tier: 0, name: 'knocked-around', minPsi: 0, bill: 0 },
  { tier: 1, name: 'eardrum-concussion', minPsi: 5, bill: 8500 },
  { tier: 2, name: 'blast-lung-organs', minPsi: 15, bill: 96000 },
  { tier: 3, name: 'critical-survivor', minPsi: 35, bill: 385000 },
  { tier: 4, name: 'shredded-totaled', minPsi: 55, bill: 0 }, // separate category
];

export function blastOutcome({ yieldKg, distanceM, confined = false, shielded = false }) {
  let psi = blastPsi({ yieldKg, distanceM, confined });
  if (shielded) psi = Math.round(psi * 0.45 * 10) / 10; // engine block/wall cover
  const t = [...BLAST_TIERS].reverse().find(x => psi >= x.minPsi);
  const totaled = t.tier === 4 && !OWNER_DECISION.shreddedCountsBill;
  return {
    psi, tier: t.tier, name: t.name,
    category: totaled ? 'totaled' : 'bone-bill',
    billCounts: !totaled, billDollars: totaled ? 0 : t.bill,
    throwMs: Math.min(28, psi * 0.55), // tertiary blast: thrown, bones on landing
    ranked: !totaled, // shredded runs never enter ranked bill boards
  };
}

export function severOutcome(part) {
  if (part === 'head') return { category: OWNER_DECISION.headSeveredCountsBill ? 'bone-bill' : 'totaled',
    billCounts: OWNER_DECISION.headSeveredCountsBill, billDollars: 0, ranked: OWNER_DECISION.headSeveredCountsBill };
  const limbBill = { arm: 148000, leg: 196000, hand: 92000, foot: 88000 }[part] || 100000;
  return { category: 'bone-bill', billCounts: OWNER_DECISION.survivedAmputationCountsBill,
    billDollars: OWNER_DECISION.survivedAmputationCountsBill ? limbBill : 0,
    ranked: OWNER_DECISION.survivedAmputationCountsBill,
    note: 'survived amputation = body-damage bill + prosthetic cosmetic unlock' };
}

