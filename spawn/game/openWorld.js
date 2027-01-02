// Breakbones open world, missions and retail menus.
// Owner Jan 1 2027 22:22 CST: different areas and missions, go to the
// mission Skate/GTA way, decomps for open-world mission systems wired
// together, RPG/story/customization, real game menus with previews of
// the sets being picked, nothing obscuring the screen, no terminal
// screens, no text dumps, commercial retail quality.
// Signed Muse Fringe.
//
// Decomp mapping (bases already in repo, see docs/BREAKBONES-OPEN-WORLD-JAN1.md):
// - GTA (gta4-reversed MIT, openRAGE): mission marker in world, go to
//   marker, objective steps, fail/retry, free roam between missions,
//   district streaming rings, minimap blips, fast travel only visited.
// - Skate (skate3recomp BSD-3, sk8pcport study): spot challenges in
//   districts, film-a-line, sponsor offers at spots, session markers.
// - Mirror's Edge (GPL study only): rooftop route markers, momentum
//   lines between districts.
// - Pathfinding: bases/open-world three-pathfinding MIT (navmesh A*,
//   channel funnel) + yuka MIT (graph Dijkstra, goals, FSM).
// No GTA VI code held or claimed. No retail assets.

export const WORLD = {
  name: "Bannon City",
  units: "meters",
  // One connected city. Districts tile a grid, roads/rails/rooftops
  // connect them, streaming rings load by camera (existing
  // StreamingManager 160 preload / 120 reveal / unload 560).
  streaming: { preloadM: 160, revealM: 120, unloadM: 560, budgetMs: 4 },
  gravityZones: ["earth", "moon", "zero", "mars"],
};

// 8 city districts from the 8 existing route names (spawn/game/routes.js)
// plus the moon exhibition site. Each is a real area with its own
// surfaces, services and side activities, not the same level re-skinned.
export const DISTRICTS = [
  { id: "trauma-row", name: "Trauma Row", route: "TRAUMA ROW", center: [0, 0], size: [220, 260], unlockChapter: 1,
    surfaces: ["street", "sidewalk", "hospital-steps", "parking-garage"],
    services: ["hospital", "shop", "boards"], rides: ["skateboard", "wheelchair", "pogo"],
    look: "downtown hospital row, wet streets, neon signs" },
  { id: "switchback", name: "Switchback Hills", route: "SWITCHBACK", center: [-320, -140], size: [260, 220], unlockChapter: 2,
    surfaces: ["hill-road", "stairs", "rails", "dirt-cut"],
    services: ["spot-check", "film-line"], rides: ["skateboard", "bmx", "unicycle"],
    look: "steep residential hills, stair sets, handrails" },
  { id: "icu-express", name: "ICU Express", route: "ICU EXPRESS", center: [340, -60], size: [420, 140], unlockChapter: 3,
    surfaces: ["highway", "on-ramp", "overpass", "median"],
    services: ["garage", "traffic"], rides: ["roadster", "motorcycle", "bicycle"],
    look: "elevated highway, traffic, windshield country" },
  { id: "pinball", name: "Pinball Bowl", route: "PINBALL", center: [-300, 220], size: [240, 240], unlockChapter: 2,
    surfaces: ["bowl", "quarter-pipe", "spine", "bumpers"],
    services: ["spot-check", "boards"], rides: ["skateboard", "bmx", "pogo"],
    look: "concrete bowl park, painted coping" },
  { id: "gauntlet", name: "The Gauntlet", route: "THE GAUNTLET", center: [60, 340], size: [300, 260], unlockChapter: 5,
    surfaces: ["stadium", "ramp-tower", "crosses", "landing-pit"],
    services: ["boards", "photo-studio"], rides: ["skateboard", "parkour", "wheelchair"],
    look: "stadium stunt tower, crowd, floodlights" },
  { id: "blind-side", name: "Blind Side Rooftops", route: "BLIND SIDE", center: [320, 260], size: [280, 240], unlockChapter: 4,
    surfaces: ["rooftops", "wall-run", "gaps", "fire-escapes"],
    services: ["parkour-route", "photo-studio"], rides: ["parkour", "skateboard"],
    look: "connected rooftops, billboards, drop zones" },
  { id: "split-decision", name: "Split Decision Yards", route: "SPLIT DECISION", center: [-60, -360], size: [320, 220], unlockChapter: 3,
    surfaces: ["industrial", "containers", "loading-docks", "rail-yard"],
    services: ["garage", "shop", "vehicle-yard"], rides: ["roadster", "motorcycle", "bicycle"],
    look: "industrial yards, containers, parked cars to own or jack" },
  { id: "last-call", name: "Last Call Strip", route: "LAST CALL", center: [380, 60], size: [200, 300], unlockChapter: 4,
    surfaces: ["strip", "club-fronts", "alleys", "valet-loop"],
    services: ["shop", "sponsor", "boards"], rides: ["skateboard", "wheelchair", "roadster"],
    look: "neon club strip, valet cars, crowds" },
  { id: "moon-site", name: "Moon Exhibition Site", route: null, center: [0, 900], size: [260, 260], unlockChapter: 6,
    surfaces: ["regolith", "rim", "lander", "rover-track"], gravity: "moon",
    services: ["boards", "photo-studio"], rides: ["skateboard", "parkour", "pogo"],
    look: "separate travel site, earthrise, low gravity" },
];

