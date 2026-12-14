import * as THREE from 'three';
import { PieceType, SpotLayout, SpotPiece, PIECE_SIZE } from './spotData';

/**
 * BUILDER WORLD — renders a SpotLayout as real skate-park pieces and
 * gives every piece AABB colliders in the same shape StuntWorld uses
 * ({ type:'box', center, size }), so GameCanvas can just spread
 * `builder.colliders` next to `world.colliders`.
 *
 * Conventions come from spotData.ts: piece y = absolute base height,
 * exit/downhill = -Z at rotY 0, scale multiplies footprint + height.
 *
 * Colliders: ramps / quarter / launcher / stairs are stepped boxes
 * (5-9 steps) so groundHeightAt() rides the slope instead of hitting a
 * wall. Rail = thin box at bar height only (posts are ride-through).
 * Ring + spawn have NO collider. Rotated pieces: the AABB footprint is
 * the exact rotated-box extent (|w·cos|+|d·sin| etc.), so 90° turns swap
 * x/z cleanly and diagonal angles inflate slightly — by design.
 *
 * Platform legs extend down to terrainHeightFn, so a raised deck reads
 * as a roof on supports. Other pieces sit exactly on their base y and
 * are assumed supported there (deck top, ground, ...).
 */

type Collider = { type: 'box'; center: THREE.Vector3; size: THREE.Vector3 };

/* ------------------------------------------------------------------ */
/* Canvas textures + shared materials (built once, never disposed)     */
/* ------------------------------------------------------------------ */

function canvasTex(size: number, draw: (c: CanvasRenderingContext2D, s: number) => void): THREE.CanvasTexture {
  const canvas = document.createElement('canvas');
  canvas.width = size; canvas.height = size;
  draw(canvas.getContext('2d')!, size);
  const tex = new THREE.CanvasTexture(canvas);
  tex.wrapS = THREE.RepeatWrapping;
  tex.wrapT = THREE.RepeatWrapping;
  tex.colorSpace = THREE.SRGBColorSpace;
  tex.anisotropy = 8;
  return tex;
}

function speckle(c: CanvasRenderingContext2D, s: number, n: number, colors: string[], aMax = 0.25) {
  for (let i = 0; i < n; i++) {
    c.fillStyle = colors[(Math.random() * colors.length) | 0];
    c.globalAlpha = 0.05 + Math.random() * aMax;
    const w = 1 + Math.random() * 3;
    c.fillRect(Math.random() * s, Math.random() * s, w, w);
  }
  c.globalAlpha = 1;
}

interface Mats {
  concrete: THREE.MeshStandardMaterial;
  concreteDark: THREE.MeshStandardMaterial;
  asphalt: THREE.MeshStandardMaterial;
  wood: THREE.MeshStandardMaterial;
  woodDark: THREE.MeshStandardMaterial;
  brick: THREE.MeshStandardMaterial;
  hazard: THREE.MeshStandardMaterial;
  chevron: THREE.MeshStandardMaterial;
  banner: THREE.MeshStandardMaterial;
  steel: THREE.MeshStandardMaterial;
  teal: THREE.MeshStandardMaterial;
  red: THREE.MeshStandardMaterial;
  amber: THREE.MeshStandardMaterial;
  blue: THREE.MeshStandardMaterial;
  glowCyan: THREE.MeshStandardMaterial;
  glowAmber: THREE.MeshStandardMaterial;
  glowWhite: THREE.MeshStandardMaterial;
  ringFilm: THREE.MeshBasicMaterial;
  ghost: THREE.MeshBasicMaterial;
}

let MATS: Mats | null = null;

