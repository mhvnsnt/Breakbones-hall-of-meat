import * as THREE from 'three';
import { StuntSpot } from '../types/game';

export const STUNT_SPOTS: StuntSpot[] = [
  {
    id: 'crane_leap',
    name: 'Apex Construction Crane',
    tagline: '75m Sky Dive into Traffic',
    difficulty: 'Insane',
    heightMeters: 75,
    spawnPosition: [0, 78, -35],
    spawnRotation: 0,
    description: 'Jump off the high crane boom directly into rooftop skylights or all the way down to the highway.',
  },
  {
    id: 'mega_spillway',
    name: 'Hydro Dam Mega Spillway',
    tagline: 'Pure Downhill Speed & Huge Air',
    difficulty: 'Extreme',
    heightMeters: 55,
    spawnPosition: [-55, 52, -10],
    spawnRotation: Math.PI / 2,
    description: 'Super-steep 55m spillway ramp. Hit maximum terminal velocity before ejecting off the lip.',
  },
  {
    id: 'el_toro_stairs',
    name: 'El Toro 50-Stair & Kinked Rail',
    tagline: 'Bone-Crushing Concrete Drops',
    difficulty: 'Medium',
    heightMeters: 18,
    spawnPosition: [28, 16.5, 0],
    spawnRotation: -Math.PI / 2,
    description: 'Iconic 50-stair set with center grind rail, trash cans, and dumpster targets at the bottom.',
  },
  {
    id: 'quarry_launch',
    name: 'Quarry Mega Cannon',
    tagline: 'Orbital Ragdoll Launch',
    difficulty: 'Extreme',
    heightMeters: 28,
    spawnPosition: [45, 26, -55],
    spawnRotation: -Math.PI * 0.75,
    description: 'Elevated launch chute aiming directly across the canyon into rock faces and scaffolding.',
  },
  {
    id: 'street_plaza',
    name: 'Downtown Street Plaza',
    tagline: 'Parkour & Highway Intercept',
    difficulty: 'Easy',
    heightMeters: 5,
    spawnPosition: [0, 1.5, 25],
    spawnRotation: 0,
    description: 'Street-level plaza with kickers, benches, rails, and direct access to moving traffic.',
  },
];

/**
 * WORLD VISUAL PASS — boss order 2026-12-12 (NO TEXT DUMPS / no
 * procedural-shapes homebrew look). Every surface carries a generated
 * PBR-style canvas texture that reads as a real material: asphalt with
 * aggregate, cracks and oil stains; stained concrete with joints; a
 * window-grid tower facade with lit windows; brick; grass; diamond
 * plate; hazard stripes; painted road markings; a real billboard.
 * Props get edges and trim: coping pipes, crates, barrels, jersey
 * barriers, streetlights, a lit skyline ring, clouds, sun glow.
 * Colliders, spots and terrain heights are UNCHANGED from the proven
 * build — this pass is skin, not skeleton. All textures are generated
 * in code (CC0 by construction, no external assets).
 */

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

function speckle(c: CanvasRenderingContext2D, s: number, n: number, colors: string[], aMax = 0.25, wMax = 3) {
  for (let i = 0; i < n; i++) {
    c.fillStyle = colors[(Math.random() * colors.length) | 0];
    c.globalAlpha = 0.04 + Math.random() * aMax;
    const w = 1 + Math.random() * wMax;
    c.fillRect(Math.random() * s, Math.random() * s, w, w);
  }
  c.globalAlpha = 1;
}

function stains(c: CanvasRenderingContext2D, s: number, n: number, color: string, aMax = 0.18) {
  for (let i = 0; i < n; i++) {
    const x = Math.random() * s, y = Math.random() * s, r = 12 + Math.random() * 46;
    const g = c.createRadialGradient(x, y, 0, x, y, r);
    g.addColorStop(0, color); g.addColorStop(1, 'rgba(0,0,0,0)');
    c.globalAlpha = 0.05 + Math.random() * aMax;
    c.fillStyle = g;
    c.beginPath(); c.arc(x, y, r, 0, Math.PI * 2); c.fill();
  }
  c.globalAlpha = 1;
}