// District graph edges: how you actually travel between areas on foot,
// board or vehicle. Weights are road meters. Dijkstra route below.
export const DISTRICT_LINKS = [
  ["trauma-row", "switchback", 380], ["trauma-row", "icu-express", 360],
  ["trauma-row", "pinball", 390], ["trauma-row", "split-decision", 380],
  ["trauma-row", "last-call", 400], ["switchback", "pinball", 380],
  ["pinball", "gauntlet", 380], ["gauntlet", "blind-side", 290],
  ["blind-side", "last-call", 210], ["last-call", "icu-express", 160],
  ["icu-express", "split-decision", 520], ["split-decision", "switchback", 340],
  ["gauntlet", "moon-site", 600], // exhibition shuttle, chapter 6
];

export function districtAt(x, z) {
  for (const d of DISTRICTS) {
    if (Math.abs(x - d.center[0]) <= d.size[0] / 2 &&
        Math.abs(z - d.center[1]) <= d.size[1] / 2) return d.id;
  }
  return null; // between districts: streets, still free roam
}

export function routeDistricts(fromId, toId) {
  // Dijkstra over DISTRICT_LINKS (yuka graph/search pattern).
  const dist = new Map([[fromId, 0]]), prev = new Map(), open = new Set([fromId]);
  while (open.size) {
    let cur = null, best = Infinity;
    for (const id of open) if (dist.get(id) < best) { best = dist.get(id); cur = id; }
    if (cur === toId) break;
    open.delete(cur);
    for (const [a, b, w] of DISTRICT_LINKS) {
      const next = a === cur ? b : b === cur ? a : null;
      if (!next) continue;
      const nd = best + w;
      if (nd < (dist.get(next) ?? Infinity)) { dist.set(next, nd); prev.set(next, cur); open.add(next); }
    }
  }
  if (!dist.has(toId)) return { ok: false, errs: ["no route " + fromId + " to " + toId] };
  const path = [toId];
  while (path[0] !== fromId) path.unshift(prev.get(path[0]));
  return { ok: true, path, meters: dist.get(toId) };
}

// All 21 story missions placed in the world: marker you travel to,
// objective steps, RPG reward. Chapter/mission ids match story.js exact.
export const MISSION_MARKERS = [
  // ch1 First Bill, Trauma Row
  ["meet-13", 1, "trauma-row", [12, -30], "meet", { respect: 5 }],
  ["first-bail", 1, "trauma-row", [0, -55], "bail", { xp: 10 }],
  ["first-bill", 1, "trauma-row", [24, -80], "bill", { xp: 15 }],
  // ch2 Spots and Sponsors, hills/bowl/strip
  ["spot-check", 2, "switchback", [-320, -160], "spot", { style: 1 }],
  ["film-a-line", 2, "pinball", [-300, 220], "film", { style: 1, xp: 20 }],
  ["sponsor-offer", 2, "last-call", [380, 40], "meet", { respect: 10 }],
  // ch3 Garage, yards/highway
  ["first-car", 3, "split-decision", [-60, -340], "vehicle", { vehicleSkill: 1 }],
  ["garage-cash", 3, "split-decision", [-90, -380], "bill", { xp: 20 }],
  ["windshield-test", 3, "icu-express", [340, -60], "vehicle", { vehicleSkill: 1 }],
  // ch4 Rooftops, Blind Side
  ["wall-run", 4, "blind-side", [300, 240], "parkour", { parkour: 1 }],
  ["roof-gap", 4, "blind-side", [340, 280], "parkour", { parkour: 1 }],
  ["kick-the-rival-crew", 4, "blind-side", [320, 300], "combat", { respect: 10 }],
  // ch5 Thirteen Turns, Gauntlet/strip
  ["callout", 5, "last-call", [390, 90], "meet", { heat: 5 }],
  ["head-to-head-board", 5, "gauntlet", [60, 320], "board", { xp: 30 }],
  ["promo-choice", 5, "last-call", [370, 20], "meet", { respect: 5 }],
  // ch6 Moon Exhibition
  ["moon-bail", 6, "moon-site", [0, 880], "bail", { xp: 30 }],
  ["zero-g-bail", 6, "moon-site", [40, 920], "bail", { xp: 30 }],
  ["big-bill-attempt", 6, "moon-site", [-40, 920], "bill", { xp: 40 }],
  // ch7 Hall of Meat Final, Gauntlet
  ["final-run", 7, "gauntlet", [60, 360], "bail", { xp: 50 }],
  ["beat-the-board", 7, "gauntlet", [90, 340], "board", { xp: 50 }],
  ["settle-the-bill", 7, "trauma-row", [24, -80], "meet", { respect: 20 }],
].map(([id, chapter, district, at, kind, reward]) =>
  ({ id, chapter, district, at, kind, reward, markerRadiusM: 6 }));