function mats(): Mats {
  if (MATS) return MATS;
  const concreteTex = canvasTex(256, (c, s) => {
    c.fillStyle = '#9aa0a4'; c.fillRect(0, 0, s, s);
    speckle(c, s, 5000, ['#7d838a', '#b4babe', '#6b7178', '#c2c7ca'], 0.3);
    c.strokeStyle = 'rgba(40,44,48,0.5)'; c.lineWidth = 3;
    c.strokeRect(1, 1, s - 2, s - 2);
    c.strokeStyle = 'rgba(40,44,48,0.18)'; c.lineWidth = 1;
    for (let i = 0; i < 5; i++) {
      c.beginPath();
      let x = Math.random() * s, y = Math.random() * s;
      c.moveTo(x, y);
      for (let j = 0; j < 5; j++) { x += (Math.random() - 0.5) * 60; y += (Math.random() - 0.5) * 60; c.lineTo(x, y); }
      c.stroke();
    }
  });
  const asphaltTex = canvasTex(256, (c, s) => {
    c.fillStyle = '#33373e'; c.fillRect(0, 0, s, s);
    speckle(c, s, 6000, ['#454c57', '#22262c', '#59626e'], 0.3);
  });
  const woodTex = canvasTex(256, (c, s) => {
    c.fillStyle = '#9a6b3f'; c.fillRect(0, 0, s, s);
    for (let p = 0; p < 4; p++) {
      const y = (p * s) / 4;
      c.fillStyle = ['#a57647', '#8f6238', '#9a6b3f', '#85592f'][p];
      c.fillRect(0, y, s, s / 4);
      c.strokeStyle = 'rgba(60,38,18,0.8)'; c.lineWidth = 3;
      c.beginPath(); c.moveTo(0, y); c.lineTo(s, y); c.stroke();
      c.strokeStyle = 'rgba(70,45,20,0.35)'; c.lineWidth = 1;
      for (let i = 0; i < 7; i++) {
        const gy = y + 6 + Math.random() * (s / 4 - 12);
        c.beginPath(); c.moveTo(0, gy);
        c.bezierCurveTo(s * 0.3, gy + 3, s * 0.7, gy - 3, s, gy);
        c.stroke();
      }
    }
    speckle(c, s, 800, ['#6e4a26', '#bd8d55'], 0.2);
  });
  const brickTex = canvasTex(256, (c, s) => {
    c.fillStyle = '#8a8378'; c.fillRect(0, 0, s, s);
    const bh = 32, bw = 84;
    for (let row = 0; row * bh < s; row++) {
      const off = row % 2 ? -bw / 2 : 0;
      for (let x = off; x < s; x += bw) {
        c.fillStyle = ['#9c4a38', '#8c4030', '#a85540', '#93452f'][(Math.random() * 4) | 0];
        c.fillRect(x + 3, row * bh + 3, bw - 6, bh - 6);
      }
    }
    speckle(c, s, 1500, ['#5e2c20', '#c47a5e'], 0.2);
  });
  const hazardTex = canvasTex(128, (c, s) => {
    c.fillStyle = '#f5c518'; c.fillRect(0, 0, s, s);
    c.fillStyle = '#17181c';
    for (let i = -2; i < 6; i++) {
      c.beginPath();
      c.moveTo(i * 42, s); c.lineTo(i * 42 + 21, s); c.lineTo(i * 42 + 21 + s, 0); c.lineTo(i * 42 + s, 0);
      c.fill();
    }
  });
  const chevronTex = canvasTex(256, (c, s) => {
    c.fillStyle = '#1d2126'; c.fillRect(0, 0, s, s);
    speckle(c, s, 1200, ['#2c323a', '#12151a'], 0.3);
    c.fillStyle = '#f5c518';
    for (let r = 0; r < 3; r++) {
      const y = 34 + r * 78;
      c.beginPath();
      c.moveTo(s * 0.14, y + 44); c.lineTo(s * 0.5, y); c.lineTo(s * 0.86, y + 44);
      c.lineTo(s * 0.86, y + 72); c.lineTo(s * 0.5, y + 28); c.lineTo(s * 0.14, y + 72);
      c.fill();
    }
  });
  const bannerTex = canvasTex(256, (c, s) => {
    c.fillStyle = '#e11d48'; c.fillRect(0, 0, s, s);
    c.fillStyle = '#ffffff';
    c.font = '900 84px Arial, sans-serif';
    c.textAlign = 'center'; c.textBaseline = 'middle';
    c.fillText('START', s / 2, s / 2 - 18);
    c.font = '900 44px Arial, sans-serif';
    c.fillStyle = '#f5c518';
    c.fillText('▼ ▼ ▼', s / 2, s / 2 + 62);
    c.strokeStyle = '#ffffff'; c.lineWidth = 10; c.strokeRect(8, 8, s - 16, s - 16);
  });
  const std = (opts: THREE.MeshStandardMaterialParameters) => new THREE.MeshStandardMaterial(opts);
  MATS = {
    concrete: std({ map: concreteTex, roughness: 0.92 }),
    concreteDark: std({ map: concreteTex, color: 0x8b9096, roughness: 0.95 }),
    asphalt: std({ map: asphaltTex, roughness: 0.97 }),
    wood: std({ map: woodTex, roughness: 0.85 }),
    woodDark: std({ map: woodTex, color: 0x9a7a55, roughness: 0.9 }),
    brick: std({ map: brickTex, roughness: 0.95 }),
    hazard: std({ map: hazardTex, roughness: 0.8 }),
    chevron: std({ map: chevronTex, roughness: 0.75 }),
    banner: std({ map: bannerTex, roughness: 0.85, side: THREE.DoubleSide }),
    steel: std({ color: 0xc9d2da, roughness: 0.32, metalness: 0.88 }),
    teal: std({ color: 0x0e7c86, roughness: 0.55, metalness: 0.15 }),
    red: std({ color: 0xc22e3e, roughness: 0.55, metalness: 0.15 }),
    amber: std({ color: 0xf59e0b, roughness: 0.55, metalness: 0.15 }),
    blue: std({ color: 0x2563eb, roughness: 0.55, metalness: 0.15 }),
    glowCyan: std({ color: 0x22d3ee, emissive: 0x06b6d4, emissiveIntensity: 1.6, roughness: 0.3 }),
    glowAmber: std({ color: 0xfbbf24, emissive: 0xf59e0b, emissiveIntensity: 1.4, roughness: 0.3 }),
    glowWhite: std({ color: 0xffffff, emissive: 0xe8f6ff, emissiveIntensity: 1.1, roughness: 0.3 }),
    ringFilm: new THREE.MeshBasicMaterial({
      color: 0x22d3ee, transparent: true, opacity: 0.08,
      side: THREE.DoubleSide, depthWrite: false,
    }),
    ghost: new THREE.MeshBasicMaterial({
      color: 0x38bdf8, transparent: true, opacity: 0.38, depthWrite: false,
    }),
  };
  return MATS;
}