const TEX = {
  asphalt: () => canvasTex(512, (c, s) => {
    c.fillStyle = '#2b2f36'; c.fillRect(0, 0, s, s);
    speckle(c, s, 9000, ['#454c57', '#1c1f24', '#5b6470', '#333943'], 0.3, 2.5);
    stains(c, s, 10, '#0c0d10', 0.22);           // oil
    stains(c, s, 6, '#4a4238', 0.1);             // dust
    c.strokeStyle = 'rgba(10,10,12,0.55)';       // cracks
    for (let i = 0; i < 7; i++) {
      c.lineWidth = 1 + Math.random();
      c.beginPath();
      let x = Math.random() * s, y = Math.random() * s;
      c.moveTo(x, y);
      for (let j = 0; j < 8; j++) { x += (Math.random() - 0.5) * 70; y += (Math.random() - 0.5) * 70; c.lineTo(x, y); }
      c.stroke();
    }
  }),
  concrete: () => canvasTex(512, (c, s) => {
    c.fillStyle = '#9aa1a8'; c.fillRect(0, 0, s, s);
    speckle(c, s, 6000, ['#7e868e', '#b4bcc2', '#6d757d'], 0.22, 2.5);
    stains(c, s, 12, '#565d63', 0.16);
    stains(c, s, 5, '#7a6a52', 0.1);
    c.strokeStyle = 'rgba(40,44,48,0.65)'; c.lineWidth = 3;  // expansion joints
    for (let i = 0; i <= 2; i++) {
      c.beginPath(); c.moveTo((s / 2) * i, 0); c.lineTo((s / 2) * i, s); c.stroke();
      c.beginPath(); c.moveTo(0, (s / 2) * i); c.lineTo(s, (s / 2) * i); c.stroke();
    }
  }),
  facade: () => canvasTex(512, (c, s) => {
    c.fillStyle = '#3d4450'; c.fillRect(0, 0, s, s);
    speckle(c, s, 2500, ['#323945', '#4a525f'], 0.2, 3);
    const cols = 8, rows = 12, ww = s / cols, hh = s / rows;
    for (let x = 0; x < cols; x++) for (let y = 0; y < rows; y++) {
      const lit = Math.random() < 0.34;
      const g = c.createLinearGradient(x * ww, y * hh, x * ww, (y + 1) * hh);
      if (lit) { g.addColorStop(0, '#ffd98a'); g.addColorStop(1, '#f5a83d'); }
      else { g.addColorStop(0, '#8fb6cc'); g.addColorStop(0.5, '#4d6a7d'); g.addColorStop(1, '#2c3e4a'); }
      c.fillStyle = g;
      c.fillRect(x * ww + 5, y * hh + 5, ww - 10, hh - 10);
      c.strokeStyle = 'rgba(15,18,22,0.8)'; c.lineWidth = 2;
      c.strokeRect(x * ww + 5, y * hh + 5, ww - 10, hh - 10);
    }
  }),
  brick: () => canvasTex(512, (c, s) => {
    c.fillStyle = '#8a7f74'; c.fillRect(0, 0, s, s);   // mortar
    const bh = 32, bw = 96;
    for (let row = 0; row < s / bh; row++) {
      const off = row % 2 ? bw / 2 : 0;
      for (let x = -1; x < s / bw + 1; x++) {
        const tones = ['#8c4a3a', '#7c4033', '#9a5540', '#83463a'];
        c.fillStyle = tones[(Math.random() * tones.length) | 0];
        c.fillRect(x * bw + off + 3, row * bh + 3, bw - 6, bh - 6);
      }
    }
    speckle(c, s, 3000, ['#5e3428', '#a8705c'], 0.18, 2.5);
    stains(c, s, 6, '#3d2c24', 0.14);
  }),
  grass: () => canvasTex(512, (c, s) => {
    c.fillStyle = '#3d6b35'; c.fillRect(0, 0, s, s);
    for (let i = 0; i < 14000; i++) {
      c.strokeStyle = ['#4c8443', '#2f5529', '#5d9a50', '#6f7a3a'][(Math.random() * 4) | 0];
      c.globalAlpha = 0.25 + Math.random() * 0.5;
      const x = Math.random() * s, y = Math.random() * s;
      c.beginPath(); c.moveTo(x, y); c.lineTo(x + (Math.random() - 0.5) * 3, y - 3 - Math.random() * 5); c.stroke();
    }
    c.globalAlpha = 1;
    stains(c, s, 6, '#5a4a2e', 0.12);
  }),
  diamondPlate: () => canvasTex(256, (c, s) => {
    c.fillStyle = '#6b7280'; c.fillRect(0, 0, s, s);
    speckle(c, s, 1500, ['#565d68', '#828b97'], 0.25, 2);
    c.fillStyle = '#9aa3ae';
    for (let y = 0; y < 8; y++) for (let x = 0; x < 8; x++) {
      const cx = x * 32 + (y % 2 ? 24 : 8), cy = y * 32 + 16;
      c.save(); c.translate(cx, cy); c.rotate(Math.PI / 4);
      c.fillRect(-7, -2.5, 14, 5); c.restore();
    }
  }),
  hazard: () => canvasTex(256, (c, s) => {
    c.fillStyle = '#f5c518'; c.fillRect(0, 0, s, s);
    c.fillStyle = '#17181c';
    for (let i = -2; i < 8; i++) {
      c.save(); c.translate(i * 64, 0); c.rotate(Math.PI / 4);
      c.fillRect(0, -s, 32, s * 3); c.restore();
    }
    speckle(c, s, 1200, ['#3a3a3a', '#c9a227'], 0.2, 3);
  }),
  wood: () => canvasTex(512, (c, s) => {
    c.fillStyle = '#8a6238'; c.fillRect(0, 0, s, s);
    for (let p = 0; p < 4; p++) {
      c.fillStyle = ['#966c3e', '#7d5830', '#8f6539', '#855c33'][p];
      c.fillRect(0, p * 128, s, 128);
      for (let i = 0; i < 46; i++) {  // grain
        c.strokeStyle = 'rgba(70,45,20,0.35)';
        c.lineWidth = 1;
        const y = p * 128 + Math.random() * 128;
        c.beginPath(); c.moveTo(0, y);
        c.bezierCurveTo(s * 0.3, y + (Math.random() - 0.5) * 8, s * 0.7, y + (Math.random() - 0.5) * 8, s, y);
        c.stroke();
      }
      c.fillStyle = 'rgba(40,26,12,0.8)'; c.fillRect(0, p * 128, s, 3);
    }
  }),
  rock: () => canvasTex(512, (c, s) => {
    c.fillStyle = '#7a7268'; c.fillRect(0, 0, s, s);
    for (let i = 0; i < 26; i++) {  // strata bands
      c.fillStyle = ['#6b6359', '#877e70', '#5f574e', '#948a7a'][(Math.random() * 4) | 0];
      c.globalAlpha = 0.35 + Math.random() * 0.4;
      const y = Math.random() * s;
      c.fillRect(0, y, s, 6 + Math.random() * 26);
    }
    c.globalAlpha = 1;
    speckle(c, s, 8000, ['#4e4840', '#a39a8b'], 0.28, 3);
    stains(c, s, 8, '#463f35', 0.18);
  }),
  roadPaint: () => canvasTex(512, (c, s) => {
    c.fillStyle = '#26292f'; c.fillRect(0, 0, s, s);
    speckle(c, s, 8000, ['#3a404a', '#191c20', '#4b545f'], 0.3, 2.5);
    stains(c, s, 8, '#0c0d10', 0.2);
    c.fillStyle = '#e8e4d8';                       // edge lines
    c.fillRect(0, 14, s, 8); c.fillRect(0, s - 22, s, 8);
    c.fillStyle = '#f5c518';                       // center dashes
    c.fillRect(20, s / 2 - 5, 150, 10);
    speckle(c, s, 900, ['#26292f'], 0.5, 3);       // worn paint
  }),
  billboard: () => canvasTex(512, (c, s) => {
    const g = c.createLinearGradient(0, 0, 0, s);
    g.addColorStop(0, '#1a0b2e'); g.addColorStop(1, '#4a0e2e');
    c.fillStyle = g; c.fillRect(0, 0, s, s);
    c.textAlign = 'center';
    c.fillStyle = '#f5c518';
    c.font = '900 54px Arial, sans-serif';
    c.fillText('HALL OF MEAT', s / 2, 150);
    c.fillStyle = '#ffffff';
    c.font = '900 italic 92px Arial, sans-serif';
    c.fillText('BAIL BIG!', s / 2, 280);
    c.fillStyle = '#ff5d7a';
    c.font = '700 40px Arial, sans-serif';
    c.fillText('BREAK BONES · RUN UP THE BILL', s / 2, 370);
    c.strokeStyle = '#f5c518'; c.lineWidth = 10; c.strokeRect(14, 14, s - 28, s - 28);
  }),
  helipad: () => canvasTex(512, (c, s) => {
    c.fillStyle = '#2e343c'; c.fillRect(0, 0, s, s);
    speckle(c, s, 4000, ['#23282f', '#3d454f'], 0.3, 2.5);
    c.strokeStyle = '#e8e4d8'; c.lineWidth = 14;
    c.beginPath(); c.arc(s / 2, s / 2, s * 0.38, 0, Math.PI * 2); c.stroke();
    c.fillStyle = '#e8e4d8';
    c.font = '900 300px Arial, sans-serif'; c.textAlign = 'center'; c.textBaseline = 'middle';
    c.fillText('H', s / 2, s / 2 + 12);
  }),
};

