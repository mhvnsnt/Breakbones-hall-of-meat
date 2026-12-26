// mat_physics.js — GLUE module. No held mat-dent system exists in the held
// trees (searched bannon-pack + m-endorphin-*: no mat/canvas dent code;
// Bannon catches bodies on Rapier trimesh/cuboid colliders only), so the
// dent model below is derived/glue on MEASURED geometry
// (out/parameters.json): mat 5.9593x5.9593, top y=1.0668, thickness 0.2,
// LED apron side length 5.56 height 1.0561 at |x|=3.03, apron outer 3.1,
// post span 6.101 (posts at +/-3.0505), barricade half [6.213,8.679].
// Steps: no measured steps piece held (inventory has apron/post/turnbuckle
// only); box from HELD Bannon code (bannon_gameplay.html bannonRestYAt:
// steps at (3.044,+/-3.044), top -0.203 rel mat top, footprint r 0.8) —
// labelled held-code/derived, fetch a measured steps piece to replace.
// Frame: three.js Y-up (arena.html). Pure JS, no deps, deterministic step(dt).
//
// DERIVED/GLUE dent parameters (no held source): dent depth per impact
// speed, spring freq/damping, spread, landing restitution. Sized so the
// held terminal impact speeds (K26_TERMINAL_DROPS: german -4.65 m/s,
// suplex8 -3.92 m/s, bannon_gameplay.html L301xx) dent ~0.09-0.10 m into
// the 0.2 m mat and recover in ~0.5 s with a small rebound bulge.

export const MAT_PARAMS = {
  // measured
  sizeM: 5.9593, halfM: 2.9797, topYM: 1.0668, thicknessM: 0.2,
  apronLengthM: 5.56, apronHeightM: 1.0561, apronFaceM: 3.03, apronOuterM: 3.1,
  postSpanM: 6.101, barricadeHalfM: [6.213, 8.679],
  // held-code (Bannon bannonRestYAt), not measured pieces
  stepsCenterM: [3.044, 3.044], stepsTopRelMatM: -0.203, stepsRadiusM: 0.8,
  // derived/glue
  gridN: 25, dentPerMps: 0.022, maxDentM: 0.16, refMassKg: 70,
  springOmega: 22, springZeta: 0.18, spread: 140, // neighbour coupling 1/s^2
  landingRestitution: 0.25, substepS: 1 / 240,
};
const P = MAT_PARAMS;