/* ------------------------------------------------------------------ */
/* Small geometry helpers (local space: base y=0, exit toward -Z)      */
/* ------------------------------------------------------------------ */

function box(parent: THREE.Object3D, m: THREE.Material,
             w: number, h: number, d: number, x: number, y: number, z: number): THREE.Mesh {
  const mesh = new THREE.Mesh(new THREE.BoxGeometry(w, h, d), m);
  mesh.position.set(x, y, z);
  mesh.castShadow = true;
  mesh.receiveShadow = true;
  parent.add(mesh);
  return mesh;
}

function cyl(parent: THREE.Object3D, m: THREE.Material, r: number, len: number,
             x: number, y: number, z: number, axis: 'x' | 'y' | 'z' = 'y', r2?: number): THREE.Mesh {
  const mesh = new THREE.Mesh(new THREE.CylinderGeometry(r2 ?? r, r, len, 18), m);
  if (axis === 'x') mesh.rotation.z = Math.PI / 2;
  if (axis === 'z') mesh.rotation.x = Math.PI / 2;
  mesh.position.set(x, y, z);
  mesh.castShadow = true;
  mesh.receiveShadow = true;
  parent.add(mesh);
  return mesh;
}

/** Steel tube between two points (handrails, braces). */
function tube(parent: THREE.Object3D, m: THREE.Material, r: number,
              a: THREE.Vector3, b: THREE.Vector3): THREE.Mesh {
  const dir = b.clone().sub(a);
  const len = dir.length();
  const mesh = new THREE.Mesh(new THREE.CylinderGeometry(r, r, len, 12), m);
  mesh.position.copy(a).addScaledVector(dir, 0.5);
  mesh.quaternion.setFromUnitVectors(new THREE.Vector3(0, 1, 0), dir.normalize());
  mesh.castShadow = true;
  parent.add(mesh);
  return mesh;
}

/** Wedge prism: low lip at +Z (height lipH), high back at -Z (height h). */
function wedgeGeo(w: number, h: number, d: number, lipH = 0.04): THREE.BufferGeometry {
  const x0 = -w / 2, x1 = w / 2, zF = d / 2, zB = -d / 2;
  // corners: A front-bottom, B back-bottom, C back-top, D front-lip (per side)
  const L = { A: [x0, 0, zF], B: [x0, 0, zB], C: [x0, h, zB], D: [x0, lipH, zF] };
  const R = { A: [x1, 0, zF], B: [x1, 0, zB], C: [x1, h, zB], D: [x1, lipH, zF] };
  const quads: number[][][] = [
    [L.D, R.D, R.C, L.C], // slope
    [L.B, R.B, R.C, L.C], // back
    [L.A, L.B, L.C, L.D], // left cheek
    [R.A, R.D, R.C, R.B], // right cheek
    [L.A, R.A, R.B, L.B], // bottom
    [L.A, L.D, R.D, R.A], // front lip face
  ];
  const pos: number[] = [];
  const uv: number[] = [];
  for (const q of quads) {
    for (const tri of [[0, 1, 2], [0, 2, 3]]) {
      for (const i of tri) {
        pos.push(q[i][0], q[i][1], q[i][2]);
        uv.push((q[i][0] + q[i][2]) / 2.4, (q[i][1] + q[i][2]) / 2.4);
      }
    }
  }
  const geo = new THREE.BufferGeometry();
  geo.setAttribute('position', new THREE.Float32BufferAttribute(pos, 3));
  geo.setAttribute('uv', new THREE.Float32BufferAttribute(uv, 2));
  geo.computeVertexNormals();
  return geo;
}

function wedge(parent: THREE.Object3D, m: THREE.Material, w: number, h: number, d: number,
               x: number, y: number, z: number): THREE.Mesh {
  const mesh = new THREE.Mesh(wedgeGeo(w, h, d), m);
  mesh.position.set(x, y, z);
  mesh.castShadow = true;
  mesh.receiveShadow = true;
  parent.add(mesh);
  return mesh;
}

/** Thin overlay lying on a wedge slope (painted riding surface). */
function slopeSkin(parent: THREE.Object3D, m: THREE.Material, w: number, h: number, d: number): THREE.Mesh {
  const len = Math.hypot(d, h);
  const mesh = box(parent, m, w, 0.06, len, 0, h / 2 + 0.03, 0);
  mesh.rotation.x = Math.atan2(h, d); // +Z end down, -Z lip up
  return mesh;
}

/* ------------------------------------------------------------------ */
/* Piece meshes                                                        */
/* ------------------------------------------------------------------ */