function mat(tex: THREE.CanvasTexture, rx: number, ry: number, rough = 0.85, metal = 0.0): THREE.MeshStandardMaterial {
  const t = tex.clone();
  t.needsUpdate = true;
  t.repeat.set(rx, ry);
  return new THREE.MeshStandardMaterial({ map: t, roughness: rough, metalness: metal });
}

export class StuntWorld {
  public scene: THREE.Scene;
  public colliders: Array<{
    type: 'box' | 'cylinder' | 'ramp' | 'destructible';
    center: THREE.Vector3;
    size: THREE.Vector3;
    onBreak?: () => void;
    isBroken?: boolean;
  }> = [];

  constructor(scene: THREE.Scene) {
    this.scene = scene;
    this.setupLighting();
    this.setupAtmosphere();
    this.buildTerrain();
    this.buildMegaSpillway();
    this.buildDowntownSkyscraper();
    this.buildElToroStairs();
    this.buildQuarryZone();
    this.buildStreetPlaza();
    this.buildDressing();
  }

  private setupLighting() {
    const dirLight = new THREE.DirectionalLight(0xffe3b3, 2.4);
    dirLight.position.set(60, 85, 40);
    dirLight.castShadow = true;
    dirLight.shadow.mapSize.width = 2048;
    dirLight.shadow.mapSize.height = 2048;
    dirLight.shadow.camera.near = 0.5;
    dirLight.shadow.camera.far = 280;
    dirLight.shadow.camera.left = -100;
    dirLight.shadow.camera.right = 100;
    dirLight.shadow.camera.top = 100;
    dirLight.shadow.camera.bottom = -100;
    dirLight.shadow.bias = -0.0004;
    this.scene.add(dirLight);
    // Sky/ground bounce instead of flat ambient — reads as real daylight
    this.scene.add(new THREE.HemisphereLight(0xbfd9ff, 0x5a4a38, 0.85));
    const fill = new THREE.DirectionalLight(0x9db8dd, 0.35);
    fill.position.set(-50, 40, -60);
    this.scene.add(fill);
  }

  private setupAtmosphere() {
    this.scene.background = new THREE.Color(0x87b5d9);
    this.scene.fog = new THREE.Fog(0xc7d8e8, 140, 420);

    // Gradient sky dome, late-afternoon blue to warm horizon
    const skyTex = canvasTex(512, (c, s) => {
      const g = c.createLinearGradient(0, 0, 0, s);
      g.addColorStop(0, '#2e6db4');
      g.addColorStop(0.45, '#7fb2dd');
      g.addColorStop(0.75, '#cfdde8');
      g.addColorStop(1, '#f2ddba');
      c.fillStyle = g; c.fillRect(0, 0, s, s);
    });
    const sky = new THREE.Mesh(
      new THREE.SphereGeometry(420, 32, 20),
      new THREE.MeshBasicMaterial({ map: skyTex, side: THREE.BackSide, fog: false }),
    );
    this.scene.add(sky);

    // Sun glow sprite
    const sunTex = canvasTex(256, (c, s) => {
      const g = c.createRadialGradient(s / 2, s / 2, 0, s / 2, s / 2, s / 2);
      g.addColorStop(0, 'rgba(255,250,230,1)');
      g.addColorStop(0.18, 'rgba(255,236,190,0.95)');
      g.addColorStop(0.45, 'rgba(255,214,150,0.35)');
      g.addColorStop(1, 'rgba(255,200,130,0)');
      c.fillStyle = g; c.fillRect(0, 0, s, s);
    });
    const sun = new THREE.Sprite(new THREE.SpriteMaterial({ map: sunTex, fog: false, depthWrite: false }));
    sun.position.set(210, 240, 140);
    sun.scale.setScalar(150);
    this.scene.add(sun);

    // Soft billboard clouds
    const cloudTex = canvasTex(256, (c, s) => {
      for (let i = 0; i < 26; i++) {
        const x = s / 2 + (Math.random() - 0.5) * s * 0.62;
        const y = s / 2 + (Math.random() - 0.5) * s * 0.24;
        const r = 22 + Math.random() * 44;
        const g = c.createRadialGradient(x, y, 0, x, y, r);
        g.addColorStop(0, 'rgba(255,255,255,0.55)');
        g.addColorStop(1, 'rgba(255,255,255,0)');
        c.fillStyle = g;
        c.beginPath(); c.arc(x, y, r, 0, Math.PI * 2); c.fill();
      }
    });
    for (let i = 0; i < 16; i++) {
      const cloud = new THREE.Sprite(new THREE.SpriteMaterial({
        map: cloudTex, transparent: true, opacity: 0.75, fog: false, depthWrite: false,
      }));
      const a = (i / 16) * Math.PI * 2 + Math.random() * 0.3;
      cloud.position.set(Math.cos(a) * 330, 120 + Math.random() * 90, Math.sin(a) * 330);
      cloud.scale.set(150 + Math.random() * 130, 44 + Math.random() * 30, 1);
      this.scene.add(cloud);
    }
  }

