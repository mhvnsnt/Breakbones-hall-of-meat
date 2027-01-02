// Breakbones mobile controls / unified mount / aircraft / blast-bill tiers
// Owner Jan 1 2027 22:48 CST: mobile taunt controls (D-pad -> touch),
// Skate-translated buttons, jump/run, ONE mount button for board/bike/pogo/
// car/etc, maybe planes/helis, explosion shred vs survive.
// Owner ruling Jan 1 2027 22:57 CST: head off counts ranked (one clean
// body-damage event like limb off, huge bill); exploded/shredded into
// pieces = separate "Totaled" category, NOT ranked bone bill.
// Sources: GTA V controls (F/Triangle/Y enter-exit-bail same button, parachute
// auto-equip in aircraft, ejector seats), Skate Hall of Meat stick poses +
// D-pad taunts, CDC/NIOSH blast overpressure thresholds (eardrum ~5 psi,
// lung ~15 psi, 35-45 psi ~1% fatal, 55-65 psi ~99% fatal; pressure falls
// with cube root of distance). Mechanics/values only, no retail code/assets.
// Signed Muse Fringe.

export const OWNER_DECISION = {
  // Owner ruling Jan 1 22:57 CST.
  survivedAmputationCountsBill: true,   // limb off -> big bill line ranked
  headSeveredCountsBill: true,          // head off counts ranked (owner)
  headBillDollars: 250000,              // head-off body-damage bill line
  shreddedCountsBill: false,            // exploded into pieces -> Totaled
  aircraftAllowed: true,                // planes/helis in, crash rules below
};

// ---------- Mobile layout: same thumbs, context labels ----------
// Rule: physical button spots NEVER move between contexts (muscle memory,
// GTA enter/exit/bail = one button). Only label/icon/action remap.
// Menu law from open-world wave: preview >=45%, panel <=38%, no terminal.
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

// Right-thumb cluster, fixed positions. action per context.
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

// D-pad taunts -> mobile: TAP taunt = last-used taunt. HOLD taunt = radial
// wheel of the 4 loadout taunts, swipe up/down/left/right (same directions
// as the old D-pad slots), release fires. Airborne same, no extra buttons.
export function tauntInput({ holdMs, swipe = null, lastTaunt }) {
  if (holdMs < 220) return { fire: lastTaunt, via: 'tap-last' };
  const dir = swipe && ['up', 'down', 'left', 'right'].includes(swipe) ? swipe : null;
  return dir ? { fire: `loadout-${dir}`, via: 'hold-radial' } : { fire: null, via: 'wheel-open' };
}

// Left stick: move/steer on ground; airborne it IS the Skate pose stick
// (8-way flick/hold = loadout pose, release = Euphoria flail). One stick,
// context decides, exactly like console left-stick move -> HoM poses.
export function stickAction(context, angleDeg, magnitude) {
  if (magnitude < 0.35) return { action: context === 'airborne' ? 'flail' : 'idle' };
  if (context !== 'airborne') return { action: 'move', angleDeg, magnitude };
  const dirs = ['right', 'up-right', 'up', 'up-left', 'left', 'down-left', 'down', 'down-right'];
  const idx = Math.round(((angleDeg % 360) + 360) % 360 / 45) % 8;
  return { action: 'pose', slot: dirs[idx] };
}

// ---------- Unified mount ----------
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

// Nearest mountable inside its radius + facing cone wins; prompt shows verb
// + name ("Get in Roadster", "Step on board"). Occupied vehicle = jack
// (Grand Theft Auto achievement path), owned = never jack.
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

// Mount button semantics: tap stopped = on/in or off/out (door). Hold while
// moving = bail. Aircraft: tap low/slow = exit, hold or high/fast = eject.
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

// ---------- Aircraft crash / bail ----------
export const AIRCRAFT = {
  plane: { stallKmh: 95, cruiseKmh: 220, ejectorSeat: true, fuelFireDelayS: 6 },
  helicopter: { stallKmh: 0, cruiseKmh: 160, ejectorSeat: false, fuelFireDelayS: 5 },
  parachuteMinDeployM: 60,      // below this, opening does not save you
  parachuteDescentMs: 5.5,
  freefallTerminalMs: 53,       // spread-eagle pose brakes below this (poses wave)
};

// Crash outcome from impact speed + angle + fuel. Survivable crash = huge
// bone bill (the fun). Fire/explosion after delay = escape window, then
// blast tiers decide. Direct high-energy impact = totaled, separate board.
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

// ---------- Blast / explosion injury tiers ----------
// Overpressure psi at distance: cube-root scaling (CDC/NIOSH). Yield in kg
// TNT-equivalent game units: car fuel fireball ~8, plane crash fireball ~60.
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

// Amputation / decapitation ruling (owner Jan 1 22:57 CST): head off
// ranked; shredded into pieces Totaled (blastOutcome tier 4).
export function severOutcome(part) {
  if (part === 'head') return { category: OWNER_DECISION.headSeveredCountsBill ? 'bone-bill' : 'totaled',
    billCounts: OWNER_DECISION.headSeveredCountsBill,
    billDollars: OWNER_DECISION.headSeveredCountsBill ? OWNER_DECISION.headBillDollars : 0,
    ranked: OWNER_DECISION.headSeveredCountsBill,
    note: 'head off counts ranked body-damage bill (owner ruling); shredded pieces Totaled' };
  const limbBill = { arm: 148000, leg: 196000, hand: 92000, foot: 88000 }[part] || 100000;
  return { category: 'bone-bill', billCounts: OWNER_DECISION.survivedAmputationCountsBill,
    billDollars: OWNER_DECISION.survivedAmputationCountsBill ? limbBill : 0,
    ranked: OWNER_DECISION.survivedAmputationCountsBill,
    note: 'survived amputation = body-damage bill + prosthetic cosmetic unlock' };
}

