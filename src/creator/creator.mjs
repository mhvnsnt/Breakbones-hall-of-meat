// Breakbones custom character creator. Owner Jan 1 2027 20:15 CST:
// Spawn Rider #13 is main character; players make own custom character
// for story mode, multiple customs like WWE 2K; decomps wired, high
// industry standard, GTA6-level target. Signed Muse Fringe.
// Base: MakeHuman/MPFB CC0 assets already vendored (base.obj + rigs in
// bases/characters-env/mpfb2-cc0) + CC0 morph .target files vendored in
// bases/character-creator/. Morph = weighted vertex deltas on one fixed
// topology mesh, same method MakeHuman/WWE-style creators use: character
// is saved as slider values, mesh rebuilt deterministically, clothing
// fitted to same vertex indices follows automatically.
import { CHARACTERS, REMOVED_NEVER_READD } from "../customization/customization.mjs";

export const MAIN_CHARACTER = { id: "spawn-rider-13", name: "Spawn Rider #13",
  role: "main character", locked: true, neverDelete: true,
  note: "owner Jan 1 20:15 CST: that is our main character here" };
export const MAX_CUSTOM_SLOTS = 20; // WWE 2K-style multiple customs

// Body macro sliders -> vendored CC0 macro target files (weight 0..1).
export const BODY_MORPHS = [
  { id:"macro-caucasian-male", slider:"buildA-male", file:"caucasian-male-young.target" },
  { id:"macro-caucasian-female", slider:"buildA-female", file:"caucasian-female-young.target" },
  { id:"macro-african-male", slider:"buildB-male", file:"african-male-young.target" },
  { id:"macro-african-female", slider:"buildB-female", file:"african-female-young.target" },
  { id:"macro-asian-male", slider:"buildC-male", file:"asian-male-young.target" },
  { id:"macro-asian-female", slider:"buildC-female", file:"asian-female-young.target" },
  { id:"stomach-tone", slider:"stomachTone", min:"stomach-tone-decr.target", max:"stomach-tone-incr.target" },
  { id:"buttocks-volume", slider:"hips", min:"buttocks-volume-decr.target", max:"buttocks-volume-incr.target" },
];
// Face detail sliders, bipolar -1..1 -> decr/incr target pair.
export const FACE_MORPHS = [
  { id:"nose-width", slider:"noseWidth", min:"nose-scale-horiz-decr.target", max:"nose-scale-horiz-incr.target" },
  { id:"nose-bridge", slider:"noseBridge", min:"nose-width1-decr.target", max:"nose-width1-incr.target" },
  { id:"mouth-width", slider:"mouthWidth", min:"mouth-scale-horiz-decr.target", max:"mouth-scale-horiz-incr.target" },
  { id:"chin-width", slider:"chinWidth", min:"chin-width-decr.target", max:"chin-width-incr.target" },
  { id:"chin-height", slider:"chinHeight", min:"chin-height-decr.target", max:"chin-height-incr.target" },
  { id:"eye-size", slider:"eyeSize", min:"l-eye-scale-decr.target", max:"l-eye-scale-incr.target" },
];
// Scalar body sliders applied as rig/mesh scale factors (height etc).
export const BODY_SCALARS = [
  { id:"heightCm", min:140, max:210, def:175 },
  { id:"muscle", min:0, max:1, def:0.5 },
  { id:"weight", min:0, max:1, def:0.5 },
  { id:"ageYears", min:18, max:80, def:25 },
];
// Clothing layers, innermost first; each layer is a fitted mesh/decal set
// on the same topology, free base + paid owner art from shop catalog.
export const CLOTHING_LAYERS = ["skin","underlayer","pants","shirt","jersey",
  "shoes","gloves","hairstyle","hairColor","decal","deck","paintJob"];
export const CREATOR_STEPS = ["body","face","hair","clothing layers",
  "decals (owner art)","name + save slot","story mode select"];