function buildRamp(g: THREE.Group, M: Mats): void {
  const { w, h, d } = PIECE_SIZE.ramp;
  wedge(g, M.concrete, w, h, d, 0, 0, 0);
  slopeSkin(g, M.teal, w - 0.5, h, d - 0.1);
  wedge(g, M.red, 0.22, h + 0.14, d, -(w / 2 - 0.11), 0, 0); // cheeks
  wedge(g, M.red, 0.22, h + 0.14, d, w / 2 - 0.11, 0, 0);
  cyl(g, M.steel, 0.07, w, 0, h + 0.03, -d / 2 + 0.06, 'x'); // coping pipe
  box(g, M.hazard, w - 0.4, 0.34, 0.06, 0, h - 0.28, -d / 2 - 0.02); // back stripe
}

/** Quarter profile: arc radius R, front (+Z) ground to vertical lip. */
const QUARTER_R = 2.5;
function quarterPoint(a: number): { y: number; z: number } {
  const { d } = PIECE_SIZE.quarter;
  return { y: QUARTER_R * (1 - Math.cos(a)), z: d / 2 - QUARTER_R * Math.sin(a) };
}

function buildQuarter(g: THREE.Group, M: Mats): void {
  const { w, d } = PIECE_SIZE.quarter;
  const top = QUARTER_R;
  const lipZ = d / 2 - QUARTER_R; // -0.8
  // Curved transition ribbon
  const segs = 16;
  const pos: number[] = [];
  const uv: number[] = [];
  const idx: number[] = [];
  for (let i = 0; i <= segs; i++) {
    const a = (i / segs) * (Math.PI / 2);
    const p = quarterPoint(a);
    pos.push(-w / 2, p.y, p.z, w / 2, p.y, p.z);
    uv.push(0, i / 3, w / 1.6, i / 3);
    if (i < segs) {
      const k = i * 2;
      idx.push(k, k + 1, k + 2, k + 1, k + 3, k + 2);
    }
  }
  const geo = new THREE.BufferGeometry();
  geo.setAttribute('position', new THREE.Float32BufferAttribute(pos, 3));
  geo.setAttribute('uv', new THREE.Float32BufferAttribute(uv, 2));
  geo.setIndex(idx);
  geo.computeVertexNormals();
  const surface = new THREE.Mesh(geo, M.concreteDark);
  surface.castShadow = true;
  surface.receiveShadow = true;
  g.add(surface);
  // Painted guide lines following the curve
  for (const gx of [-w / 2 + 0.45, w / 2 - 0.45]) {
    const pts: THREE.Vector3[] = [];
    for (let i = 0; i <= 10; i++) {
      const p = quarterPoint((i / 10) * (Math.PI / 2));
      pts.push(new THREE.Vector3(gx, p.y + 0.02, p.z));
    }
    const line = new THREE.Mesh(
      new THREE.TubeGeometry(new THREE.CatmullRomCurve3(pts), 20, 0.035, 8), M.amber);
    g.add(line);
  }
  // Side walls (profile shape), deck, back, coping
  const shape = new THREE.Shape();
  shape.moveTo(-d / 2, 0);
  for (let i = 0; i <= 12; i++) {
    const p = quarterPoint((i / 12) * (Math.PI / 2));
    shape.lineTo(-p.z, p.y);
  }
  shape.lineTo(d / 2, top);
  shape.lineTo(d / 2, 0);
  shape.closePath();
  const sideGeo = new THREE.ShapeGeometry(shape);
  for (const sx of [-w / 2, w / 2]) {
    const sideMat = new THREE.MeshStandardMaterial({
      color: 0x0e7c86, roughness: 0.6, side: THREE.DoubleSide,
    });
    sideMat.userData.ownMaterial = true; // disposed on rebuild (see disposeChildren)
    const side = new THREE.Mesh(sideGeo, sideMat);
    side.rotation.y = Math.PI / 2; // shape x -> -Z
    side.position.x = sx;
    side.castShadow = true;
    side.receiveShadow = true;
    g.add(side);
  }
  box(g, M.wood, w, 0.24, d / 2 - Math.abs(lipZ) + 0.1, 0, top - 0.12, (lipZ - d / 2) / 2); // deck
  box(g, M.concrete, w, top, 0.18, 0, top / 2, -d / 2 + 0.09); // back panel
  cyl(g, M.steel, 0.075, w, 0, top + 0.02, lipZ - 0.02, 'x'); // coping
}

function buildRail(g: THREE.Group, M: Mats): void {
  const { h, d } = PIECE_SIZE.rail;
  cyl(g, M.steel, 0.05, d, 0, h, 0, 'z'); // grind bar
  for (const pz of [-d / 2 + 0.25, 0, d / 2 - 0.25]) {
    cyl(g, M.steel, 0.04, h, 0, h / 2, pz, 'y');
    cyl(g, M.concreteDark, 0.17, 0.06, 0, 0.03, pz, 'y'); // foot plate
  }
  for (const pz of [-d / 2, d / 2]) {
    const cap = new THREE.Mesh(new THREE.SphereGeometry(0.065, 12, 10), M.red);
    cap.position.set(0, h, pz);
    g.add(cap);
  }
}

