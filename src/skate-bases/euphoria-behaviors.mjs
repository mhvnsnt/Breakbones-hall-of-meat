// Euphoria-style active-ragdoll behavior taxonomy — Muse Fringe, Jan 1 2027.
// Behavior names/system shape from public Euphoria modding documentation
// (balance/stagger/brace/catch-fall/windmill/grab/writhe/get-up family);
// implementation is original Breakbones code, no retail tuning data.
// Bases: bases/gta-euphoria/gta4-reversed (phBound/phConstraint modules),
// bases/gta-euphoria/mod-GTA-Euphoria-Physics (MIT FiveM script reference).
export const EUPHORIA_BEHAVIORS = Object.freeze([
  'balance','stagger','brace','catchFall','windmill','grab','writhe','getUp','limp']);
export function selectEuphoriaBehavior(s = {}) {
  const { airborne=false, contact=false, speed=0, impact=0, broken=0, conscious=true, nearGrab=false } = s;
  if (!conscious) return contact ? 'writhe' : 'limp';
  if (airborne && speed > 6) return 'windmill';
  if (airborne && nearGrab) return 'grab';
  if (airborne) return 'brace';
  if (contact && impact > 14) return broken > 0 ? 'writhe' : 'catchFall';
  if (contact && speed > 4) return 'stagger';
  if (contact && speed > 0.8) return 'balance';
  if (contact) return 'getUp';
  return 'balance';
}
// Muscle tension per behavior: 0 limp .. 1 fully braced (active ragdoll dial).
export const BEHAVIOR_TENSION = Object.freeze({ balance:.7, stagger:.55, brace:.9,
  catchFall:.85, windmill:.6, grab:.95, writhe:.25, getUp:.8, limp:0 });
