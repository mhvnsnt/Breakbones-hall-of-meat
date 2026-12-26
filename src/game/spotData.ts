/**
 * SPOT DATA — the portable, self-building spot format (boss order
 * 2026-12-14: Spawn-style — the game builds itself).
 *
 * A SpotLayout is plain JSON: a list of pieces on a grid of real metres.
 * The same layout drives the web game (builderWorld.ts renders it) and is
 * the shared format FiveM will consume later — no engine types in here.
 *
 * CONVENTIONS (every consumer must agree):
 * - Units are metres. x east, z south, y up (Three.js axes).
 * - Piece `y` is the ABSOLUTE height of the piece's base (its underside).
 *   A piece sitting on flat ground has y = ground height (usually 0);
 *   a ramp sitting on a platform deck has y = deck-top height.
 *   When placing by hand, set y = terrainHeight(x, z) to seat it.
 * - `rotY` is yaw in radians, Three.js rotation.y. At rotY = 0 the piece's
 *   EXIT / downhill direction is -Z: a ramp is entered low at its +Z edge
 *   and launches off its high -Z lip; stairs descend toward -Z; a launcher
 *   fires toward -Z; rails/ledges run along Z; a spawn at rotY = 0 faces
 *   -Z, which matches characterHeading = 0 in ragdoll.ts
 *   (forward = (-sin h, -cos h)).
 * - `scale` multiplies footprint AND height uniformly (1 = PIECE_SIZE).
 * - Generated spots run as a line toward -Z from a high spawn.
 */

export type PieceType =
  | 'ramp' | 'quarter' | 'rail' | 'stairs' | 'ledge' | 'platform'
  | 'wall' | 'crate' | 'barrel' | 'spawn' | 'ring' | 'launcher';

export interface SpotPiece {
  id: string;
  type: PieceType;
  x: number;
  y: number;
  z: number;
  rotY: number;
  scale: number;
}

export interface SpotLayout {
  version: 1;
  name: string;
  theme: string;
  pieces: SpotPiece[];
}

export type SpotTheme = 'rooftops' | 'plaza' | 'highway';

export const PIECE_DEFS: Record<PieceType, { label: string; glyph: string; blurb: string }> = {
  ramp:     { label: 'RAMP',     glyph: '◢', blurb: 'Kicker up and out' },
  quarter:  { label: 'QUARTER',  glyph: '◜', blurb: 'Curved wall of air' },
  rail:     { label: 'RAIL',     glyph: '━', blurb: 'Grind it' },
  stairs:   { label: 'STAIRS',   glyph: '▟', blurb: 'Send the set' },
  ledge:    { label: 'LEDGE',    glyph: '▬', blurb: 'Slide the block' },
  platform: { label: 'DECK',     glyph: '▦', blurb: 'Roof to land on' },
  wall:     { label: 'WALL',     glyph: '▥', blurb: 'Wall-ride face' },
  crate:    { label: 'CRATE',    glyph: '▣', blurb: 'Smashable stack' },
  barrel:   { label: 'BARREL',   glyph: '◍', blurb: 'Bounce off it' },
  spawn:    { label: 'START',    glyph: '⚑', blurb: 'Drop-in point' },
  ring:     { label: 'RING',     glyph: '◎', blurb: 'Fly through it' },
  launcher: { label: 'LAUNCH',   glyph: '➤', blurb: 'Full-send pad' },
};

/** Base footprint/height in metres at scale 1 (w = x, h = y, d = z). */
export const PIECE_SIZE: Record<PieceType, { w: number; h: number; d: number }> = {
  ramp:     { w: 4.0, h: 1.6, d: 5.0 },
  quarter:  { w: 5.0, h: 2.6, d: 3.4 },
  rail:     { w: 0.8, h: 0.55, d: 4.0 },
  stairs:   { w: 3.6, h: 1.8, d: 4.8 },
  ledge:    { w: 0.9, h: 0.55, d: 4.0 },
  platform: { w: 6.0, h: 2.4, d: 6.0 },
  wall:     { w: 4.0, h: 2.2, d: 0.4 },
  crate:    { w: 1.1, h: 1.1, d: 1.1 },
  barrel:   { w: 0.72, h: 0.95, d: 0.72 },
  spawn:    { w: 0.8, h: 3.0, d: 0.8 },
  ring:     { w: 3.0, h: 3.2, d: 0.3 },
  launcher: { w: 3.4, h: 1.5, d: 4.6 },
};

