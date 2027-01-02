// Skate (2007) wipeout taxonomy + readable literals — Muse Fringe, Jan 1 2027.
// Source read: bases/skate/sk8pcport/source/sk8/code/physics/systems/physicswipeout.h
// (eWipeoutState, WipeoutType 0-22), physics/phystypes.h (kUpdateTime),
// physics/states/wipeoutground.cpp (kMaxWipeoutImpulseFrames),
// physics/states/physicsground.cpp (kDotToStopPush), mods/highcam/src/highcam.cpp.
// PLAIN: most Skate tuning (gravity, push DV, ollie heights, camera params,
// flick patterns) is attribute-collection data in retail game files, NOT
// literals in the decomp. No values invented here; thresholds below are
// Breakbones design values, labeled as such.
export const SKATE1 = Object.freeze({
  updateTime: 0.0166666675,          // kUpdateTime, 1/60
  maxWipeoutImpulseFrames: 21,       // kMaxWipeoutImpulseFrames
  dotToStopPush: -0.75,              // kDotToStopPush
  highCam: Object.freeze({ offBoardBlendTime: 0.5, anchorOffsetStep: 0.7/12,
    carryTime: 0.5, lowOllieAirTime: 0.2, lowOllieHeight: 1.0 }),
});
export const WIPEOUT_STATES = Object.freeze(['NOSTATE','GROUND','AIR','GRIND']);
// Named types read from header; unnamed indices stay unknown, never invented.
export const WIPEOUT_TYPES = Object.freeze({
  0:'SkeletonContact', 2:'DeckAcceleration', 3:'DeckFlipped',
  5:'BadAngleLanding', 6:'HeavyLanding', 7:'VehicleCollision',
  11:'OffBalance', 15:'UpsideDownFalling', 18:'SkeletonSquashed' });
export const NUM_WIPEOUT_TYPES = 23;
// Breakbones trigger mapping (design thresholds, not Skate literals):
export function classifyWipeout(s = {}) {
  const { state='GROUND', deckFlipped=false, landingAngleDeg=0, impactSpeed=0,
    vehicleHit=false, upsideDown=false, balance=1 } = s;
  if (vehicleHit) return { type:7, name:WIPEOUT_TYPES[7], state };
  if (deckFlipped) return { type:3, name:WIPEOUT_TYPES[3], state };
  if (upsideDown) return { type:15, name:WIPEOUT_TYPES[15], state };
  if (landingAngleDeg > 55) return { type:5, name:WIPEOUT_TYPES[5], state };
  if (impactSpeed > 14) return { type:6, name:WIPEOUT_TYPES[6], state };
  if (balance < 0.25) return { type:11, name:WIPEOUT_TYPES[11], state };
  return null;
}