export class MatPhysics {
  constructor(opts = {}) {
    this.p = { ...P, ...opts };
    const n = this.p.gridN;
    this.dent = new Float64Array(n * n);   // downward depth, m (>=0 dent, <0 bulge)
    this.vel = new Float64Array(n * n);
    this.time = 0; this.lastImpact = null;
    // collision boxes from measured pieces: {name,center,half} AABB, Y-up
    const a = this.p;
    this.boxes = [
      { name: 'mat', center: [0, a.topYM - a.thicknessM / 2, 0],
        half: [a.halfM, a.thicknessM / 2, a.halfM], source: 'measured ring_mat.glb' },
      ...[0, 1, 2, 3].map(i => { // LED apron sides, instanced x4 rotated (measured)
        const rot = i % 2 === 1, sgn = i < 2 ? -1 : 1;
        const c = rot ? [sgn * a.apronFaceM, a.apronHeightM / 2, 0]
                      : [0, a.apronHeightM / 2, sgn * a.apronFaceM];
        const half = rot ? [(a.apronOuterM - a.halfM) / 2 + 0.05, a.apronHeightM / 2, a.apronLengthM / 2]
                         : [a.apronLengthM / 2, a.apronHeightM / 2, (a.apronOuterM - a.halfM) / 2 + 0.05];
        return { name: 'led_apron_' + i, center: c, half, source: 'measured led_apron.glb (top=height, base=floor: derived)' };
      }),
      ...[1, -1].map(s => ({ name: 'steps_' + (s > 0 ? 'p' : 'n'),
        center: [a.stepsCenterM[0], (a.topYM + a.stepsTopRelMatM) / 2, s * a.stepsCenterM[1]],
        half: [a.stepsRadiusM, (a.topYM + a.stepsTopRelMatM) / 2, a.stepsRadiusM],
        source: 'held Bannon bannonRestYAt code, NOT a measured piece — fetch-needed' })),
      ...[[a.postSpanM/2, a.postSpanM/2], [a.postSpanM/2, -a.postSpanM/2],
          [-a.postSpanM/2, a.postSpanM/2], [-a.postSpanM/2, -a.postSpanM/2]]
        .map((c, i) => ({ name: 'corner_post_' + i, center: [c[0], 2.4693 / 2, c[1]],
          half: [0.123, 2.4693 / 2, 0.123], source: 'measured led_corner_post.glb span/height; section from corner_post.glb' })),
    ];
  }
  _idx(x, z) { // grid coords, clamped
    const n = this.p.gridN, h = this.p.halfM;
    const gx = Math.min(n - 1, Math.max(0, (x + h) / (2 * h) * (n - 1)));
    const gz = Math.min(n - 1, Math.max(0, (z + h) / (2 * h) * (n - 1)));
    return [gx, gz];
  }
  dentAt(x, z) { // bilinear dent depth (m, +down)
    const n = this.p.gridN, [gx, gz] = this._idx(x, z);
    const x0 = Math.floor(gx), z0 = Math.floor(gz);
    const x1 = Math.min(n - 1, x0 + 1), z1 = Math.min(n - 1, z0 + 1);
    const fx = gx - x0, fz = gz - z0, d = this.dent;
    return (d[z0*n+x0]*(1-fx) + d[z0*n+x1]*fx) * (1-fz)
         + (d[z1*n+x0]*(1-fx) + d[z1*n+x1]*fx) * fz;
  }
  // surface height a body rests/lands on at (x,z): dented mat inside mat,
  // apron/steps box tops, else ringside floor y=0
  groundHeightAt(x, z) {
    if (Math.abs(x) <= this.p.halfM && Math.abs(z) <= this.p.halfM)
      return this.p.topYM - this.dentAt(x, z);
    let top = 0;
    for (const b of this.boxes) {
      if (b.name === 'mat' || b.name.startsWith('corner_post')) continue; // posts are obstacles, not ground
      if (Math.abs(x - b.center[0]) <= b.half[0] && Math.abs(z - b.center[2]) <= b.half[2])
        top = Math.max(top, b.center[1] + b.half[1]);
    }
    return top;
  }
  // landing impact: dent depth by impact velocity/mass (derived law above).
  // vy negative = falling. radius = contact patch radius m. Returns depth m.
  impact(x, z, vy, mass = 70, radius = 0.45) {
    const speed = Math.abs(vy);
    const depth = Math.min(this.p.maxDentM,
      this.p.dentPerMps * speed * Math.sqrt(mass / this.p.refMassKg));
    const n = this.p.gridN, h = this.p.halfM, cell = 2 * h / (n - 1);
    const sigma = Math.max(radius, cell);
    for (let j = 0; j < n; j++) for (let i = 0; i < n; i++) {
      const wx = -h + i * cell, wz = -h + j * cell;
      const d2 = (wx - x) ** 2 + (wz - z) ** 2;
      const w = Math.exp(-d2 / (2 * sigma * sigma));
      if (w < 0.01) continue;
      const k = j * n + i;
      this.dent[k] = Math.min(this.p.maxDentM, Math.max(this.dent[k], depth * w));
      this.vel[k] -= speed * 0.35 * w; // downward dent velocity (glue fraction)
    }
    this.lastImpact = { x, z, vy, mass, depth, time: this.time };
    return depth;
  }
  // body {pos:[x,y,z],vel:[x,y,z],mass,radius}: if it reaches the surface,
  // dent + rebound. Mutates vel/pos y. Returns event or null.
  applyLanding(body) {
    const surf = this.groundHeightAt(body.pos[0], body.pos[2]);
    const r = body.radius ?? 0;
    if (body.vel[1] < 0 && body.pos[1] - r <= surf) {
      const onMat = Math.abs(body.pos[0]) <= this.p.halfM && Math.abs(body.pos[2]) <= this.p.halfM;
      const depth = onMat ? this.impact(body.pos[0], body.pos[2], body.vel[1], body.mass ?? 70) : 0;
      const inbound = body.vel[1];
      body.pos[1] = surf + r;
      body.vel[1] = -inbound * this.p.landingRestitution;
      return { surfaceY: surf, dentDepth: depth, inboundVy: inbound, reboundVy: body.vel[1] };
    }
    return null;
  }
  step(dt) {
    let remain = Math.min(dt, 0.1);
    while (remain > 1e-9) {
      const h = Math.min(this.p.substepS, remain); remain -= h; this.time += h;
      const n = this.p.gridN, d = this.dent, v = this.vel, p = this.p;
      const acc = new Float64Array(n * n);
      for (let j = 0; j < n; j++) for (let i = 0; i < n; i++) {
        const k = j * n + i;
        let lap = 0, cnt = 0;
        if (i > 0) { lap += d[k-1] - d[k]; cnt++; }
        if (i < n-1) { lap += d[k+1] - d[k]; cnt++; }
        if (j > 0) { lap += d[k-n] - d[k]; cnt++; }
        if (j < n-1) { lap += d[k+n] - d[k]; cnt++; }
        acc[k] = -(p.springOmega**2) * d[k] - 2 * p.springZeta * p.springOmega * v[k]
               + p.spread * (cnt ? lap / cnt : 0);
      }
      for (let k = 0; k < n * n; k++) {
        v[k] += acc[k] * h; d[k] += v[k] * h;
        if (d[k] > p.maxDentM) { d[k] = p.maxDentM; v[k] = Math.min(v[k], 0); }
        if (d[k] < -0.03) { d[k] = -0.03; v[k] = Math.max(v[k], 0); } // rebound bulge cap (glue)
      }
    }
  }
  maxDent() { let m = 0; for (const d of this.dent) m = Math.max(m, d); return m; }
  // render API: per-vertex Y offsets (row-major gridN x gridN, x fastest),
  // arena.html applies to a subdivided mat-top plane at y=topYM
  vertexOffsets() { const o = new Float32Array(this.dent.length);
    for (let k = 0; k < o.length; k++) o[k] = -this.dent[k]; return o; }
  reset() { this.dent.fill(0); this.vel.fill(0); this.time = 0; this.lastImpact = null; }
}
export default MatPhysics;
