// M-Endorphin arena camera system — pure math, no renderer dependency.
// Vectors are [x,y,z] in three.js/glTF Y-up arena coords (metres).
// Every parameter is labelled: [measured] held 2K26 mesh, [bannon] held
// Bannon-game updateCamera (bannon_gameplay.html L15793-15918, audit
// GAMEPLAY_AUDIT.md S14), [derived] computed from measured arena,
// [tuned] director choice with no held source (PARTIAL, see fetch list).
//
// Arena orientation [measured]: titantron glTF z -31.90..-34.05 (entrance
// end, -Z); barricade x +-6.213, z -8.559..+8.800; mat top y 1.0668,
// rope line +-2.516, top rope y 2.32, post centres (+-2.9425,+-2.9425),
// LED post outer +-3.0505. Hard-cam convention: opposite the entrance,
// elevated, titantron behind the ring in frame => camera on +Z looking -Z.
// (Previous arena proof cam (6.5,4.4,-8.2) sat on the entrance side.)

export const ARENA = {
  matTopY: 1.0668,            // [measured] ring_mat top
  matHalf: 2.9797,            // [measured]
  ropeLine: 2.516,            // [measured] rope half-length 2.5158
  ropeHeights: [1.52, 1.92, 2.32], // [measured] matTop+0.45/0.85/1.25, rounded
  postCenter: 2.9425,         // [measured] corner_post centre / LED bones
  apronOuter: 3.1,            // [measured]
  barricadeHalfX: 6.213,      // [measured]
  barricadeZ: [-8.559, 8.800],// [measured] entrance side / hard-cam side
  titantronZ: [-34.05, -31.90],// [measured] entrance end
  floorHalf: [35.2, 57.72],   // [measured]
};

export const CAM = {
  baseFovDeg: 50,             // [bannon] PerspectiveCamera(50,...) L14785
  punchFovDeg: 9,             // [bannon] fov = base - punch*9
  hardHeightAboveMat: 4.5,    // [bannon] tgtY = 4.5 + floorY (3.8 low action)
  hardLowHeightAboveMat: 3.8, // [bannon]
  lookAboveMat: 1.05,         // [bannon] lookHeight (0.7 low action)
  lookLowAboveMat: 0.7,       // [bannon]
  sepDistBase: 5.5, sepDistK: 0.55, sepDistMin: 6.0, sepDistMax: 10.5, // [bannon] dist=clamp(5.5+sep*.55,6,10.5)
  hardZBase: 6.5, hardZK: 0.48, // [bannon] hardZ = 6.5 + dist*0.48
  lerpPos: 2.5, lerpLook: 3.5,  // [bannon] broadcast smoothing rates /s
  lerpPosAction: 3.0, lerpLookAction: 4.0, // [bannon]
  margin: 1.12,               // [tuned] fit-bounds padding
  minShotSec: 1.6,            // [tuned] director minimum hold before a cut
  closeUpFovDeg: 38,          // [tuned] contact/knockdown punch-in
  replayFovDeg: 42,           // [derived] arena proof cam fov (arena.html)
  ropeClearance: 0.35,        // [derived] keep eye this far outside rope box / above top rope
};

// ---- vector helpers ----
const sub=(a,b)=>[a[0]-b[0],a[1]-b[1],a[2]-b[2]];
const add=(a,b)=>[a[0]+b[0],a[1]+b[1],a[2]+b[2]];
const scale=(a,s)=>[a[0]*s,a[1]*s,a[2]*s];
const len=a=>Math.hypot(a[0],a[1],a[2]);
const clamp=(v,lo,hi)=>Math.max(lo,Math.min(hi,v));
const lerp=(a,b,t)=>a+(b-a)*t;
const lerpV=(a,b,t)=>[lerp(a[0],b[0],t),lerp(a[1],b[1],t),lerp(a[2],b[2],t)];

/** Bounding sphere of all fighters (fixes Bannon B6: frames fighters 3+ too).
 *  fighter = {pos:[x,z] or [x,y,z] feet, height=1.8, radius=0.35, down=false} */