const STAIR_STEPS = 9;
function buildStairs(g: THREE.Group, M: Mats): void {
  const { w, h, d } = PIECE_SIZE.stairs;
  const stepD = d / STAIR_STEPS;
  const stepH = h / STAIR_STEPS;
  for (let i = 0; i < STAIR_STEPS; i++) {
    const topY = h - i * stepH;                 // highest step at +Z
    const z = d / 2 - (i + 0.5) * stepD;
    box(g, M.concrete, w, topY, stepD + 0.02, 0, topY / 2, z);
    box(g, M.steel, w - 0.1, 0.045, 0.07, 0, topY - 0.02, z - stepD / 2 + 0.04); // nosing
  }
  // Handrail down one side + centre rail to grind
  for (const rx of [w / 2 - 0.18, 0]) {
    const railH = rx === 0 ? 0.55 : 0.85;
    tube(g, M.steel, 0.045,
      new THREE.Vector3(rx, h + railH, d / 2 - 0.2),
      new THREE.Vector3(rx, railH + 0.1, -d / 2 + 0.2));
    for (const t of [0.08, 0.5, 0.92]) {
      const z = d / 2 - t * d;
      const stepTop = h * (1 - t);
      tube(g, M.steel, 0.035,
        new THREE.Vector3(rx, stepTop, z),
        new THREE.Vector3(rx, stepTop + railH, z));
    }
  }
}

function buildLedge(g: THREE.Group, M: Mats): void {
  const { w, h, d } = PIECE_SIZE.ledge;
  box(g, M.concrete, w, h, d, 0, h / 2, 0);
  box(g, M.concreteDark, w + 0.12, 0.09, d + 0.12, 0, h - 0.045, 0); // cap slab
  for (const ex of [-w / 2 - 0.03, w / 2 + 0.03]) {
    box(g, M.steel, 0.06, 0.06, d + 0.12, ex, h + 0.01, 0); // angle-iron edges
  }
  for (const ex of [-w / 2 - 0.01, w / 2 + 0.01]) {
    box(g, M.red, 0.03, 0.16, d - 0.3, ex, h * 0.45, 0); // painted stripe
  }
}

function buildPlatform(g: THREE.Group, M: Mats, legBottom: number): void {
  const { w, h, d } = PIECE_SIZE.platform;
  box(g, M.concrete, w, 0.34, d, 0, h - 0.17, 0);                 // deck slab
  box(g, M.asphalt, w - 0.15, 0.05, d - 0.15, 0, h + 0.025, 0);   // riding surface
  // Hazard edge trim
  box(g, M.hazard, w, 0.16, 0.08, 0, h - 0.1, -d / 2 - 0.02);
  box(g, M.hazard, w, 0.16, 0.08, 0, h - 0.1, d / 2 + 0.02);
  box(g, M.hazard, 0.08, 0.16, d, -w / 2 - 0.02, h - 0.1, 0);
  box(g, M.hazard, 0.08, 0.16, d, w / 2 + 0.02, h - 0.1, 0);
  // Supports down to terrain
  const legTop = h - 0.34;
  const legLen = Math.max(0.2, legTop - legBottom);
  const legY = legBottom + legLen / 2;
  const inset = 0.55;
  const corners: Array<[number, number]> = [
    [-w / 2 + inset, -d / 2 + inset], [w / 2 - inset, -d / 2 + inset],
    [-w / 2 + inset, d / 2 - inset], [w / 2 - inset, d / 2 - inset],
  ];
  for (const [lx, lz] of corners) {
    box(g, M.concreteDark, 0.34, legLen, 0.34, lx, legY, lz);
    box(g, M.concrete, 0.6, 0.22, 0.6, lx, legBottom + 0.11, lz); // footing
  }
  if (legLen > 2.6) {
    // Mid beams + cross braces so tall roofs read as structures
    const midY = legBottom + legLen * 0.45;
    box(g, M.steel, w - inset * 2, 0.16, 0.16, 0, midY, -d / 2 + inset);
    box(g, M.steel, w - inset * 2, 0.16, 0.16, 0, midY, d / 2 - inset);
    box(g, M.steel, 0.16, 0.16, d - inset * 2, -w / 2 + inset, midY, 0);
    box(g, M.steel, 0.16, 0.16, d - inset * 2, w / 2 - inset, midY, 0);
    tube(g, M.steel, 0.05,
      new THREE.Vector3(-w / 2 + inset, legBottom + 0.3, d / 2 - inset),
      new THREE.Vector3(w / 2 - inset, legTop - 0.2, d / 2 - inset));
    tube(g, M.steel, 0.05,
      new THREE.Vector3(w / 2 - inset, legBottom + 0.3, d / 2 - inset),
      new THREE.Vector3(-w / 2 + inset, legTop - 0.2, d / 2 - inset));
  }
}

function buildWall(g: THREE.Group, M: Mats): void {
  const { w, h, d } = PIECE_SIZE.wall;
  box(g, M.brick, w, h, d, 0, h / 2, 0);
  box(g, M.concrete, w + 0.24, 0.18, d + 0.24, 0, h + 0.09, 0); // cap
  box(g, M.concreteDark, w + 0.3, 0.3, d + 0.5, 0, 0.15, 0);     // plinth
  for (const bx of [-w / 2 + 0.6, w / 2 - 0.6]) {
    const buttress = box(g, M.concrete, 0.4, h * 1.15, 0.34, bx, h * 0.42, d / 2 + 0.55);
    buttress.rotation.x = 0.62; // leaning support on the back (+Z) face
  }
}

