// Gate: creator schema, slots, main lock, morph resolution. Muse Fringe.
import assert from "node:assert";
import fs from "node:fs";
import { MAIN_CHARACTER, MAX_CUSTOM_SLOTS, BODY_MORPHS, FACE_MORPHS,
  defaultCustom, validateCustom, makeRoster, addCustom, selectForStory,
  deleteCustom, resolveMorphs, creatorCounts } from "../creator.mjs";
let n = 0; const ok = (c,m) => { assert(c,m); n++; };

ok(MAIN_CHARACTER.id === "spawn-rider-13" && MAIN_CHARACTER.locked, "main #13 locked");
const r = makeRoster();
ok(r.selectedForStory === "spawn-rider-13", "story defaults main");
const c1 = defaultCustom("Rookie One");
c1.morphs = { noseWidth: 0.6, chinHeight: -0.4, "buildA-male": 1 };
c1.body.heightCm = 188;
ok(validateCustom(c1).ok, "custom validates");
ok(addCustom(r, c1).slot === 1, "slot 1");
ok(!addCustom(r, c1).ok, "duplicate name rejected");
const bad = defaultCustom("Bad"); bad.body.heightCm = 300;
ok(!validateCustom(bad).ok, "height range enforced");
const bad2 = defaultCustom("Bad2"); bad2.morphs = { nope: 2 };
ok(!validateCustom(bad2).ok, "unknown morph rejected");
ok(selectForStory(r, "Rookie One").ok && r.selectedForStory === "Rookie One", "story select custom");
ok(!deleteCustom(r, "spawn-rider-13").ok, "main never deleted");
for (let i = 2; i <= MAX_CUSTOM_SLOTS; i++)
  ok(addCustom(r, defaultCustom("Custom "+i)).ok, "fill slot "+i);
ok(!addCustom(r, defaultCustom("One Too Many")).ok, "slot cap enforced");
ok(deleteCustom(r, "Rookie One").ok && r.selectedForStory === "spawn-rider-13",
  "delete custom, story falls back main");
const files = resolveMorphs(c1);
ok(files.length === 3, "3 morph targets resolved");
ok(files.some(f => f.file === "nose-scale-horiz-incr.target" && f.weight === 0.6), "nose incr 0.6");
ok(files.some(f => f.file === "chin-height-decr.target" && f.weight === 0.4), "chin decr 0.4");
// Every morph file named in schema must exist vendored in repo bases.
const dir = new URL("../../../bases/character-creator/makehuman-targets/", import.meta.url);
let vendored = 0;
for (const m of [...BODY_MORPHS, ...FACE_MORPHS])
  for (const f of [m.file, m.min, m.max].filter(Boolean)) {
    ok(fs.existsSync(new URL(f, dir)), "vendored target "+f); vendored++;
  }
const counts = creatorCounts();
ok(counts.maxCustomSlots === 20 && counts.clothingLayers === 12, "counts");
console.log("PASS creator gate", n, "checks;", vendored, "vendored target files;", JSON.stringify(counts));