  private box(w: number, h: number, d: number, m: THREE.Material,
              x: number, y: number, z: number, collide = false, parent: THREE.Object3D = this.scene): THREE.Mesh {
    const mesh = new THREE.Mesh(new THREE.BoxGeometry(w, h, d), m);
    mesh.position.set(x, y, z);
    mesh.castShadow = true;
    mesh.receiveShadow = true;
    parent.add(mesh);
    if (collide) this.colliders.push({ type: 'box', center: new THREE.Vector3(x, y, z), size: new THREE.Vector3(w, h, d) });
    return mesh;
  }

  private buildTerrain() {
    // Grass base far out, asphalt city pad on top — no single flat slab
    const grass = new THREE.Mesh(new THREE.PlaneGeometry(700, 700), mat(TEX.grass(), 60, 60, 1));
    grass.rotation.x = -Math.PI / 2;
    grass.position.y = -0.05;
    grass.receiveShadow = true;
    this.scene.add(grass);

    const pad = new THREE.Mesh(new THREE.PlaneGeometry(320, 320), mat(TEX.asphalt(), 36, 36, 0.94));
    pad.rotation.x = -Math.PI / 2;
    pad.receiveShadow = true;
    this.scene.add(pad);

    // Plaza concrete apron with painted border
    const apron = this.box(76, 0.12, 52, mat(TEX.concrete(), 10, 7, 0.9), -2, 0.06, 18, true);
    apron.castShadow = false;

    // Highway with painted lanes (texture repeat along length)
    const roadTex = TEX.roadPaint();
    const road = new THREE.Mesh(new THREE.BoxGeometry(300, 0.06, 18),
      [mat(TEX.asphalt(), 30, 1), mat(TEX.asphalt(), 30, 1), mat(roadTex, 18, 1, 0.9),
       mat(TEX.asphalt(), 30, 1), mat(TEX.asphalt(), 30, 1), mat(TEX.asphalt(), 30, 1)]);
    road.position.set(0, 0.03, 49);
    road.receiveShadow = true;
    this.scene.add(road);

    // Jersey barriers: concrete body + hazard-stripe face + top rail
    for (const z of [40, 58]) {
      this.box(300, 0.9, 0.6, mat(TEX.concrete(), 60, 1, 0.85), 0, 0.45, z, true);
      const stripe = this.box(300, 0.34, 0.64, mat(TEX.hazard(), 90, 1, 0.7), 0, 0.62, z);
      stripe.castShadow = false;
    }
  }

  private buildMegaSpillway() {
    const g = new THREE.Group();
    const concrete = mat(TEX.concrete(), 5, 5, 0.82);
    this.box(24, 4, 30, concrete, -60, 50, -10, true, g);
    this.box(24.4, 0.35, 30.4, mat(TEX.hazard(), 12, 1, 0.7), -60, 52.1, -10, false, g);
    // Slope surface runs (-48,52) -> (-18,0): length 60, angle atan(52/30).
    // Visual and getTerrainHeight now describe the SAME surface (before,
    // the ramp mesh and the heightfield disagreed by meters — sinking
    // into / floating over the spillway).
    const slopeAng = Math.atan2(52, 30);
    const ramp = this.box(60, 2, 24, mat(TEX.concrete(), 10, 4, 0.8), -33, 25, -10, false, g);
    ramp.rotation.z = -slopeAng;
    const wet = this.box(60, 2.06, 7, new THREE.MeshStandardMaterial({ color: 0x4d6a72, roughness: 0.25, metalness: 0.1 }), -33, 25, -10, false, g);
    wet.rotation.z = -slopeAng;
    for (const dz of [-12.6, 12.6]) {
      const wall = this.box(60, 3.4, 1.2, concrete, -33, 26.2, -10 + dz, false, g);
      wall.rotation.z = -slopeAng;
      // channel wall colliders (segmented AABBs along the slope)
      for (let i = 0; i < 6; i++) {
        const t = i / 5;
        const x = -46 + t * 26;
        const y = 52 * (1 - t) + 1.2;
        this.colliders.push({ type: 'box', center: new THREE.Vector3(x, y, -10 + dz), size: new THREE.Vector3(6, 3.4, 1.2) });
      }
    }
    const kicker = this.box(18, 3.5, 8, mat(TEX.diamondPlate(), 6, 2, 0.5, 0.65), -18, 2, -10, true, g);
    kicker.rotation.z = -0.3;
    this.box(18.2, 0.5, 8.2, mat(TEX.hazard(), 9, 1, 0.7), -18, 3.6, -10, false, g).rotation.z = -0.3;
    const railMat = new THREE.MeshStandardMaterial({ color: 0xd8dde2, metalness: 0.9, roughness: 0.25 });
    for (const dz of [11, -11]) {
      const rail = new THREE.Mesh(new THREE.CylinderGeometry(0.09, 0.09, 62, 10), railMat);
      rail.geometry.rotateZ(Math.PI / 2 - slopeAng);
      rail.position.set(-33, 27.6, -10 + dz);
      rail.castShadow = true;
      g.add(rail);
    }
    this.scene.add(g);
  }