export function frameBounds(fighters, matTopY = ARENA.matTopY) {
  if (!fighters?.length) return { center: [0, matTopY + CAM.lookAboveMat, 0], radius: 1.5 };
  const pts = [];
  for (const f of fighters) {
    const p = f.pos.length === 2 ? [f.pos[0], matTopY, f.pos[1]] : f.pos;
    const h = f.down ? 0.45 : (f.height ?? 1.8);       // [derived] down body ~0.45 tall
    const r = f.radius ?? 0.35;
    pts.push(add(p, [-r, 0, -r]), add(p, [r, h, r]), add(p, [-r, h, r]), add(p, [r, 0, -r]));
    if (f.down) pts.push(add(p, [0.9, 0.2, 0]), add(p, [-0.9, 0.2, 0])); // body length on mat
  }
  const mn = [0,1,2].map(i => Math.min(...pts.map(p => p[i])));
  const mx = [0,1,2].map(i => Math.max(...pts.map(p => p[i])));
  const center = mn.map((v,i)=>(v+mx[i])/2);
  const radius = Math.max(0.6, len(sub(mx, mn)) / 2);
  return { center, radius, min: mn, max: mx };
}

/** Exact fit distance for a bounding sphere: replaces Bannon's portrait
 *  "+4.5m" hack — aspect<1 automatically needs more distance. */
export function fitDistance(radius, fovDeg, aspect, margin = CAM.margin) {
  const vHalf = (fovDeg * Math.PI / 180) / 2;
  const hHalf = Math.atan(Math.tan(vHalf) * aspect);
  return (radius * margin) / Math.sin(Math.min(vHalf, hHalf));
}

/** Bannon separation distance, kept as the hard-cam floor. */
export function separationDistance(sep) {
  return clamp(CAM.sepDistBase + sep * CAM.sepDistK, CAM.sepDistMin, CAM.sepDistMax);
}

function sepOf(fighters) {
  let s = 0;
  for (let i = 0; i < fighters.length; i++)
    for (let j = i + 1; j < fighters.length; j++) {
      const a = fighters[i].pos, b = fighters[j].pos;
      s = Math.max(s, Math.hypot(a[0]-b[0], (a.length===2?a[1]:a[2])-(b.length===2?b[1]:b[2])));
    }
  return s;
}

/** Shot solvers. Each returns {name,pos,look,fovDeg}. ctx={fighters,aspect,lowAction,event} */
export function hardCam(ctx) {
  const { center, radius } = frameBounds(ctx.fighters);
  const low = ctx.lowAction;
  const dist = Math.max(separationDistance(sepOf(ctx.fighters)),
                        fitDistance(radius, CAM.baseFovDeg, ctx.aspect ?? 16/9));
  // [bannon] hardZ formula, floored outside the hard-side barricade [measured 8.800]
  const z = Math.max(ARENA.barricadeZ[1] + 0.7, CAM.hardZBase + dist * CAM.hardZK);
  const y = ARENA.matTopY + (low ? CAM.hardLowHeightAboveMat : CAM.hardHeightAboveMat);
  return { name:'hard', pos:[center[0], y, z],
           look:[center[0], ARENA.matTopY + (low ? CAM.lookLowAboveMat : CAM.lookAboveMat), center[2]],
           fovDeg: CAM.baseFovDeg };
}

export function ringsideCam(ctx) {
  // [derived] tracking cam just outside the hard-side barricade, low:
  // barricade top y=1.105 [measured], eye above it, inside floor bounds.
  const { center, radius } = frameBounds(ctx.fighters);
  const need = fitDistance(radius, CAM.baseFovDeg, ctx.aspect ?? 16/9);
  // operator zone between apron (3.1) and barricade (8.800) [measured]
  const z = clamp(center[2] + need * 0.72, ARENA.apronOuter + 0.9, ARENA.barricadeZ[1] - 0.4);
  return { name:'ringside', pos:[center[0], ARENA.matTopY + 1.35, z],
           look:[center[0], center[1], center[2]], fovDeg: CAM.baseFovDeg };
}