export const PIECE_TYPES = Object.keys(PIECE_DEFS) as PieceType[];

const STORAGE_KEY = 'breakbones_spot_layout';
const MAX_PIECES = 400;

let pieceCounter = 0;

export function newPiece(type: PieceType, x: number, y: number, z: number, rotY = 0): SpotPiece {
  pieceCounter += 1;
  return {
    id: `p${Date.now().toString(36)}${pieceCounter.toString(36)}`,
    type, x, y, z, rotY, scale: 1,
  };
}

export function emptyLayout(): SpotLayout {
  return { version: 1, name: 'My Spot', theme: 'custom', pieces: [] };
}

/* ------------------------------------------------------------------ */
/* Seeded generator — the game builds itself                           */
/* ------------------------------------------------------------------ */

/** mulberry32: tiny deterministic PRNG. Same seed = same spot, always. */
function rngFrom(seed: number): () => number {
  let a = seed >>> 0 || 1;
  return () => {
    a |= 0; a = (a + 0x6d2b79f5) | 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

class SpotBuilder {
  pieces: SpotPiece[] = [];
  private n = 0;
  constructor(private rnd: () => number) {}
  /** random in [lo, hi) */
  r(lo: number, hi: number): number { return lo + this.rnd() * (hi - lo); }
  pick<T>(arr: readonly T[]): T { return arr[Math.floor(this.rnd() * arr.length)]; }
  side(): number { return this.rnd() < 0.5 ? -1 : 1; }
  add(type: PieceType, x: number, y: number, z: number, rotY = 0, scale = 1): SpotPiece {
    this.n += 1;
    const p: SpotPiece = {
      id: `g${this.n}`, type,
      x: round2(x), y: round2(y), z: round2(z),
      rotY: round2(rotY), scale: round2(scale),
    };
    this.pieces.push(p);
    return p;
  }
  /** Deck-top height of a platform whose base is y at the given scale. */
  deckTop(y: number, scale: number): number { return y + PIECE_SIZE.platform.h * scale; }
  /** A platform whose deck top lands exactly on `top`. Returns deck top. */
  roof(x: number, top: number, z: number, scale: number): number {
    this.add('platform', x, top - PIECE_SIZE.platform.h * scale, z, 0, scale);
    return top;
  }
  /** Dressing that never blocks the centre line: crate/barrel/ledge off to a side. */
  dress(x: number, top: number, z: number, halfW: number): void {
    const kind = this.pick(['crate', 'barrel', 'ledge', 'crate'] as const);
    const dx = this.side() * Math.max(1.6, halfW - this.r(0.8, 1.6));
    const dz = this.r(-1.6, 1.6);
    if (kind === 'crate' && this.rnd() < 0.5) {
      this.add('crate', x + dx, top, z + dz, this.r(-0.4, 0.4));
      this.add('crate', x + dx, top + PIECE_SIZE.crate.h, z + dz, this.r(-0.4, 0.4), 0.85);
    } else {
      this.add(kind, x + dx, top, z + dz, kind === 'ledge' ? 0 : this.r(-0.4, 0.4));
    }
  }
}

function round2(v: number): number { return Math.round(v * 100) / 100; }

/**
 * Build a whole playable spot from a theme + seed alone.
 * Line runs toward -Z: high spawn, features in sequence, drops between.
 */
export function generateSpot(theme: SpotTheme, seed?: number): SpotLayout {
  const s = (seed ?? Math.floor(Math.random() * 1e9)) >>> 0;
  const b = new SpotBuilder(rngFrom(s));
  if (theme === 'rooftops') genRooftops(b);
  else if (theme === 'plaza') genPlaza(b);
  else genHighway(b);
  const names: Record<SpotTheme, string> = {
    rooftops: 'Rooftop Run', plaza: 'Street Plaza', highway: 'Highway Send',
  };
  return { version: 1, name: `${names[theme]} #${s % 10000}`, theme, pieces: b.pieces };
}

/** Elevated roofs, gaps with rings, ramps off every edge, final drop. */
function genRooftops(b: SpotBuilder): void {
  let top = b.r(15, 18);          // first roof deck height
  let z = 26;                     // cursor, walks toward -Z
  let x = 0;
  const roofs = 6;
  for (let i = 0; i < roofs; i++) {
    const scale = b.r(1.35, 1.8);
    const halfD = (PIECE_SIZE.platform.d * scale) / 2;
    const halfW = (PIECE_SIZE.platform.w * scale) / 2;
    b.roof(x, top, z, scale);
    if (i === 0) {
      b.add('spawn', x, top, z + halfD - 1.6, 0);
      b.add('rail', x + b.side() * 2.2, top, z + 0.5, 0);
    } else {
      b.dress(x, top, z, halfW);
      if (i % 2 === 0) b.add('ledge', x + b.side() * 2.4, top, z + b.r(-1, 1), 0);
    }
    const edgeZ = z - halfD;
    const last = i === roofs - 1;
    if (last) {
      // Final roof: quarter to catch air, then a launcher to the street.
      b.add('quarter', x - halfW + 2.6, top, z - halfD + 1.9, 0, 0.9);
      b.add('launcher', x + 1.2, top, edgeZ + 2.4, 0, b.r(1.0, 1.2));
      b.add('ring', x + 1.2, top + 2.2, edgeZ - 6, 0, 1.15);
      b.add('ring', x + 1.2, Math.max(2.4, top - 3.5), edgeZ - 13, 0, 1.3);
      b.add('crate', x - 2, 0, edgeZ - 18, 0.3);
      b.add('barrel', x + 3.4, 0, edgeZ - 19, 0);
      break;
    }
    // Ramp at the lip launches the gap to the next, lower roof.
    b.add('ramp', x, top, edgeZ + 2.6, 0, b.r(0.95, 1.2));
    const gap = b.r(5.5, 8.5);
    const drop = b.r(1.6, 3.0);
    const nextTop = Math.max(3.2, top - drop);
    b.add('ring', x, top + 2.6, edgeZ - gap / 2, 0, b.r(0.95, 1.15));
    if (i === 2) {
      // Wall-ride face beside one gap.
      b.add('wall', x + halfW + 2.2, nextTop, edgeZ - gap / 2, Math.PI / 2, 1.6);
    }
    if (i === 3) {
      // Stair set bridging down instead of a pure gap on this leg.
      b.add('stairs', x - 2.6, nextTop, edgeZ - 2.2, 0, 1.1);
    }
    x = Math.max(-6, Math.min(6, x + b.r(-3.5, 3.5)));
    z = edgeZ - gap - halfD; // approx: next roof centre (its own halfD varies)
    top = nextTop;
  }
}

/** Street level: decks, stair sets, rails, ledges, quarter, launcher. */
function genPlaza(b: SpotBuilder): void {
  // Start deck with stairs down the front.
  const startScale = 1.15;
  const startTop = b.deckTop(0, startScale);
  b.add('platform', 0, 0, 26, 0, startScale);
  b.add('spawn', 0, startTop, 28.2, 0);
  b.add('stairs', -1.4, 0, 20.4, 0, 1.15);            // descends toward -Z
  b.add('rail', 1.6, 0, 20.4, 0, 1.1);                // grind beside the set
  b.add('barrel', 3.6, 0, 17.5, 0);
  b.add('crate', -3.8, 0, 17.8, 0.4);

  // Feature line, alternating sides, rng picks each station's flavour.
  let z = 12;
  const stations = 6;
  for (let i = 0; i < stations; i++) {
    const kind = b.pick(['rail', 'ledge', 'ramp', 'rail', 'ledge'] as const);
    const dx = b.side() * b.r(1.2, 2.6);
    b.add(kind, dx, 0, z, 0, b.r(0.95, 1.2));
    if (b.r(0, 1) < 0.6) b.add(b.pick(['crate', 'barrel'] as const), -dx * 1.6, 0, z + b.r(-2, 2), b.r(-0.4, 0.4));
    if (i === 2) {
      // Mid-plaza deck: stairs UP (rotY = PI flips the descent), ramp off.
      b.add('stairs', 0, 0, z - 6.3, Math.PI, 1.45); // top step meets the deck edge
      const deckScale = 1.25;
      const deckTop = b.deckTop(0, deckScale);
      b.add('platform', 0, 0, z - 13.5, 0, deckScale);
      b.add('ledge', b.side() * 2.2, deckTop, z - 13.5, 0);
      b.add('ramp', 0, deckTop, z - 15.6, 0, 1.05);
      b.add('ring', 0, deckTop + 2.4, z - 21, 0, 1.05);
      z -= 26;
    } else {
      z -= b.r(9.5, 12);
    }
  }

  // Finale: launcher through a ring, quarter to finish.
  b.add('launcher', 0, 0, z, 0, 1.15);
  b.add('ring', 0, 2.8, z - 8, 0, 1.2);
  b.add('wall', 4.6, 0, z - 10, Math.PI / 2, 1.4);
  b.add('quarter', 0, 0, z - 19, 0, 1.25);
  b.add('crate', -3.4, 0, z - 15, 0.2);
  b.add('barrel', 3.2, 0, z - 16.5, 0);
}

/** Long send: high start, launcher + ring chains over island decks. */
function genHighway(b: SpotBuilder): void {
  let top = b.r(19, 23);
  let z = 34;
  let x = 0;
  const islands = 5;
  for (let i = 0; i < islands; i++) {
    const scale = b.r(1.3, 1.7);
    const halfD = (PIECE_SIZE.platform.d * scale) / 2;
    const halfW = (PIECE_SIZE.platform.w * scale) / 2;
    b.roof(x, top, z, scale);
    const edgeZ = z - halfD;
    if (i === 0) {
      b.add('spawn', x, top, z + halfD - 1.6, 0);
      b.add('launcher', x, top, edgeZ + 2.5, 0, b.r(1.1, 1.3));
    } else {
      b.dress(x, top, z + 1, halfW);
      if (i % 2 === 1) b.add('rail', x + b.side() * 2.0, top, z + 0.5, 0);
      const last = i === islands - 1;
      b.add(last ? 'launcher' : 'ramp', x, top, edgeZ + 2.6, 0, b.r(1.05, 1.3));
    }
    // Ring chain over the long gap to the next island.
    const gap = b.r(15, 21);
    const drop = b.r(2.6, 4.2);
    const nextTop = Math.max(2.6, top - drop);
    const rings = 3;
    for (let k = 0; k < rings; k++) {
      const t = (k + 1) / (rings + 1);
      b.add('ring', x + Math.sin(t * Math.PI) * b.r(-1.5, 1.5),
        top + 3.4 - t * (drop + 2.2), edgeZ - gap * t, 0, b.r(1.05, 1.3));
    }
    if (i === 1) b.add('wall', x - halfW - 2.4, nextTop, edgeZ - gap / 2, Math.PI / 2, 1.8);
    x = Math.max(-7, Math.min(7, x + b.r(-4, 4)));
    z = edgeZ - gap - halfD;
    top = nextTop;
  }
  // Street landing dressing under the final send.
  b.add('crate', x - 2.4, 0, z + 6, 0.3);
  b.add('crate', x - 2.4, PIECE_SIZE.crate.h, z + 6, -0.2, 0.85);
  b.add('barrel', x + 2.8, 0, z + 5, 0);
  b.add('stairs', x, 0, z - 2, 0, 1.3);
}

/* ------------------------------------------------------------------ */
/* Persistence + sharing                                               */
/* ------------------------------------------------------------------ */

export function saveLayout(l: SpotLayout): void {
  try {
    localStorage.setItem(STORAGE_KEY, exportJSON(l));
  } catch { /* storage full/blocked — building still works in-memory */ }
}

export function loadLayout(): SpotLayout | null {
  try {
    const text = localStorage.getItem(STORAGE_KEY);
    return text ? importJSON(text) : null;
  } catch {
    return null;
  }
}

export function exportJSON(l: SpotLayout): string {
  return JSON.stringify(sanitizeLayout(l) ?? emptyLayout(), null, 2);
}

/** Parse + validate + sanitize. Never throws; null if unusable. */
export function importJSON(text: string): SpotLayout | null {
  try {
    return sanitizeLayout(JSON.parse(text));
  } catch {
    return null;
  }
}

/** base64url of the compact JSON — safe in a ?spot= share link. */
export function packLayout(l: SpotLayout): string {
  const clean = sanitizeLayout(l) ?? emptyLayout();
  const bytes = new TextEncoder().encode(JSON.stringify(clean));
  let bin = '';
  for (let i = 0; i < bytes.length; i += 0x8000) {
    bin += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
  }
  return btoa(bin).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

export function unpackLayout(s: string): SpotLayout | null {
  try {
    const b64 = s.replace(/-/g, '+').replace(/_/g, '/');
    const bin = atob(b64 + '='.repeat((4 - (b64.length % 4)) % 4));
    const bytes = Uint8Array.from(bin, (c) => c.charCodeAt(0));
    return importJSON(new TextDecoder().decode(bytes));
  } catch {
    return null;
  }
}

/**
 * Where the rider drops in: the spawn piece if there is one, else the
 * highest platform deck, else null (caller falls back to its own spawn).
 * pos.y is the standing surface height.
 */
export function layoutSpawn(l: SpotLayout): { pos: [number, number, number]; rotY: number } | null {
  const spawn = l.pieces.find((p) => p.type === 'spawn');
  if (spawn) return { pos: [spawn.x, spawn.y, spawn.z], rotY: spawn.rotY };
  let best: SpotPiece | null = null;
  let bestTop = -Infinity;
  for (const p of l.pieces) {
    if (p.type !== 'platform') continue;
    const top = p.y + PIECE_SIZE.platform.h * p.scale;
    if (top > bestTop) { bestTop = top; best = p; }
  }
  if (best) return { pos: [best.x, bestTop, best.z], rotY: best.rotY };
  return null;
}

/* ------------------------------------------------------------------ */
/* Validation                                                          */
/* ------------------------------------------------------------------ */

function clamp(v: number, lo: number, hi: number): number {
  return Math.min(hi, Math.max(lo, v));
}

function finite(v: unknown): v is number {
  return typeof v === 'number' && Number.isFinite(v);
}

function sanitizeLayout(raw: unknown): SpotLayout | null {
  if (!raw || typeof raw !== 'object') return null;
  const o = raw as Record<string, unknown>;
  if (!Array.isArray(o.pieces)) return null;
  const seen = new Set<string>();
  const pieces: SpotPiece[] = [];
  for (const item of o.pieces.slice(0, MAX_PIECES)) {
    if (!item || typeof item !== 'object') continue;
    const p = item as Record<string, unknown>;
    if (typeof p.type !== 'string' || !(p.type in PIECE_DEFS)) continue;
    if (!finite(p.x) || !finite(p.y) || !finite(p.z)) continue;
    let id = typeof p.id === 'string' && p.id.length > 0 ? p.id.slice(0, 40) : '';
    if (!id || seen.has(id)) id = newPiece(p.type as PieceType, 0, 0, 0).id;
    seen.add(id);
    pieces.push({
      id,
      type: p.type as PieceType,
      x: clamp(p.x, -500, 500),
      y: clamp(p.y, -10, 200),
      z: clamp(p.z, -500, 500),
      rotY: finite(p.rotY) ? Math.round(Math.atan2(Math.sin(p.rotY), Math.cos(p.rotY)) * 10000) / 10000 : 0,
      scale: finite(p.scale) ? clamp(p.scale, 0.4, 3) : 1,
    });
  }
  return {
    version: 1,
    name: typeof o.name === 'string' && o.name.trim() ? o.name.slice(0, 60) : 'My Spot',
    theme: typeof o.theme === 'string' && o.theme.trim() ? o.theme.slice(0, 30) : 'custom',
    pieces,
  };
}