  private buildDowntownSkyscraper() {
    const g = new THREE.Group();
    const facade = mat(TEX.facade(), 3, 4, 0.55, 0.25);
    const roof = mat(TEX.asphalt(), 6, 6, 0.95);
    const tower = new THREE.Mesh(new THREE.BoxGeometry(32, 45, 32),
      [facade, facade, roof, roof, facade, facade]);
    tower.position.set(0, 22.5, -40);
    tower.castShadow = true;
    tower.receiveShadow = true;
    g.add(tower);
    this.colliders.push({ type: 'box', center: new THREE.Vector3(0, 22.5, -40), size: new THREE.Vector3(32, 45, 32) });
    // parapet + rooftop units so the roof reads as a real roof
    for (const [x, z, w, d] of [[0, -55.7, 32, 0.6], [0, -24.3, 32, 0.6], [-15.7, -40, 0.6, 32], [15.7, -40, 0.6, 32]] as const)
      this.box(w, 1.1, d, mat(TEX.concrete(), 8, 1, 0.85), x, 45.55, z, true, g);
    this.box(6, 2.2, 4, mat(TEX.diamondPlate(), 3, 1, 0.55, 0.6), -10, 46.1, -50, true, g);
    this.box(4, 1.6, 3, mat(TEX.diamondPlate(), 2, 1, 0.55, 0.6), 11, 45.8, -30, true, g);
    const heli = this.box(20, 0.4, 20, mat(TEX.helipad(), 1, 1, 0.8), 0, 45.2, -40, false, g);
    heli.castShadow = false;

    // Crane: lattice-look mast (cross braces), cab, counter-jib, cables
    const craneMat = new THREE.MeshStandardMaterial({ color: 0xe8a90c, metalness: 0.55, roughness: 0.4 });
    const darkMat = new THREE.MeshStandardMaterial({ color: 0x2b2f36, metalness: 0.6, roughness: 0.45 });
    this.box(2.5, 32, 2.5, craneMat, 0, 61, -45, true, g);
    for (let i = 0; i < 8; i++) {
      const brace = this.box(3.1, 0.28, 3.1, darkMat, 0, 47 + i * 4, -45, false, g);
      brace.rotation.y = i % 2 ? Math.PI / 4 : 0;
    }
    this.box(3, 2, 40, craneMat, 0, 77, -30, true, g);
    this.box(3, 2, 12, craneMat, 0, 77, -54, true, g);           // counter-jib
    this.box(3.4, 3.4, 3.4, darkMat, 0, 74.6, -58, false, g);      // counterweight
    this.box(2.6, 2.6, 2.6, mat(TEX.facade(), 1, 1, 0.4, 0.3), 2.4, 75.4, -44, false, g); // cab
    const cableMat = new THREE.MeshBasicMaterial({ color: 0x1c1f24 });
    const cable = (x1: number, y1: number, z1: number, x2: number, y2: number, z2: number) => {
      const a = new THREE.Vector3(x1, y1, z1), b = new THREE.Vector3(x2, y2, z2);
      const len = a.distanceTo(b);
      const m = new THREE.Mesh(new THREE.CylinderGeometry(0.045, 0.045, len, 5), cableMat);
      m.position.copy(a).lerp(b, 0.5);
      m.quaternion.setFromUnitVectors(new THREE.Vector3(0, 1, 0), b.clone().sub(a).normalize());
      g.add(m);
    };
    cable(0, 80.5, -45, 0, 78, -12);
    cable(0, 80.5, -45, 0, 78, -58);
    cable(0, 76, -16, 0, 66, -16);                                 // hook line
    this.box(1.2, 1.2, 1.2, darkMat, 0, 65.2, -16, false, g);      // hook block
    const plank = this.box(4, 0.4, 6, mat(TEX.wood(), 2, 3, 0.8), 0, 78.2, -12, true, g);
    plank.castShadow = true;

    // Billboard with real art + frame + support struts
    const board = new THREE.Mesh(new THREE.BoxGeometry(24, 8, 0.8),
      [darkMat, darkMat, darkMat, darkMat, mat(TEX.billboard(), 1, 1, 0.6), darkMat]);
    board.position.set(0, 30, -23.5);
    board.castShadow = true;
    g.add(board);
    this.colliders.push({ type: 'box', center: new THREE.Vector3(0, 30, -23.5), size: new THREE.Vector3(24, 8, 0.8) });
    this.box(24.6, 0.5, 1, darkMat, 0, 34.2, -23.5, false, g);
    this.box(24.6, 0.5, 1, darkMat, 0, 25.8, -23.5, false, g);
    this.scene.add(g);
  }