export function closeUpCam(ctx) {
  // [derived] contact/knockdown: perpendicular to the pair axis, kept on the
  // hard-cam half (+Z) so cuts never cross the 180 line; outside rope box.
  const { center, radius } = frameBounds(ctx.fighters);
  const a = ctx.fighters[0]?.pos ?? [0,0], b = ctx.fighters[1]?.pos ?? a;
  const az = a.length===2?a[1]:a[2], bz = b.length===2?b[1]:b[2];
  let dir = [-(bz-az), 0, a[0]-b[0]];                    // perpendicular
  if (len(dir) < 1e-4) dir = [0,0,1];
  dir = scale(dir, 1/len(dir));
  if (dir[2] < 0) dir = scale(dir, -1);                  // stay +Z half
  if (dir[2] < 0.35) { dir = add(dir, [0,0,0.55]); dir = scale(dir, 1/len(dir)); } // bias off the 180 line
  const dist = clamp(fitDistance(radius, CAM.closeUpFovDeg, ctx.aspect ?? 16/9), 3.2, 7.5);
  let pos = add(center, scale(dir, dist)); pos[1] = ARENA.matTopY + 1.7;
  pos = pushOutsideRopes(pos);
  return { name:'closeup', pos, look:center, fovDeg: CAM.closeUpFovDeg };
}

export function replayCam(ctx, tSec = 0) {
  // [derived] slow orbit from the entrance-side corner (opposite hard cam),
  // elevated over the top rope; used only in replay state, never live cuts.
  const { center, radius } = frameBounds(ctx.fighters);
  const swing = Math.sin(tSec * 0.25) * 0.35;              // slow drift [tuned]
  const base = Math.atan2(-0.55, -0.835) + swing;          // entrance-side corner dir (-X,-Z)
  const dist = clamp(fitDistance(radius, CAM.replayFovDeg, ctx.aspect ?? 16/9) * 1.05, 6, 13);
  const pos = [center[0] + Math.sin(base) * dist, ARENA.matTopY + 3.4, center[2] + Math.cos(base) * dist];
  return { name:'replay', pos: pushOutsideRopes(pos), look:center, fovDeg: CAM.replayFovDeg };
}

/** Rope volume the eye must not sit in / drift through [measured+clearance]. */
export const ROPE_BOX = {
  min: [-ARENA.ropeLine - CAM.ropeClearance, ARENA.matTopY, -ARENA.ropeLine - CAM.ropeClearance],
  max: [ ARENA.ropeLine + CAM.ropeClearance, ARENA.ropeHeights[2] + CAM.ropeClearance, ARENA.ropeLine + CAM.ropeClearance],
};
export function insideRopeBox(p) {
  return p.every((v,i)=> v > ROPE_BOX.min[i] && v < ROPE_BOX.max[i]);
}
export function pushOutsideRopes(p) {
  if (!insideRopeBox(p)) return p;
  const q = [...p];
  // cheapest exit: lift above top rope if near top, else push out +Z (hard side)
  if (ROPE_BOX.max[1] - q[1] < ROPE_BOX.max[2] - q[2]) q[1] = ROPE_BOX.max[1];
  else q[2] = ROPE_BOX.max[2];
  return q;
}
/** Segment vs rope box (slab test) — a smooth move crossing it must CUT. */
export function segmentCrossesRopes(a, b) {
  const d = sub(b, a); let t0 = 0, t1 = 1;
  for (let i = 0; i < 3; i++) {
    if (Math.abs(d[i]) < 1e-9) { if (a[i] < ROPE_BOX.min[i] || a[i] > ROPE_BOX.max[i]) return false; }
    else {
      let ta = (ROPE_BOX.min[i]-a[i])/d[i], tb = (ROPE_BOX.max[i]-a[i])/d[i];
      if (ta > tb) [ta, tb] = [tb, ta];
      t0 = Math.max(t0, ta); t1 = Math.min(t1, tb);
      if (t0 > t1) return false;
    }
  }
  return true;
}