function buildCrate(g: THREE.Group, M: Mats): void {
  const { w, h, d } = PIECE_SIZE.crate;
  box(g, M.wood, w, h, d, 0, h / 2, 0);
  const t = 0.13, o = w / 2 + 0.015;
  for (const sx of [-1, 1]) for (const sz of [-1, 1]) {
    box(g, M.woodDark, t, h + 0.03, t, sx * (o - t / 2), h / 2, sz * (o - t / 2));
  }
  for (const yy of [t / 2, h - t / 2]) {
    box(g, M.woodDark, w + 0.03, t, t, 0, yy, o - t / 2);
    box(g, M.woodDark, w + 0.03, t, t, 0, yy, -(o - t / 2));
    box(g, M.woodDark, t, t, d + 0.03, o - t / 2, yy, 0);
    box(g, M.woodDark, t, t, d + 0.03, -(o - t / 2), yy, 0);
  }
  const diag = box(g, M.woodDark, w * 1.28, t, 0.05, 0, h / 2, o);
  diag.rotation.z = Math.PI / 4;
}

function buildBarrel(g: THREE.Group, M: Mats, id: string): void {
  const { h } = PIECE_SIZE.barrel;
  const paint = [M.red, M.blue, M.amber][
    [...id].reduce((a, ch) => a + ch.charCodeAt(0), 0) % 3];
  cyl(g, paint, 0.36, h, 0, h / 2, 0, 'y', 0.33);
  cyl(g, M.steel, 0.335, 0.05, 0, h - 0.02, 0, 'y'); // lid
  for (const ry of [h * 0.28, h * 0.55, h * 0.8]) {
    const rib = new THREE.Mesh(new THREE.TorusGeometry(0.365, 0.028, 10, 28), paint);
    rib.rotation.x = Math.PI / 2;
    rib.position.y = ry;
    rib.castShadow = true;
    g.add(rib);
  }
  box(g, M.hazard, 0.74, 0.14, 0.74, 0, 0.07, 0); // base band reads at speed
}

function buildSpawn(g: THREE.Group, M: Mats): THREE.Group {
  const { h } = PIECE_SIZE.spawn;
  cyl(g, M.concreteDark, 0.42, 0.16, 0, 0.08, 0, 'y');
  cyl(g, M.steel, 0.055, h, 0, h / 2, 0, 'y');
  cyl(g, M.steel, 0.04, 1.9, 0, h - 0.12, 0, 'x'); // crossbar
  const banner = new THREE.Group();
  banner.position.set(0, h - 0.12, 0);
  const cloth = new THREE.Mesh(new THREE.PlaneGeometry(1.7, 0.95, 8, 1), M.banner);
  cloth.position.y = -0.52;
  cloth.castShadow = true;
  banner.add(cloth);
  g.add(banner);
  for (const px of [-0.95, 0.95]) {
    const pennant = new THREE.Mesh(new THREE.ConeGeometry(0.16, 0.55, 4), M.amber);
    pennant.rotation.z = px < 0 ? Math.PI / 2 : -Math.PI / 2;
    pennant.scale.z = 0.25;
    pennant.position.set(px, h - 0.12, 0);
    g.add(pennant);
  }
  // Drop pad marker on the ground
  const pad = new THREE.Mesh(new THREE.RingGeometry(0.55, 0.8, 28), M.glowAmber);
  pad.rotation.x = -Math.PI / 2;
  pad.position.y = 0.04;
  g.add(pad);
  return banner;
}

function buildRing(g: THREE.Group, M: Mats): THREE.Group {
  const spinner = new THREE.Group();
  spinner.position.y = 1.75;
  const torus = new THREE.Mesh(new THREE.TorusGeometry(1.3, 0.09, 14, 44), M.glowCyan);
  torus.castShadow = true;
  spinner.add(torus);
  spinner.add(new THREE.Mesh(new THREE.TorusGeometry(1.12, 0.035, 10, 40), M.glowWhite));
  const film = new THREE.Mesh(new THREE.CircleGeometry(1.24, 36), M.ringFilm);
  film.userData.noPick = true;
  spinner.add(film);
  for (let i = 0; i < 4; i++) {
    const a = (i / 4) * Math.PI * 2 + Math.PI / 4;
    const node = new THREE.Mesh(new THREE.SphereGeometry(0.13, 12, 10), M.glowAmber);
    node.position.set(Math.cos(a) * 1.3, Math.sin(a) * 1.3, 0);
    spinner.add(node);
  }
  g.add(spinner);
  return spinner;
}

function buildLauncher(g: THREE.Group, M: Mats): void {
  const { w, h, d } = PIECE_SIZE.launcher;
  wedge(g, M.concreteDark, w, h, d, 0, 0, 0);
  slopeSkin(g, M.chevron, w - 0.45, h, d - 0.1);
  wedge(g, M.hazard, 0.24, h + 0.16, d, -(w / 2 - 0.12), 0, 0);
  wedge(g, M.hazard, 0.24, h + 0.16, d, w / 2 - 0.12, 0, 0);
  cyl(g, M.glowAmber, 0.08, w - 0.2, 0, h + 0.05, -d / 2 + 0.07, 'x'); // glowing lip
  box(g, M.steel, w - 0.5, h * 0.7, 0.14, 0, h * 0.35, -d / 2 - 0.05); // back plate
}

