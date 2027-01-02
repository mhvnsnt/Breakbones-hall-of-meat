// Breakbones characters/clothing/environment registry + customization schema.
// Owner Jan 1 2027 20:07 CST: 13 jersey character, how many characters,
// saved not deleted, more characters/customization/environment/textures/
// buildings, GTA6-level look target. Signed Muse Fringe.
// Builds on src/shop/shop.mjs slots/catalog, does not replace it.

export const CHARACTERS = [
  { id:"spawn-rider-13", name:"Spawn Rider (#13 kit)", where:"spawn/game/kit.json + spawn/game/you.yml",
    kind:"spawn-avatar", saved:true, neverDelete:true,
    outfit:{ legs:"Track", top:"Podium", gloves:true, shoes:"sneaker",
      marks:["race number 13 back","rescue cross chest","MARSNETWORK9335 back","BANNON back"] } },
  { id:"laura", name:"Laura Matsuda", where:"public/models/laura_matsuda.glb",
    kind:"glb", bytes:5805772, joints:200, meshes:12, textures:17, saved:true, neverDelete:true,
    sha256:"805477787665614fae6ea6cced29e2255073452ab682893ab575a54e5c210a25" },
  { id:"karlach", name:"Karlach Mama K", where:"public/models/karlach.glb",
    kind:"glb", bytes:22278668, joints:180, meshes:10, textures:26, saved:true, neverDelete:true,
    sha256:"8479c644f98c2543c49db690046188f17ab2dfbb18dd5eddee2c9977bcb67220" },
];
// Removed by owner order Dec 14 2026, never re-add: Day of the Dead Baker.
export const REMOVED_NEVER_READD = ["day-of-the-dead-baker"];

// Customization slots: outfit/jersey/deck/paint core + shop slots.
export const SLOTS = ["character","outfit","jersey","deck","paintJob",
  "hairstyle","hairColor","skin","face","shirt","pants","shoes","gloves",
  "wheels","decal","tradingCard","emote","trail"];
export const DEFAULT_LOADOUT = { character:"spawn-rider-13", outfit:"podium-13-kit",
  jersey:"jersey-13", deck:"deck-01", paintJob:"paint-01" };

// Environment PBR sets vendored CC0 (ambientCG), 1K JPG, NormalGL for three.js.
export const ENV_MATERIALS = [
  { id:"asphalt010", use:"roads/runway", maps:["Color","Roughness","NormalGL"],
    path:"bases/characters-env/ambientcg/Asphalt010_1K-JPG_", license:"CC0-1.0" },
  { id:"concrete034", use:"plaza/rooftop/walls", maps:["Color","Roughness","NormalGL"],
    path:"bases/characters-env/ambientcg/Concrete034_1K-JPG_", license:"CC0-1.0" },
];
// Character base vendored CC0 assets only (MPFB2 code is GPL, not vendored).
export const CHARACTER_BASE = { name:"MPFB2/MakeHuman CC0 assets",
  path:"bases/characters-env/mpfb2-cc0/", files:["base.obj","rig.game_engine.json","rig.mixamo.json"],
  license:"CC0-1.0 assets; GPL code not vendored, build-time tool only" };

export function validateLoadout(l = DEFAULT_LOADOUT) {
  const errs = [];
  for (const k of Object.keys(l)) if (!SLOTS.includes(k)) errs.push("bad slot " + k);
  if (!CHARACTERS.some(c => c.id === l.character)) errs.push("unknown character");
  if (REMOVED_NEVER_READD.includes(l.character)) errs.push("removed character");
  return { ok: errs.length === 0, errs };
}
export function registryCounts() {
  return { characters: CHARACTERS.length, glb: CHARACTERS.filter(c=>c.kind==="glb").length,
    spawnAvatars: CHARACTERS.filter(c=>c.kind==="spawn-avatar").length,
    slots: SLOTS.length, envMaterials: ENV_MATERIALS.length,
    allSaved: CHARACTERS.every(c=>c.saved && c.neverDelete) };
}