// ---- director: cut logic over match-loop events ----
// Events from the match loop (Bannon: contact/knockdown/rope rebound/pin/
// submission/finisher economy, GAMEPLAY_AUDIT.md). Priorities [tuned];
// authored J_Cam tracks, when extracted, override via ctx.camJoint.
export const EVENT_SHOTS = {
  contact:    { shot:'closeup',  hold:1.8, priority:2 },
  knockdown:  { shot:'closeup',  hold:2.6, priority:3 },
  finisher:   { shot:'closeup',  hold:3.2, priority:4 },
  pin:        { shot:'ringside', hold:3.0, priority:4 },
  submission: { shot:'ringside', hold:3.0, priority:4 },
  ropeRun:    { shot:'hard',     hold:1.6, priority:1 }, // wide: keep both + ropes in frame
  replay:     { shot:'replay',   hold:4.0, priority:5 },
  entrance:   { shot:'ringside', hold:4.0, priority:5 }, // Bannon __camShot override slot
};
const SOLVERS = { hard:hardCam, ringside:ringsideCam, closeup:closeUpCam, replay:replayCam };

export class CameraDirector {
  constructor() {
    this.shot = 'hard'; this.shotAge = 99; this.holdUntil = 0; this.priority = 0;
    this.pos = null; this.look = null; this.fovDeg = CAM.baseFovDeg; this.time = 0;
    this.punch = 0; this.punchVel = 0;   // [bannon] critically damped spring k=125
  }
  onEvent(type) {
    const e = EVENT_SHOTS[type]; if (!e) return false;
    if (this.shotAge < CAM.minShotSec && e.priority <= this.priority) return false; // no thrash cuts
    this.shot = e.shot; this.shotAge = 0; this.priority = e.priority;
    this.holdUntil = this.time + e.hold;
    if (type === 'contact' || type === 'knockdown' || type === 'finisher') this.punchVel += 9.5 * 0.12; // [bannon] impulse, scaled [tuned]
    return true;
  }
  /** ctx: {fighters, aspect, lowAction, camJoint?:{pos,look,fovDeg,weight}} */
  update(dt, ctx) {
    this.time += dt; this.shotAge += dt;
    if (this.time > this.holdUntil && this.shot !== 'hard') {
      this.shot = 'hard'; this.shotAge = 0; this.priority = 0;   // return to hard cam
    }
    let target = SOLVERS[this.shot](ctx, this.time);
    if (ctx.camJoint?.weight > 0) {  // authored 2K J_Cam1/J_Cam2 sample [fetch-queued]
      const w = clamp(ctx.camJoint.weight, 0, 1);
      target = { name:'jcam', pos:lerpV(target.pos, ctx.camJoint.pos, w),
                 look:lerpV(target.look, ctx.camJoint.look, w),
                 fovDeg:lerp(target.fovDeg, ctx.camJoint.fovDeg ?? target.fovDeg, w) };
    }
    target.pos = pushOutsideRopes(target.pos);
    if (!this.pos) { this.pos = target.pos; this.look = target.look; }
    else if (segmentCrossesRopes(this.pos, target.pos) && len(sub(this.pos, target.pos)) > 2.5) {
      this.pos = target.pos; this.look = target.look;            // CUT, never drift through ropes
    } else {
      const kp = 1 - Math.exp(-CAM.lerpPos * dt), kl = 1 - Math.exp(-CAM.lerpLook * dt);
      this.pos = pushOutsideRopes(lerpV(this.pos, target.pos, kp));
      this.look = lerpV(this.look, target.look, kl);
    }
    // punch spring [bannon k=125, c=2*sqrt(k)] -> FOV kick
    const acc = -125 * this.punch - 2 * Math.sqrt(125) * this.punchVel;
    this.punchVel += acc * dt; this.punch += this.punchVel * dt;
    this.fovDeg = target.fovDeg - clamp(this.punch, -0.3, 0.6) * CAM.punchFovDeg;
    return { shot:this.shot, pos:this.pos, look:this.look, fovDeg:this.fovDeg };
  }
}
