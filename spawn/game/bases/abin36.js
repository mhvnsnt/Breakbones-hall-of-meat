// Native 36-bone Skate 3 ABIN playback — Muse Fringe, Jan 1 2027.
// Format: decoded packs in crossgame-packs/breakbones-skate-abin-dec26/
// (index.json per bank; <kind>_<ordinal>_<NAME>.sqtbin = little-endian
// float32 frames x bones x [scale3, quat4 xyzw, trans3], 36 bones).
// ABIN format tooling reference: bases/skate/skate-3-trick-toolkit/skate3_anim/
// This module plays ALL 36 bones (no 36->17 joint collapse): local SQT ->
// world transform via hierarchy parents, per frame.
export const ABIN_BONES = 36;
export const ABIN_FLOATS_PER_BONE = 10; // scale3 quat4 trans3
export function parseSqtbin(buffer, frames, bones = ABIN_BONES) {
  const view = buffer instanceof Float32Array ? buffer
    : new Float32Array(buffer.buffer ?? buffer, buffer.byteOffset ?? 0, (buffer.byteLength ?? buffer.length) / 4);
  const expect = frames * bones * ABIN_FLOATS_PER_BONE;
  if (view.length < expect) throw new Error(`sqtbin too small: ${view.length} < ${expect} floats`);
  return view;
}
const qmul = (a, b) => [ // xyzw
  a[3]*b[0]+a[0]*b[3]+a[1]*b[2]-a[2]*b[1],
  a[3]*b[1]-a[0]*b[2]+a[1]*b[3]+a[2]*b[0],
  a[3]*b[2]+a[0]*b[1]-a[1]*b[0]+a[2]*b[3],
  a[3]*b[3]-a[0]*b[0]-a[1]*b[1]-a[2]*b[2]];
const qrot = (q, v) => { const [x,y,z,w]=q;
  const ix=w*v[0]+y*v[2]-z*v[1], iy=w*v[1]+z*v[0]-x*v[2], iz=w*v[2]+x*v[1]-y*v[0], iw=-x*v[0]-y*v[1]-z*v[2];
  return [ix*w+iw*-x+iy*-z-iz*-y, iy*w+iw*-y+iz*-x-ix*-z, iz*w+iw*-z+ix*-y-iy*-x]; };
// parents: array length=bones, parent index or -1 for root(s), parent-first order assumed checked.
export function frameWorldTransforms(floats, frame, parents, bones = ABIN_BONES) {
  if (parents.length !== bones) throw new Error(`hierarchy ${parents.length} != bones ${bones}`);
  const out = new Array(bones); const base = frame * bones * ABIN_FLOATS_PER_BONE;
  for (let b = 0; b < bones; b++) {
    const o = base + b * ABIN_FLOATS_PER_BONE;
    const scale = [floats[o], floats[o+1], floats[o+2]];
    let quat = [floats[o+3], floats[o+4], floats[o+5], floats[o+6]];
    const n = Math.hypot(...quat); if (!(n > 0)) throw new Error(`bone ${b} zero quat frame ${frame}`);
    quat = quat.map(v => v / n);
    const trans = [floats[o+7], floats[o+8], floats[o+9]];
    const p = parents[b];
    if (p == null || p < 0) { out[b] = { scale, quat, pos: trans }; continue; }
    if (p >= b) throw new Error(`hierarchy not parent-first at bone ${b} parent ${p}`);
    const pw = out[p];
    const scaled = [trans[0]*pw.scale[0], trans[1]*pw.scale[1], trans[2]*pw.scale[2]];
    const rp = qrot(pw.quat, scaled);
    out[b] = { scale: [scale[0]*pw.scale[0], scale[1]*pw.scale[1], scale[2]*pw.scale[2]],
      quat: qmul(pw.quat, quat), pos: [pw.pos[0]+rp[0], pw.pos[1]+rp[1], pw.pos[2]+rp[2]] };
  }
  return out;
}
export function validateClip(floats, frames, parents, bones = ABIN_BONES) {
  let maxQuatErr = 0, finite = true;
  for (let f = 0; f < frames; f++) {
    const w = frameWorldTransforms(floats, f, parents, bones);
    for (const t of w) { if (![...t.pos, ...t.quat].every(Number.isFinite)) finite = false;
      maxQuatErr = Math.max(maxQuatErr, Math.abs(Math.hypot(...t.quat) - 1)); }
  }
  return { frames, bones, finite, maxQuatErr, ok: finite && maxQuatErr < 1e-3 };
}