// Repeatable side activities in every district so free roam always has
// something to go do (Skate spot challenges + GTA side jobs shape).
export const SIDE_ACTIVITIES = DISTRICTS.flatMap(d => [
  { id: d.id + "-spot", district: d.id, kind: "spot-check", repeatable: true, tiers: [1, 2, 3] },
  { id: d.id + "-bail", district: d.id, kind: "bail-challenge", repeatable: true, tiers: [1, 2, 3] },
  { id: d.id + "-photo", district: d.id, kind: "photo-spot", repeatable: true, tiers: [1] },
]);

export function createWorldState() {
  return { schema: 1, visited: ["trauma-row"], activeMission: null,
    missionStep: 0, completed: [], fastTravelUnlocked: ["trauma-row"] };
}

export function availableMissions(state, chapter) {
  return MISSION_MARKERS.filter(m => m.chapter === chapter &&
    !state.completed.includes(m.id));
}

// GTA shape: walk into the marker to start, objective steps in order,
// abandon/fail returns to free roam with marker still there, complete
// pays RPG reward and unlocks the district for fast travel.
export function startMission(state, missionId, playerAt) {
  const m = MISSION_MARKERS.find(v => v.id === missionId);
  if (!m) return { ok: false, errs: ["unknown mission " + missionId] };
  if (state.completed.includes(missionId)) return { ok: false, errs: ["already completed"] };
  const d = Math.hypot(playerAt[0] - m.at[0], playerAt[1] - m.at[1]);
  if (d > m.markerRadiusM) return { ok: false, errs: ["go to marker, " + Math.round(d) + "m away"], distanceM: d };
  state.activeMission = missionId; state.missionStep = 0;
  if (!state.visited.includes(m.district)) state.visited.push(m.district);
  return { ok: true, mission: m };
}

export function completeMission(state, missionId) {
  if (state.activeMission !== missionId) return { ok: false, errs: ["not active"] };
  const m = MISSION_MARKERS.find(v => v.id === missionId);
  state.activeMission = null; state.completed.push(missionId);
  if (!state.fastTravelUnlocked.includes(m.district)) state.fastTravelUnlocked.push(m.district);
  return { ok: true, reward: m.reward };
}

export function abandonMission(state) {
  const was = state.activeMission; state.activeMission = null; state.missionStep = 0;
  return { ok: true, abandoned: was, backToFreeRoam: true };
}

// Fast travel GTA/Skate shape: only places already visited, never into
// an active mission, small cash/time cost, arrives at district spawn.
export function fastTravel(state, districtId) {
  const d = DISTRICTS.find(v => v.id === districtId);
  if (!d) return { ok: false, errs: ["unknown district"] };
  if (state.activeMission) return { ok: false, errs: ["finish or abandon mission first"] };
  if (!state.fastTravelUnlocked.includes(districtId))
    return { ok: false, errs: ["not visited yet, travel there first"] };
  return { ok: true, arriveAt: d.center, district: districtId, costCash: 25 };
}

// Minimap/compass blip: bearing + distance, edge-clamped like GTA radar.
export function markerBlip(playerAt, playerYawDeg, markerAt, radarRadiusM = 120) {
  const dx = markerAt[0] - playerAt[0], dz = markerAt[1] - playerAt[1];
  const distanceM = Math.hypot(dx, dz);
  const bearingDeg = (Math.atan2(dx, -dz) * 180 / Math.PI + 360) % 360;
  const rel = ((bearingDeg - playerYawDeg + 540) % 360) - 180;
  const clamped = Math.min(distanceM, radarRadiusM) / radarRadiusM;
  return { distanceM, bearingDeg, relativeDeg: rel,
    radar: [Math.sin(rel * Math.PI / 180) * clamped, -Math.cos(rel * Math.PI / 180) * clamped],
    onEdge: distanceM > radarRadiusM };
}

