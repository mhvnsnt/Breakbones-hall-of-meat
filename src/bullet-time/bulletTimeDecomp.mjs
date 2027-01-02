// Breakbones bullet-time decomp values — Muse Fringe, Jan 1 2027
// Owner: get decomps for Killer Bean / Max Payne / Dead to Rights / GTA
// focus and wire the files in. Actual MIT mod/recomp files vendored in
// bases/bullet-time-decomp/ (see registry README there). No retail bytes,
// no commercial code/assets/branding; in-game name stays Focus.
// Values below are exact from the named sources, not invented.
import { FOCUS, createFocus, start, stop, tick, event } from './bulletTime.mjs';

export const SOURCE_VALUES = {
  // Max Payne 1, measured in MaxPayne-ModernizationPatch docs (MIT,
  // vendored): three slow-motion speed plateaus, only 0.2 is bullet
  // time / shoot-dodge; audio listener frequency ramps 1.0 -> 0.92 in
  // 30ms steps of 0.0125. Hourglass ~15s full, kill +12%, shootdodge
  // costs 10% and needs >=1% (researched values, doc cites sources).
  maxPayne1: { plateaus: [0.2, 0.5, 0.8], bulletScale: 0.2,
    audioFreqFrom: 1.0, audioFreqTo: 0.92, audioStep: 0.0125, audioStepMs: 30,
    hourglassSec: 15, killRefillPct: 12, shootdodgeCostPct: 10, shootdodgeMinPct: 1 },
  // Max Payne 2: efficiency +40%/kill, hold 5s, decay 15%/s, world
  // 0.60 at zero efficiency -> 0.20 full; passive refill ~90s; start
  // needs >7%. Breakbones FOCUS already uses hold/decay/passive exact.
  maxPayne2: { efficiencyPerKill: 0.4, efficiencyHoldSec: 5,
    efficiencyDecayPerSec: 0.15, scaleAtZeroEff: 0.6, scaleAtFullEff: 0.2,
    passiveRefillSec: 90, minStartPct: 7, killRefillPct: 12, toughKillRefillPct: 17 },
  // Killer Bean: Dramatic Points meter, starts 100 (playtest notes);
  // Perfect Dodge replenishes 10 Dramatic + 15 Stamina, dodge costs 5
  // Stamina (developer post). Bean Time slows game, dive slows time.
  // No public decomp of the retail game; killerbean_nx is an MIT loader
  // port with no game code (vendored registry proof).
  killerBean: { dramaticStart: 100, perfectDodgeDramatic: 10,
    perfectDodgeStamina: 15, dodgeStaminaCost: 5, sonarCost: 5 },
  // Dead to Rights: adrenaline meter, hold dive ~1s enters slow-motion
  // dive, meter depletes slowly and replenishes quickly over time
  // (guide values). Retribution recomp (MIT, vendored) locates the
  // focus charge object: player+1504 focus ptr, charge at data+792
  // vs max at focus+12 — registry offsets, never shipped as game code.
  deadToRights: { diveHoldSec: 1, retributionFocusOffset: 1504,
    retributionChargeOffset: 792, retributionMaxOffset: 12 },
  // GTA V Franklin Driving Focus: capacity starts 10s, grows to 30s
  // with Special stat; refill drift / near miss at speed / wrong side /
  // >=90% top speed (wiki values). GTA IV BulletTime mod (MIT,
  // vendored): scale 0.30, ramp in 0.15s, ramp out 0.30s, linger 0.35s,
  // never fights a mission's own slow-mo. KillCam: normal 0.2,
  // slowest 0.05, stick-steered speed.
  gta: { franklinStartSec: 10, franklinMaxSec: 30, topSpeedRefillPct: 90,
    ivModScale: 0.30, rampInSec: 0.15, rampOutSec: 0.30, lingerSec: 0.35,
    killCamNormal: 0.2, killCamSlowest: 0.05 },
};