  private buildElToroStairs() {
    const g = new THREE.Group();
    const concrete = mat(TEX.concrete(), 3, 1, 0.85);
    const nosing = new THREE.MeshStandardMaterial({ color: 0x3a3f46, roughness: 0.7 });
    const totalSteps = 24, stepDepth = 0.8, stepHeight = 0.55;
    for (let i = 0; i < totalSteps; i++) {
      const y = (totalSteps - i) * stepHeight - stepHeight / 2;
      const z = i * stepDepth - 6;
      this.box(10, stepHeight, stepDepth, concrete, 28, y, z, true, g);
      this.box(10, 0.09, 0.14, nosing, 28, y + stepHeight / 2 - 0.045, z + stepDepth / 2 - 0.07, false, g);
    }
    this.box(14, 1, 14, mat(TEX.concrete(), 4, 4, 0.85), 28, totalSteps * stepHeight, -13, true, g);
    // side cheek walls + brick planters
    for (const dx of [-5.6, 5.6]) {
      const cheek = this.box(1.2, 7, 21, mat(TEX.brick(), 6, 2, 0.9), 28 + dx, 3.4, 3.4, false, g);
      cheek.rotation.x = 0.6;
    }
    // center handrail with posts
    const railMat = new THREE.MeshStandardMaterial({ color: 0xd8dde2, metalness: 0.92, roughness: 0.2 });
    const rail = new THREE.Mesh(new THREE.CylinderGeometry(0.07, 0.07, totalSteps * stepDepth * 1.32, 10), railMat);
    rail.geometry.rotateX(Math.PI / 4);
    rail.position.set(28, (totalSteps * stepHeight) / 2 + 1.15, (totalSteps * stepDepth) / 2 - 6);
    rail.castShadow = true;
    g.add(rail);
    for (let i = 0; i < 6; i++) {
      const t = i / 5;
      const post = new THREE.Mesh(new THREE.CylinderGeometry(0.05, 0.05, 1.1, 8), railMat);
      post.position.set(28, (1 - t) * totalSteps * stepHeight + 0.55, -6 + t * totalSteps * stepDepth);
      g.add(post);
    }
    // dumpster with lid ribs + wheels
    const dumpMat = new THREE.MeshStandardMaterial({ color: 0x1e6b3a, roughness: 0.55, metalness: 0.35 });
    this.box(4, 2.2, 2.5, dumpMat, 28, 1.1, totalSteps * stepDepth + 2, true, g);
    for (let i = 0; i < 4; i++)
      this.box(4.06, 0.16, 0.3, dumpMat, 28, 2.28, totalSteps * stepDepth + 1.1 + i * 0.6, false, g);
    this.scene.add(g);
  }

  private buildQuarryZone() {
    const g = new THREE.Group();
    const rock = mat(TEX.rock(), 8, 5, 0.96);
    this.box(40, 24, 30, rock, 50, 12, -50, true, g);
    // terraced benches + scattered boulders break the box silhouette
    this.box(44, 3, 34, rock, 50, 1.5, -50, true, g);
    this.box(36, 2.4, 26, rock, 50, 23, -50, true, g);
    const boulderMat = mat(TEX.rock(), 2, 2, 0.97);
    const spots: [number, number, number, number][] = [
      [34, 1.6, -30, 3.2], [66, 2.2, -28, 4.4], [28, 1.1, -58, 2.2],
      [72, 1.4, -62, 2.8], [44, 25.2, -62, 2.4], [58, 25, -38, 1.9],
    ];
    for (const [x, y, z, r] of spots) {
      const b = new THREE.Mesh(new THREE.IcosahedronGeometry(r, 1), boulderMat);
      b.position.set(x, y, z);
      b.rotation.set(Math.random() * 3, Math.random() * 3, Math.random() * 3);
      b.scale.y = 0.72;
      b.castShadow = true;
      b.receiveShadow = true;
      g.add(b);
      this.colliders.push({ type: 'box', center: new THREE.Vector3(x, y, z), size: new THREE.Vector3(r * 1.5, r * 1.2, r * 1.5) });
    }
    const chute = this.box(10, 1, 24, mat(TEX.diamondPlate(), 4, 8, 0.45, 0.7), 40, 24, -40, true, g);
    chute.rotation.x = -0.4;
    chute.rotation.y = -0.5;
    for (const dz of [-5.2, 5.2]) {
      const lip = this.box(0.5, 1.6, 24, mat(TEX.hazard(), 8, 1, 0.7), 40, 24.6, -40, false, g);
      lip.rotation.x = -0.4;
      lip.rotation.y = -0.5;
      lip.translateX(dz);
    }
    this.scene.add(g);
  }

