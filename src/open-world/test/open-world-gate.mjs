import assert from "node:assert";
import { DISTRICTS, DISTRICT_LINKS, MISSION_MARKERS, SIDE_ACTIVITIES,
  MENU_LAYOUTS, districtAt, routeDistricts, createWorldState,
  availableMissions, startMission, completeMission, abandonMission,
  fastTravel, markerBlip, validateMenuLayout } from "../openWorld.mjs";
let n = 0; const ok = (c, m) => { assert.ok(c, m); n++; };

ok(DISTRICTS.length === 9, "9 districts incl moon");
ok(new Set(DISTRICTS.map(d => d.id)).size === 9, "unique districts");
ok(DISTRICTS.every(d => d.surfaces.length >= 3 && d.look), "each district own surfaces/look");
ok(districtAt(0, 0) === "trauma-row", "districtAt trauma");
ok(districtAt(340, -60) === "icu-express", "districtAt highway");
ok(districtAt(10000, 10000) === null, "outside is streets");
const r = routeDistricts("trauma-row", "blind-side");
ok(r.ok && r.path[0] === "trauma-row" && r.path.at(-1) === "blind-side", "route path");
ok(r.meters > 0 && r.meters < 1200, "route meters sane " + r.meters);
ok(routeDistricts("trauma-row", "moon-site").ok, "moon reachable ch6 shuttle");
ok(DISTRICT_LINKS.length >= 12, "district graph connected");
ok(MISSION_MARKERS.length === 21, "21 story missions placed");
ok(new Set(MISSION_MARKERS.map(m => m.id)).size === 21, "unique missions");
ok(MISSION_MARKERS.every(m => DISTRICTS.some(d => d.id === m.district)), "missions in real districts");
ok(new Set(MISSION_MARKERS.map(m => m.district)).size >= 7, "missions spread 7+ districts, not same level");
ok(SIDE_ACTIVITIES.length === 27, "27 side activities");
const s = createWorldState();
ok(availableMissions(s, 1).length === 3, "ch1 three missions");
ok(!startMission(s, "meet-13", [500, 500]).ok, "must go to marker");
ok(startMission(s, "meet-13", [12, -30]).ok, "marker start");
ok(!fastTravel(s, "trauma-row").ok, "no fast travel mid mission");
const c = completeMission(s, "meet-13");
ok(c.ok && c.reward.respect === 5, "complete pays RPG reward");
ok(!startMission(s, "meet-13", [12, -30]).ok, "no replay completed story mission");
ok(!fastTravel(s, "gauntlet").ok, "fast travel visited only");
ok(fastTravel(s, "trauma-row").ok, "fast travel visited ok");
startMission(s, "first-bail", [0, -55]);
ok(abandonMission(s).backToFreeRoam, "abandon back to free roam");
const b = markerBlip([0, 0], 0, [0, -300]);
ok(Math.round(b.distanceM) === 300 && b.onEdge, "blip distance edge clamp");
ok(Math.abs(b.relativeDeg) < 1, "blip ahead bearing");
for (const [name, layout] of Object.entries(MENU_LAYOUTS))
  ok(validateMenuLayout(layout).ok, "menu layout retail " + name);
const dump = validateMenuLayout({ previewShare: 0, panelShare: 1, backdropAlpha: 0.95,
  textLines: 40, longestLineChars: 90, minFontPx: 10, hasPreview: false,
  monospace: true, squareCrop: true });
ok(!dump.ok && dump.errs.length >= 7, "terminal text dump rejected " + dump.errs.length);
console.log("PASS", n, "checks; route trauma->blind-side", r.path.join(">"), r.meters + "m");