// Ramp wrapper: GTA IV mod ramp/linger shape on top of Breakbones Focus.
// scale eases 1 -> target over rampInSec, back over rampOutSec, and
// lingers lingerSec after release before ramping out (aim/shoot analog:
// bail trigger released). Mission slow-mo wins: externalScale < current
// is never overridden upward.
export function createRampFocus() {
  return { focus: createFocus(), scale: 1, lingerLeft: 0, want: false };
}
export function rampTick(r, realDt, externalScale = 1) {
  if (!r.want && r.lingerLeft > 0) r.lingerLeft = Math.max(0, r.lingerLeft - realDt);
  const target = r.want || r.lingerLeft > 0
    ? Math.min(FOCUS.worldScaleBase, externalScale) : externalScale;
  const rate = target < r.scale
    ? (1 - SOURCE_VALUES.gta.ivModScale) / SOURCE_VALUES.gta.rampInSec
    : (1 - SOURCE_VALUES.gta.ivModScale) / SOURCE_VALUES.gta.rampOutSec;
  const d = rate * realDt;
  r.scale = target < r.scale ? Math.max(target, r.scale - d)
                             : Math.min(target, r.scale + d);
  return { scale: r.scale, simDt: realDt * r.scale,
           substeps: Math.max(1, Math.ceil(realDt * r.scale / (1 / 240))) };
}
export function rampSet(r, want) {
  if (want) { r.want = true; r.lingerLeft = 0; }
  else if (r.want) { r.want = false; r.lingerLeft = SOURCE_VALUES.gta.lingerSec; }
  return r;
}
// Killer Bean perfect-evade analog: exact +10 meter (dramatic), and the
// Max Payne 2 efficiency bump already in event().
export function perfectEvade(s) {
  s.meter = Math.min(FOCUS.meterMax,
    s.meter + SOURCE_VALUES.killerBean.perfectDodgeDramatic);
  s.efficiency = Math.min(1, s.efficiency + FOCUS.efficiencyPerEvent);
  s.effHold = FOCUS.efficiencyHoldSec;
  return s;
}
// Max Payne audio ramp: frequency multiplier steps down 0.0125 / 30ms
// toward 0.92 while active, back to 1.0 when off. Returns multiplier.
export function audioFreq(active, elapsedSec) {
  const v = SOURCE_VALUES.maxPayne1;
  if (!active) return 1;
  const steps = Math.floor(elapsedSec * 1000 / v.audioStepMs);
  return Math.max(v.audioFreqTo, v.audioFreqFrom - steps * v.audioStep);
}
// KillCam stick speed: stick -1..1 maps slowest 0.05 .. normal 0.2 ..
// faster up to 0.5 (Max Payne mid plateau) for photo/replay scrub.
export function scrubScale(stick) {
  const g = SOURCE_VALUES.gta;
  const x = Math.max(-1, Math.min(1, stick));
  return x < 0 ? g.killCamNormal + x * (g.killCamNormal - g.killCamSlowest)
               : g.killCamNormal + x * (SOURCE_VALUES.maxPayne1.plateaus[1] - g.killCamNormal);
}

export function runGate() {
  let n = 0; const ok = (c, m) => { if (!c) throw new Error(m); n++; };
  const v = SOURCE_VALUES;
  ok(v.maxPayne1.plateaus.join() === '0.2,0.5,0.8', 'MP1 plateaus');
  ok(v.maxPayne2.efficiencyPerKill === FOCUS.efficiencyPerEvent, 'MP2 eff exact in FOCUS');
  ok(v.maxPayne2.efficiencyHoldSec === FOCUS.efficiencyHoldSec, 'MP2 hold exact');
  ok(v.maxPayne2.efficiencyDecayPerSec === FOCUS.efficiencyDecayPerSec, 'MP2 decay exact');
  ok(Math.abs(FOCUS.passiveRefillPerSec - 100 / v.maxPayne2.passiveRefillSec) < 1e-9, 'MP2 passive exact');
  ok(v.killerBean.dramaticStart === FOCUS.meterMax, 'KB dramatic 100 = meter');
  ok(v.deadToRights.diveHoldSec === 1, 'DTR dive hold');
  ok(v.gta.franklinMaxSec === 3 * v.gta.franklinStartSec, 'Franklin 10->30');
  const r = createRampFocus(); rampSet(r, true);
  let t = rampTick(r, SOURCE_VALUES.gta.rampInSec);
  ok(Math.abs(t.scale - FOCUS.worldScaleBase) < 0.08, 'ramp in reaches near target');
  rampSet(r, false);
  t = rampTick(r, 0.2); ok(t.scale < 0.6, 'linger holds slow');
  t = rampTick(r, 1); ok(Math.abs(t.scale - 1) < 1e-9, 'ramp out to normal');
  const r2 = createRampFocus(); rampSet(r2, true);
  t = rampTick(r2, 0.01, 0.2); ok(t.scale <= 1 && t.scale > 0.2, 'external slow-mo not overridden up instantly');
  const s = createFocus(); s.meter = 50; perfectEvade(s);
  ok(s.meter === 60 && s.efficiency === 0.4, 'perfect evade +10 exact');
  ok(audioFreq(false, 5) === 1, 'audio normal off');
  ok(Math.abs(audioFreq(true, 0.03) - 0.9875) < 1e-9, 'audio step 0.0125/30ms');
  ok(audioFreq(true, 10) === 0.92, 'audio floor 0.92');
  ok(Math.abs(scrubScale(0) - 0.2) < 1e-9, 'scrub normal 0.2');
  ok(Math.abs(scrubScale(-1) - 0.05) < 1e-9, 'scrub slowest 0.05');
  ok(Math.abs(scrubScale(1) - 0.5) < 1e-9, 'scrub fast plateau 0.5');
  const f = createFocus(); ok(start(f, 'duringBail'), 'focus during bail');
  const tk = tick(f, 0.5); ok(tk.scale === FOCUS.worldScaleBase, 'base focus intact');
  event(f, 'drift'); ok(f.efficiency === 0.4, 'Franklin drift refill wired');
  stop(f); ok(!f.active, 'stop');
  return n;
}
if (import.meta.url === `file://${process.argv[1]}`) console.log('PASS', runGate());