export function defaultCustom(name = "Custom 1") {
  return { schema: 1, kind: "custom", name,
    body: Object.fromEntries(BODY_SCALARS.map(s => [s.id, s.def])),
    morphs: {}, // slider -> weight, only non-zero stored
    layers: { skin:"skin-01", pants:"pants-01", shirt:"shirt-01",
      jersey:"jersey-13", shoes:"sneaker", hairstyle:"hair-01",
      hairColor:"#201510", deck:"deck-01", paintJob:"paint-01" },
    story: { chapter: 1, stats: { boneStrength:1, painTolerance:1, style:1, vehicleSkill:1 } },
    createdWith: "breakbones-creator-v1" };
}
const clamp = (v,a,b) => Math.min(b, Math.max(a, v));
export function validateCustom(c) {
  const errs = [];
  if (!c || c.kind !== "custom") errs.push("not a custom character");
  if (!c?.name?.trim()) errs.push("name required");
  if (REMOVED_NEVER_READD.includes(c?.name?.toLowerCase().replaceAll(" ","-")))
    errs.push("removed character name");
  for (const s of BODY_SCALARS) {
    const v = c?.body?.[s.id];
    if (typeof v !== "number" || v < s.min || v > s.max) errs.push(s.id+" out of range");
  }
  const known = new Set([...BODY_MORPHS, ...FACE_MORPHS].map(m => m.slider));
  for (const [k,v] of Object.entries(c?.morphs ?? {})) {
    if (!known.has(k)) errs.push("unknown morph "+k);
    if (typeof v !== "number" || v < -1 || v > 1) errs.push("morph "+k+" weight out of -1..1");
  }
  for (const k of Object.keys(c?.layers ?? {}))
    if (!CLOTHING_LAYERS.includes(k)) errs.push("bad layer "+k);
  return { ok: errs.length === 0, errs };
}
// Save-slot store: main character always slot 0 locked, customs 1..20.
export function makeRoster() {
  return { main: MAIN_CHARACTER.id, customs: [], selectedForStory: MAIN_CHARACTER.id };
}
export function addCustom(roster, custom) {
  const v = validateCustom(custom);
  if (!v.ok) return { ok:false, errs:v.errs };
  if (roster.customs.length >= MAX_CUSTOM_SLOTS)
    return { ok:false, errs:["custom slots full ("+MAX_CUSTOM_SLOTS+")"] };
  if (roster.customs.some(c => c.name === custom.name))
    return { ok:false, errs:["duplicate custom name"] };
  roster.customs.push(structuredClone(custom));
  return { ok:true, slot: roster.customs.length };
}
export function selectForStory(roster, idOrName) {
  if (idOrName === MAIN_CHARACTER.id) { roster.selectedForStory = idOrName; return { ok:true }; }
  const c = roster.customs.find(c => c.name === idOrName);
  if (!c) return { ok:false, errs:["no such character"] };
  roster.selectedForStory = c.name; return { ok:true };
}
export function deleteCustom(roster, name) {
  if (name === MAIN_CHARACTER.id || name === MAIN_CHARACTER.name)
    return { ok:false, errs:["main character Spawn Rider #13 is locked, never deleted"] };
  const i = roster.customs.findIndex(c => c.name === name);
  if (i < 0) return { ok:false, errs:["no such custom"] };
  roster.customs.splice(i,1);
  if (roster.selectedForStory === name) roster.selectedForStory = MAIN_CHARACTER.id;
  return { ok:true };
}
// Morph weight resolution: bipolar slider -> {file, weight} target list.
export function resolveMorphs(custom) {
  const out = [];
  for (const m of [...BODY_MORPHS, ...FACE_MORPHS]) {
    const w = clamp(custom.morphs?.[m.slider] ?? 0, -1, 1);
    if (w === 0) continue;
    if (m.file) out.push({ file:m.file, weight:Math.abs(w) });
    else out.push({ file: w > 0 ? m.max : m.min, weight: Math.abs(w) });
  }
  return out;
}
export function creatorCounts() {
  return { main: MAIN_CHARACTER.id, registryCharacters: CHARACTERS.length,
    maxCustomSlots: MAX_CUSTOM_SLOTS, bodyMorphs: BODY_MORPHS.length,
    faceMorphs: FACE_MORPHS.length, bodyScalars: BODY_SCALARS.length,
    clothingLayers: CLOTHING_LAYERS.length, steps: CREATOR_STEPS.length };
}
