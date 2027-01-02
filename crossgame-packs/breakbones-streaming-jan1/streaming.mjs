// Breakbones streaming/render smoothness — Muse Fringe, Jan 1 2027 wave 2.
// Model: GTA IV Streaming.cpp (request queue + per-frame budget + priority by
// distance) and Mirror's Edge streaming docs already in bases/, adapted to
// three.js. Pure logic, no three import: GameCanvas/StuntWorld feed it zones.
// Fixes one-at-a-time pop-in: preload ring ahead of camera, reveal a whole
// ring only when loaded, spend <= budgetMs per frame building.

export class StreamingManager {
  constructor({ budgetMs = 4, preloadRadius = 160, revealRadius = 120 } = {}) {
    this.budgetMs = budgetMs; this.preloadRadius = preloadRadius;
    this.revealRadius = revealRadius;
    this.zones = new Map(); // id -> {id,x,z,build,state,costMs}
    this.stats = { built: 0, revealed: 0, frames: 0, maxFrameMs: 0, popIns: 0 };
  }
  register(id, x, z, build, costMs = 2) {
    this.zones.set(id, { id, x, z, build, costMs, state: 'cold' });
  }
  // Call per frame with camera/player pos + velocity. Builds nearest-first
  // within budget; a zone reveals only inside revealRadius AND built, and
  // zones in the preload ring build before the player can see them missing.
  update(px, pz, vx = 0, vz = 0, now = () => performance.now()) {
    const t0 = now(); this.stats.frames++;
    const ax = px + vx * 1.5, az = pz + vz * 1.5; // lookahead point
    const queue = [...this.zones.values()]
      .filter(z => z.state === 'cold')
      .map(z => ({ z, d: Math.hypot(z.x - ax, z.z - az) }))
      .filter(e => e.d <= this.preloadRadius)
      .sort((a, b) => a.d - b.d);
    for (const { z } of queue) {
      if (now() - t0 + z.costMs > this.budgetMs && this.stats.built > 0) break;
      z.build(); z.state = 'built'; this.stats.built++;
    }
    for (const z of this.zones.values()) {
      if (z.state !== 'built') continue;
      const d = Math.hypot(z.x - px, z.z - pz);
      if (d <= this.revealRadius) {
        // pop-in = revealed while player already close enough to see it appear
        if (d < this.revealRadius * 0.5) this.stats.popIns++;
        z.state = 'live'; this.stats.revealed++;
      }
    }
    this.stats.maxFrameMs = Math.max(this.stats.maxFrameMs, now() - t0);
    return this.stats;
  }
}

// LOD tiers: full <60m, mid <140m, impostor/billboard beyond, culled >500m
// (camera far is 500 in GameCanvas). Hysteresis stops tier flicker.
export function lodTier(dist, prev = 0) {
  const edges = [60, 140, 500];
  let tier = edges.findIndex(e => dist < e);
  if (tier === -1) tier = 3;
  if (prev < tier && dist < edges[prev] * 1.15) return prev;
  if (prev > tier && tier < 3 && dist > edges[tier] * 0.85) return prev;
  return tier;
}

// Frustum sphere test (plane normals from camera matrices, three-compatible
// arrays [nx,ny,nz,d] x6). Returns visible boolean.
export function sphereVisible(planes, x, y, z, r) {
  for (const [nx, ny, nz, d] of planes)
    if (nx * x + ny * y + nz * z + d < -r) return false;
  return true;
}

// Instancing planner: repeated prop keys -> one InstancedMesh draw call each.
// Input [{key}], output {drawCallsBefore, drawCallsAfter, groups}.
export function planInstancing(items) {
  const groups = new Map();
  for (const it of items) groups.set(it.key, (groups.get(it.key) || 0) + 1);
  return {
    drawCallsBefore: items.length,
    drawCallsAfter: groups.size,
    groups: [...groups].map(([key, count]) => ({ key, count })),
  };
}

// Renderer settings that stop stalls on phone GPUs (GameCanvas today:
// pixelRatio min(dpr,2), PCFSoft 2048 shadow over 200m, far 500).
export const RENDER_SETTINGS = {
  pixelRatioCap: 1.5,          // was 2: 44% fewer pixels at cap
  shadowMapSize: 1024,         // was 2048, tighten shadow camera to player
  shadowCameraHalfExtent: 60,  // was 100
  cameraFar: 500,
  powerPreference: 'high-performance',
  shaderWarmup: 'renderer.compile(scene,camera) behind loading screen, then reveal',
  textureRule: 'canvas textures 512 max stay; any imported texture -> KTX2/Basis, atlas repeated props',
};