// ---------- Gate ----------
export function runGate() {
  let n = 0; const ok = (c, m) => { if (!c) throw new Error('FAIL ' + m); n++; };
  ok(TOUCH_RULES.minTargetDp >= 48 && TOUCH_RULES.centerClearPct >= 50, 'touch rules');
  ok(BUTTONS.every(b => CONTEXTS.every(c => b.actions[c])), 'every button every context');
  ok(new Set(BUTTONS.map(b => b.corner)).size === BUTTONS.length, 'fixed unique spots');
  ok(BUTTONS.find(b => b.id === 'mount').dp === 72, 'mount biggest');
  ok(tauntInput({ holdMs: 100, lastTaunt: 'flex' }).fire === 'flex', 'taunt tap last');
  ok(tauntInput({ holdMs: 400, swipe: 'up', lastTaunt: 'flex' }).fire === 'loadout-up', 'taunt radial up');
  ok(tauntInput({ holdMs: 400, lastTaunt: 'flex' }).fire === null, 'wheel open no fire');
  ok(stickAction('airborne', 90, 0.9).slot === 'up', 'pose stick up cannonball slot');
  ok(stickAction('airborne', 270, 0.9).slot === 'down', 'pose stick down spread slot');
  ok(stickAction('airborne', 90, 0.1).action === 'flail', 'release flail');
  ok(stickAction('foot', 90, 0.9).action === 'move', 'ground stick moves');
  ok(MOUNTABLES.length === 11 && MOUNTABLES.some(m => m.id === 'plane'), 'mountables incl aircraft');
  const r1 = resolveMount([{ id: 'skateboard', distanceM: 1.2, bearingDeg: 10 },
    { id: 'car', distanceM: 2.4, bearingDeg: 0, name: 'Roadster' }], 0);
  ok(r1.mount === 'skateboard' && /step on/i.test(r1.prompt), 'nearest board prompt');
  const r2 = resolveMount([{ id: 'car', distanceM: 2.0, bearingDeg: 20, occupied: true, name: 'Roadster' }], 0);
  ok(r2.jack && /^Jack/.test(r2.prompt), 'occupied jack prompt');
  const r3 = resolveMount([{ id: 'plane', distanceM: 3.0, bearingDeg: 0, name: 'Crop Duster' }], 0);
  ok(r3.parachuteAutoEquip, 'aircraft parachute auto equip');
  ok(resolveMount([{ id: 'car', distanceM: 2.0, bearingDeg: 170 }], 0).mount === null, 'behind cone rejected');
  ok(mountButton({ context: 'vehicle', speedKmh: 0, holdMs: 100 }).action === 'dismount-or-exit', 'tap exit door');
  ok(mountButton({ context: 'vehicle', speedKmh: 70, holdMs: 400 }).action === 'bail', 'hold moving bail');
  ok(mountButton({ context: 'aircraft', speedKmh: 220, altitudeM: 300, holdMs: 100 }).action === 'eject', 'aircraft eject');
  ok(mountButton({ context: 'aircraft', speedKmh: 0, altitudeM: 0, holdMs: 100 }).action === 'exit-door', 'parked plane exit');
  ok(aircraftCrash({ type: 'plane', impactKmh: 90, angleDeg: 12, fuelPct: 60 }).outcome === 'crash-survivable', 'shallow crash survivable bill');
  const cf = aircraftCrash({ type: 'plane', impactKmh: 160, angleDeg: 25, fuelPct: 80 });
  ok(cf.outcome === 'crash-fire-escape-window' && cf.escapeWindowS === 6, 'fire escape window');
  ok(aircraftCrash({ type: 'helicopter', impactKmh: 200, angleDeg: 80, fuelPct: 50 }).category === 'totaled', 'nose-in totaled');
  const far = blastOutcome({ yieldKg: 8, distanceM: 30 });
  ok(far.tier === 0 && far.billCounts, 'far blast knocked around');
  const mid = blastOutcome({ yieldKg: 8, distanceM: 6 });
  ok(mid.tier >= 1 && mid.billDollars > 0 && mid.ranked, 'mid blast bill ranked');
  const point = blastOutcome({ yieldKg: 60, distanceM: 2 });
  ok(point.tier === 4 && point.category === 'totaled' && !point.ranked && point.billDollars === 0, 'point blank shred totaled no bill');
  ok(blastPsi({ yieldKg: 8, distanceM: 4 }) > blastPsi({ yieldKg: 8, distanceM: 12 }), 'psi falls with distance');
  ok(blastOutcome({ yieldKg: 8, distanceM: 6, shielded: true }).psi < blastOutcome({ yieldKg: 8, distanceM: 6 }).psi, 'cover helps');
  ok(blastOutcome({ yieldKg: 8, distanceM: 6, confined: true }).psi > blastOutcome({ yieldKg: 8, distanceM: 6 }).psi, 'confined worse');
  ok(severOutcome('leg').billDollars === 196000 && severOutcome('leg').ranked, 'survived leg bill');
  ok(severOutcome('head').category === 'bone-bill' && severOutcome('head').ranked && severOutcome('head').billDollars === 250000, 'head off counts ranked');
  ok(AIRCRAFT.parachuteMinDeployM >= 50, 'parachute min altitude');
  return n;
}
if (import.meta.url === `file://${process.argv[1]}`) console.log('PASS ' + runGate());