// ---- Retail menu standard (owner: previews, no obscure, no terminal) ----
// Layout contract every menu screen must pass before showing:
// character/set preview owns the big side of the screen, panel is a
// side rail, backdrop stays see-through enough to read the game,
// stats are bars, text is short labels. No full-screen opaque dumps.
export const MENU_RULES = {
  previewMinScreenShare: 0.45,   // preview of rider/set/vehicle
  panelMaxScreenShare: 0.38,     // side rail, never the whole screen
  backdropMaxAlpha: 0.55,        // game stays visible behind menu
  maxTextLinesPerPanel: 12,
  maxCharsPerLine: 42,
  minFontPx: 13,
  previewRequired: ["rider", "outfit-set", "deck", "vehicle", "arena"],
  banned: ["full-screen-opaque", "monospace-terminal", "text-dump",
           "square-crop-alpha", "no-preview-list"],
};

export function validateMenuLayout(layout) {
  // layout: {previewShare, panelShare, backdropAlpha, textLines,
  //          longestLineChars, minFontPx, hasPreview, previewKind,
  //          monospace, squareCrop}
  const errs = [];
  if (layout.previewShare < MENU_RULES.previewMinScreenShare)
    errs.push("preview too small " + layout.previewShare + " < " + MENU_RULES.previewMinScreenShare);
  if (layout.panelShare > MENU_RULES.panelMaxScreenShare)
    errs.push("panel obscures screen " + layout.panelShare + " > " + MENU_RULES.panelMaxScreenShare);
  if (layout.backdropAlpha > MENU_RULES.backdropMaxAlpha)
    errs.push("backdrop too opaque " + layout.backdropAlpha);
  if (layout.textLines > MENU_RULES.maxTextLinesPerPanel)
    errs.push("text dump " + layout.textLines + " lines");
  if (layout.longestLineChars > MENU_RULES.maxCharsPerLine)
    errs.push("line too long " + layout.longestLineChars);
  if (layout.minFontPx < MENU_RULES.minFontPx) errs.push("font too small");
  if (!layout.hasPreview) errs.push("no preview of what is being picked");
  if (layout.hasPreview && !MENU_RULES.previewRequired.includes(layout.previewKind))
    errs.push("preview kind not a real set/rider/vehicle preview");
  if (layout.monospace) errs.push("terminal monospace banned");
  if (layout.squareCrop) errs.push("square crop banned, clean alpha only");
  return { ok: errs.length === 0, errs };
}

// Canonical retail layouts Savi builds to: preview right/center big,
// rail left, tabs top with icon+label, stat bars under preview.
export const MENU_LAYOUTS = {
  customization: { previewShare: 0.58, panelShare: 0.34, backdropAlpha: 0.35,
    textLines: 9, longestLineChars: 34, minFontPx: 14, hasPreview: true,
    previewKind: "outfit-set", monospace: false, squareCrop: false,
    tabs: ["Rider", "Outfit", "Deck", "Stats"], statBars: true },
  shop: { previewShare: 0.55, panelShare: 0.36, backdropAlpha: 0.4,
    textLines: 10, longestLineChars: 36, minFontPx: 14, hasPreview: true,
    previewKind: "deck", monospace: false, squareCrop: false,
    tabs: ["Decks", "Jerseys", "Paint", "Cards"], statBars: false },
  garage: { previewShare: 0.62, panelShare: 0.32, backdropAlpha: 0.3,
    textLines: 8, longestLineChars: 32, minFontPx: 14, hasPreview: true,
    previewKind: "vehicle", monospace: false, squareCrop: false,
    tabs: ["Owned", "Paint", "Decals"], statBars: true },
  worldMap: { previewShare: 0.66, panelShare: 0.3, backdropAlpha: 0.45,
    textLines: 7, longestLineChars: 30, minFontPx: 13, hasPreview: true,
    previewKind: "arena", monospace: false, squareCrop: false,
    tabs: ["Map", "Missions", "Boards"], statBars: false },
  story: { previewShare: 0.52, panelShare: 0.37, backdropAlpha: 0.4,
    textLines: 11, longestLineChars: 38, minFontPx: 13, hasPreview: true,
    previewKind: "rider", monospace: false, squareCrop: false,
    tabs: ["Chapter", "Missions", "Rival"], statBars: true },
};