  private buildStreetPlaza() {
    const g = new THREE.Group();
    const concrete = mat(TEX.concrete(), 4, 1, 0.8);
    const copingMat = new THREE.MeshStandardMaterial({ color: 0xd8dde2, metalness: 0.92, roughness: 0.18 });

    // Bowl: rim coping ring + painted inner wall disc
    const bowlWall = new THREE.Mesh(new THREE.CylinderGeometry(8, 6.4, 1.6, 36, 1, true),
      new THREE.MeshStandardMaterial({ map: TEX.concrete(), roughness: 0.6, side: THREE.DoubleSide, color: 0xbcd2e0 }));
    bowlWall.position.set(-15, 0.8, 20);
    bowlWall.receiveShadow = true;
    g.add(bowlWall);
    const coping = new THREE.Mesh(new THREE.TorusGeometry(8, 0.14, 10, 48), copingMat);
    coping.rotation.x = Math.PI / 2;
    coping.position.set(-15, 1.62, 20);
    coping.castShadow = true;
    g.add(coping);
    for (let i = 0; i < 10; i++) {
      const a = (i / 10) * Math.PI * 2;
      this.colliders.push({ type: 'box',
        center: new THREE.Vector3(-15 + Math.cos(a) * 7.4, 0.8, 20 + Math.sin(a) * 7.4),
        size: new THREE.Vector3(4.6, 1.6, 4.6) });
    }
    const bowlFloor = new THREE.Mesh(new THREE.CircleGeometry(6.4, 36), mat(TEX.concrete(), 3, 3, 0.7));
    bowlFloor.rotation.x = -Math.PI / 2;
    bowlFloor.position.set(-15, 0.14, 20);
    bowlFloor.receiveShadow = true;
    g.add(bowlFloor);

    // Funbox pyramid with metal edge angles
    const pyramid = new THREE.Mesh(new THREE.ConeGeometry(5, 1.8, 4), mat(TEX.concrete(), 3, 2, 0.8));
    pyramid.rotation.y = Math.PI / 4;
    pyramid.position.set(0, 0.9, 18);
    pyramid.castShadow = true;
    pyramid.receiveShadow = true;
    g.add(pyramid);
    this.colliders.push({ type: 'box', center: new THREE.Vector3(0, 0.9, 18), size: new THREE.Vector3(4, 1.8, 4) });
    this.box(1.6, 0.18, 1.6, mat(TEX.diamondPlate(), 1, 1, 0.5, 0.65), 0, 1.86, 18, false, g);

    // Grind ledge with steel coping edges + painted side stripe
    this.box(9, 0.9, 1.4, concrete, -6, 0.45, 12, true, g);
    for (const dz of [-0.72, 0.72])
      this.box(9.05, 0.12, 0.12, copingMat, -6, 0.92, 12 + dz, false, g);
    this.box(9.02, 0.22, 1.42, new THREE.MeshStandardMaterial({ color: 0xe11d48, roughness: 0.6 }), -6, 0.68, 12, false, g);

    // Quarter pipe against plaza edge (visual; collider as box at base)
    const qp = new THREE.Mesh(new THREE.CylinderGeometry(3.2, 3.2, 12, 24, 1, false, Math.PI, Math.PI / 2),
      new THREE.MeshStandardMaterial({ map: TEX.wood(), roughness: 0.75, side: THREE.DoubleSide }));
    qp.rotation.z = Math.PI / 2;
    qp.position.set(-26, 3.2, 26);
    qp.castShadow = true;
    qp.receiveShadow = true;
    g.add(qp);
    const qpCoping = new THREE.Mesh(new THREE.CylinderGeometry(0.09, 0.09, 12, 10), copingMat);
    qpCoping.rotation.z = Math.PI / 2;
    qpCoping.position.set(-29.2, 3.25, 26);
    g.add(qpCoping);
    this.box(3.4, 3.2, 12, mat(TEX.wood(), 2, 4, 0.85), -28.6, 1.6, 26, true, g);

    // Flat rail on posts
    const rail = new THREE.Mesh(new THREE.CylinderGeometry(0.06, 0.06, 8, 10), copingMat);
    rail.rotation.z = Math.PI / 2;
    rail.position.set(8, 0.55, 16);
    rail.castShadow = true;
    g.add(rail);
    for (const dx of [-3.6, 0, 3.6]) {
      const post = new THREE.Mesh(new THREE.CylinderGeometry(0.045, 0.045, 0.55, 8), copingMat);
      post.position.set(8 + dx, 0.27, 16);
      g.add(post);
    }
    this.colliders.push({ type: 'box', center: new THREE.Vector3(8, 0.5, 16), size: new THREE.Vector3(8, 0.35, 0.3) });

    // Benches: wood slats on steel legs
    for (let i = 0; i < 3; i++) {
      const bx = (i - 1) * 8;
      for (let sIdx = 0; sIdx < 3; sIdx++)
        this.box(4, 0.09, 0.34, mat(TEX.wood(), 3, 1, 0.8), bx, 0.62, 29.62 + sIdx * 0.38, false, g);
      for (const dx of [-1.7, 1.7])
        this.box(0.14, 0.62, 1.1, copingMat, bx + dx, 0.31, 30, false, g);
      this.colliders.push({ type: 'box', center: new THREE.Vector3(bx, 0.35, 30), size: new THREE.Vector3(4, 0.7, 1.2) });
    }

    // Traffic cones with white reflective band + square base
    const coneMat = new THREE.MeshStandardMaterial({ color: 0xe85d10, roughness: 0.55 });
    const bandMat = new THREE.MeshStandardMaterial({ color: 0xf2f2ee, roughness: 0.4 });
    for (const [cx, cz] of [[6, 14], [10, 22], [-12, 30], [16, 8], [-20, 6], [14, 34], [-4, 36]] as const) {
      const cone = new THREE.Mesh(new THREE.ConeGeometry(0.3, 0.78, 14), coneMat);
      cone.position.set(cx, 0.43, cz);
      cone.castShadow = true;
      g.add(cone);
      const band = new THREE.Mesh(new THREE.CylinderGeometry(0.17, 0.21, 0.16, 14), bandMat);
      band.position.set(cx, 0.42, cz);
      g.add(band);
      this.box(0.62, 0.06, 0.62, coneMat, cx, 0.03, cz, false, g);
    }
    this.scene.add(g);
  }