/* ------------------------------------------------------------------ */
/* Colliders (local boxes, unscaled; transformed by the class)         */
/* ------------------------------------------------------------------ */

interface LocalBox { cx: number; cy: number; cz: number; w: number; h: number; d: number }

function steppedColliders(h: number, d: number, w: number, steps: number,
                          profile: (t: number) => number): LocalBox[] {
  // t: 0 at +Z entry edge, 1 at -Z lip. Height sampled at each step's far
  // edge so the rider never sinks below the visible surface.
  const out: LocalBox[] = [];
  const stepD = d / steps;
  for (let i = 0; i < steps; i++) {
    const top = Math.max(0.06, h * profile((i + 1) / steps));
    out.push({ cx: 0, cy: top / 2, cz: d / 2 - (i + 0.5) * stepD, w, h: top, d: stepD + 0.02 });
  }
  return out;
}

function localColliders(type: PieceType): LocalBox[] {
  const { w, h, d } = PIECE_SIZE[type];
  switch (type) {
    case 'ramp':
      return steppedColliders(h, d, w - 0.2, 6, (t) => t);
    case 'launcher':
      return steppedColliders(h, d, w - 0.2, 6, (t) => Math.pow(t, 1.3));
    case 'quarter': {
      const out: LocalBox[] = [];
      const steps = 6;
      for (let i = 0; i < steps; i++) {
        const a0 = (i / steps) * (Math.PI / 2);
        const a1 = ((i + 1) / steps) * (Math.PI / 2);
        const p0 = quarterPoint(a0);
        const p1 = quarterPoint(a1);
        const top = Math.max(0.08, p1.y);
        out.push({
          cx: 0, cy: top / 2, cz: (p0.z + p1.z) / 2,
          w: w - 0.15, h: top, d: Math.abs(p0.z - p1.z) + 0.04,
        });
      }
      const lipZ = d / 2 - QUARTER_R;
      out.push({ // deck behind the lip
        cx: 0, cy: QUARTER_R / 2, cz: (lipZ - d / 2) / 2,
        w: w - 0.15, h: QUARTER_R, d: Math.abs(lipZ + d / 2),
      });
      return out;
    }
    case 'stairs': {
      const out: LocalBox[] = [];
      const stepD = d / STAIR_STEPS;
      const stepH = h / STAIR_STEPS;
      for (let i = 0; i < STAIR_STEPS; i++) {
        const top = h - i * stepH;
        out.push({ cx: 0, cy: top / 2, cz: d / 2 - (i + 0.5) * stepD, w, h: top, d: stepD + 0.02 });
      }
      return out;
    }
    case 'rail':
      return [{ cx: 0, cy: h - 0.04, cz: 0, w: 0.2, h: 0.16, d }];
    case 'ring':
    case 'spawn':
      return [];
    case 'barrel':
      return [{ cx: 0, cy: h / 2, cz: 0, w: 0.68, h, d: 0.68 }];
    default: // ledge, platform, wall, crate
      return [{ cx: 0, cy: h / 2, cz: 0, w, h, d }];
  }
}

/* ------------------------------------------------------------------ */
/* BuilderWorld                                                        */
/* ------------------------------------------------------------------ */

export class BuilderWorld {
  public group = new THREE.Group();
  public colliders: Collider[] = [];

  private pieceRoot = new THREE.Group();
  private ghostRoot = new THREE.Group();
  private selection: THREE.Mesh;
  private layout: SpotLayout | null = null;
  private selectedId: string | null = null;
  private spinners: THREE.Object3D[] = [];  // ring spinners
  private banners: THREE.Object3D[] = [];   // spawn banners

  constructor() {
    this.group.add(this.pieceRoot);
    this.group.add(this.ghostRoot);
    const ringGeo = new THREE.RingGeometry(0.9, 1.0, 44);
    this.selection = new THREE.Mesh(ringGeo, new THREE.MeshBasicMaterial({
      color: 0xfbbf24, transparent: true, opacity: 0.95,
      side: THREE.DoubleSide, depthWrite: false,
    }));
    this.selection.rotation.x = -Math.PI / 2;
    this.selection.visible = false;
    this.selection.renderOrder = 5;
    this.group.add(this.selection);
  }

  /** Rebuild every mesh + collider from the layout, disposing the old set. */
  setLayout(layout: SpotLayout, terrainHeightFn: (x: number, z: number) => number): void {
    this.layout = layout;
    this.disposeChildren(this.pieceRoot);
    this.spinners = [];
    this.banners = [];
    this.colliders = [];
    const M = mats();
    for (const piece of layout.pieces) {
      const g = this.buildPiece(piece, M, terrainHeightFn);
      g.position.set(piece.x, piece.y, piece.z);
      g.rotation.y = piece.rotY;
      g.scale.setScalar(piece.scale);
      g.userData.pieceId = piece.id;
      this.pieceRoot.add(g);
      for (const lb of localColliders(piece.type)) {
        this.colliders.push(this.toWorldCollider(piece, lb));
      }
    }
    this.applySelection();
  }