  /** Street dressing + skyline — the stuff that kills the empty-lot look. */
  private buildDressing() {
    const g = new THREE.Group();
    // Wooden crates (stacked, some rotated) + barrels
    const crateMat = mat(TEX.wood(), 1, 1, 0.85);
    const crateAt = (x: number, y: number, z: number, s: number, rot = 0) => {
      const m = this.box(s, s, s, crateMat, x, y, z, false, g);
      m.rotation.y = rot;
      return m;
    };
    crateAt(18, 0.75, 24, 1.5); crateAt(19.6, 0.75, 24.2, 1.5, 0.3); crateAt(18.7, 2.25, 24.1, 1.5, -0.2);
    crateAt(-22, 0.6, 12, 1.2, 0.5); crateAt(-22.2, 1.8, 12.1, 1.2, 0.15);
    crateAt(34, 0.75, 14, 1.5, 0.4); crateAt(-34, 0.75, 32, 1.5);
    for (const [x, y, z, sz] of [[18, 0.75, 24, 1.5], [19.6, 0.75, 24.2, 1.5], [18.7, 2.25, 24.1, 1.5],
      [-22, 0.6, 12, 1.2], [-22.2, 1.8, 12.1, 1.2], [34, 0.75, 14, 1.5], [-34, 0.75, 32, 1.5]] as const)
      this.colliders.push({ type: 'box', center: new THREE.Vector3(x, y, z), size: new THREE.Vector3(sz, sz, sz) });
    const barrelCols = [0x2456a6, 0xb02a2a, 0x2e7d46, 0xd8d8d8];
    const barrelAt = (x: number, z: number, i: number) => {
      const m = new THREE.Mesh(new THREE.CylinderGeometry(0.36, 0.36, 0.95, 16),
        new THREE.MeshStandardMaterial({ color: barrelCols[i % 4], roughness: 0.45, metalness: 0.5 }));
      m.position.set(x, 0.48, z);
      m.castShadow = true;
      m.receiveShadow = true;
      g.add(m);
      for (const dy of [-0.28, 0.28]) {
        const rib = new THREE.Mesh(new THREE.TorusGeometry(0.365, 0.025, 6, 20), m.material as THREE.Material);
        rib.rotation.x = Math.PI / 2;
        rib.position.set(x, 0.48 + dy, z);
        g.add(rib);
      }
    };
    barrelAt(20.5, 22.6, 0); barrelAt(21.3, 23.3, 1); barrelAt(-23.6, 13.4, 2);
    barrelAt(35.8, 12.6, 3); barrelAt(-32.4, 33.6, 0); barrelAt(12, 36.5, 1);
    for (const [x, z] of [[20.5, 22.6], [21.3, 23.3], [-23.6, 13.4], [35.8, 12.6], [-32.4, 33.6], [12, 36.5]] as const)
      this.colliders.push({ type: 'box', center: new THREE.Vector3(x, 0.48, z), size: new THREE.Vector3(0.72, 0.95, 0.72) });

    // Streetlights along the highway + plaza
    const poleMat = new THREE.MeshStandardMaterial({ color: 0x3a4048, metalness: 0.7, roughness: 0.4 });
    const lampMat = new THREE.MeshStandardMaterial({ color: 0xfff2cc, emissive: 0xffdf9e, emissiveIntensity: 0.9 });
    const lightAt = (x: number, z: number, dir: number) => {
      const pole = new THREE.Mesh(new THREE.CylinderGeometry(0.09, 0.13, 7.5, 10), poleMat);
      pole.position.set(x, 3.75, z);
      pole.castShadow = true;
      g.add(pole);
      this.colliders.push({ type: 'box', center: new THREE.Vector3(x, 3.75, z), size: new THREE.Vector3(0.3, 7.5, 0.3) });
      const arm = this.box(0.12, 0.12, 2.4, poleMat, x, 7.45, z + dir * 1.1, false, g);
      arm.castShadow = false;
      this.box(0.5, 0.14, 1.1, lampMat, x, 7.38, z + dir * 2.1, false, g);
    };
    for (let x = -90; x <= 90; x += 30) { lightAt(x, 38.6, 1); lightAt(x + 15, 59.4, -1); }
    lightAt(-30, 8, 1); lightAt(24, 36, -1);

    // Brick low buildings flanking the plaza (street wall, not empty lot)
    const brick = mat(TEX.brick(), 6, 3, 0.9);
    const facade2 = mat(TEX.facade(), 4, 3, 0.6, 0.2);
    const shop = (x: number, z: number, w: number, h: number, m: THREE.Material) => {
      this.box(w, h, 14, m, x, h / 2, z, true, g);
      this.box(w + 0.6, 0.5, 14.6, mat(TEX.concrete(), 6, 1, 0.85), x, h + 0.25, z, false, g);
    };
    shop(-46, 18, 26, 13, brick);
    shop(48, 22, 30, 17, facade2);
    shop(-44, -22, 24, 19, facade2);
    shop(46, 62, 34, 11, brick);
    shop(-52, 64, 30, 15, facade2);

    // Distant skyline ring — lit-window silhouettes in the haze
    const skyMat = mat(TEX.facade(), 2, 5, 0.8);
    for (let i = 0; i < 42; i++) {
      const a = (i / 42) * Math.PI * 2 + (Math.random() - 0.5) * 0.1;
      const r = 235 + Math.random() * 70;
      const h = 34 + Math.random() * 85;
      const w = 20 + Math.random() * 26;
      const b = new THREE.Mesh(new THREE.BoxGeometry(w, h, w), skyMat);
      b.position.set(Math.cos(a) * r, h / 2 - 2, Math.sin(a) * r);
      b.rotation.y = -a;
      g.add(b);
    }
    // Hills behind the quarry side
    const hillMat = mat(TEX.grass(), 14, 4, 1);
    for (const [x, z, r, h] of [[150, -190, 130, 42], [-40, -230, 160, 55], [-210, -120, 120, 38]] as const) {
      const hill = new THREE.Mesh(new THREE.ConeGeometry(r, h, 24), hillMat);
      hill.position.set(x, h / 2 - 3, z);
      g.add(hill);
    }
    this.scene.add(g);
  }

  /**
   * Terrain height calculation function (unchanged from proven build)
   */
  public getTerrainHeight(x: number, z: number): number {
    if (x >= -72 && x <= -18 && z >= -22 && z <= 2) {
      if (x <= -48) return 52;
      return Math.max(0, 52 * (-18 - x) / 30);
    }
    if (Math.abs(x) <= 16 && Math.abs(z - -40) <= 16) return 45;
    if (x >= 30 && x <= 70 && z >= -65 && z <= -35) return 24;
    return 0;
  }
}