  /** Translucent preview at a candidate spot (scale 1), or null to hide. */
  setGhost(type: PieceType | null, x: number, y: number, z: number, rotY: number): void {
    this.disposeChildren(this.ghostRoot);
    if (!type) return;
    const M = mats();
    const piece: SpotPiece = { id: '__ghost', type, x, y, z, rotY, scale: 1 };
    const g = this.buildPiece(piece, M, () => y);
    g.traverse((o) => {
      if (o instanceof THREE.Mesh) {
        o.material = M.ghost;
        o.castShadow = false;
        o.receiveShadow = false;
      }
    });
    g.position.set(x, y, z);
    g.rotation.y = rotY;
    this.ghostRoot.add(g);
  }

  /** Glowing ring under the selected piece (null hides it). */
  setSelected(id: string | null): void {
    this.selectedId = id;
    this.applySelection();
  }

  /** Piece id under the ray, or null. Ghost/selection are not pickable. */
  pick(raycaster: THREE.Raycaster): string | null {
    const hits = raycaster.intersectObjects(this.pieceRoot.children, true);
    for (const hit of hits) {
      if (hit.object.userData.noPick) continue;
      let o: THREE.Object3D | null = hit.object;
      while (o) {
        if (typeof o.userData.pieceId === 'string') return o.userData.pieceId;
        o = o.parent;
      }
    }
    return null;
  }

  /** Optional life: spin rings, sway banners, pulse selection. t in seconds. */
  update(t: number): void {
    for (const s of this.spinners) s.rotation.z = t * 0.7;
    for (const b of this.banners) b.rotation.x = Math.sin(t * 1.6) * 0.06;
    if (this.selection.visible) {
      const base = this.selection.userData.baseScale ?? 1;
      const k = base * (1 + Math.sin(t * 4) * 0.045);
      this.selection.scale.set(k, k, 1);
    }
  }

  /* ---------------- internals ---------------- */

  private buildPiece(piece: SpotPiece, M: Mats,
                     terrainHeightFn: (x: number, z: number) => number): THREE.Group {
    const g = new THREE.Group();
    switch (piece.type) {
      case 'ramp': buildRamp(g, M); break;
      case 'quarter': buildQuarter(g, M); break;
      case 'rail': buildRail(g, M); break;
      case 'stairs': buildStairs(g, M); break;
      case 'ledge': buildLedge(g, M); break;
      case 'platform': {
        const terrainY = terrainHeightFn(piece.x, piece.z);
        const legBottom = Math.min(0, (terrainY - piece.y) / Math.max(0.01, piece.scale));
        buildPlatform(g, M, legBottom);
        break;
      }
      case 'wall': buildWall(g, M); break;
      case 'crate': buildCrate(g, M); break;
      case 'barrel': buildBarrel(g, M, piece.id); break;
      case 'spawn': this.banners.push(buildSpawn(g, M)); break;
      case 'ring': this.spinners.push(buildRing(g, M)); break;
      case 'launcher': buildLauncher(g, M); break;
    }
    return g;
  }

  private toWorldCollider(piece: SpotPiece, lb: LocalBox): Collider {
    const s = piece.scale;
    const cos = Math.cos(piece.rotY);
    const sin = Math.sin(piece.rotY);
    // Local offset rotated by yaw (Three rotation.y), then scaled.
    const wx = piece.x + (lb.cx * cos + lb.cz * sin) * s;
    const wz = piece.z + (-lb.cx * sin + lb.cz * cos) * s;
    // Exact AABB extent of the rotated footprint (swaps at 90°,
    // inflates a little at diagonal angles).
    const wWorld = (Math.abs(lb.w * cos) + Math.abs(lb.d * sin)) * s;
    const dWorld = (Math.abs(lb.w * sin) + Math.abs(lb.d * cos)) * s;
    return {
      type: 'box',
      center: new THREE.Vector3(wx, piece.y + lb.cy * s, wz),
      size: new THREE.Vector3(wWorld, lb.h * s, dWorld),
    };
  }

  private applySelection(): void {
    const piece = this.layout?.pieces.find((p) => p.id === this.selectedId);
    if (!piece) {
      this.selection.visible = false;
      return;
    }
    const size = PIECE_SIZE[piece.type];
    const radius = Math.max(size.w, size.d) * piece.scale * 0.62 + 0.35;
    this.selection.position.set(piece.x, piece.y + 0.07, piece.z);
    this.selection.userData.baseScale = radius;
    this.selection.scale.set(radius, radius, 1);
    this.selection.visible = true;
  }

  private disposeChildren(root: THREE.Group): void {
    for (const child of [...root.children]) {
      child.traverse((o) => {
        if (o instanceof THREE.Mesh) {
          o.geometry.dispose();
          // Materials/textures are shared via mats() — except the quarter
          // side walls, which clone a material per piece.
          const m = o.material as THREE.Material & { userData?: Record<string, unknown> };
          if (m.userData?.ownMaterial) m.dispose();
        }
      });
      root.remove(child);
    }
  }
}
