// Breakbones story mode. Owner Jan 1 2027 20:17 CST: story follows the
// custom character, Skate career way + WWE 2K MyRISE way. Spawn Rider
// #13 is main character / default, in story he is mentor then rival.
// Signed Muse Fringe.
export const STORY_LEAD = { defaultId: "spawn-rider-13",
  defaultName: "Spawn Rider #13", protagonist: "player custom character",
  rider13Role: "mentor chapters 1-4, rival chapters 5-7, ally or beaten in endings" };
export const CHAPTERS = [
 { n:1, id:"first-bill", title:"First Bill", focus:"custom arrives, #13 mentors first bail, first hospital bill is debt",
   missions:["meet-13","first-bail","first-bill"], choice:{ id:"pay-or-ride", options:["pay-down","ride-in-debt"] } },
 { n:2, id:"spots-and-sponsors", title:"Spots and Sponsors", focus:"Skate career: spots, filming, sponsor offers, style stats",
   missions:["spot-check","film-a-line","sponsor-offer"], choice:{ id:"sponsor", options:["local-shop","big-brand","stay-independent"] } },
 { n:3, id:"garage", title:"Garage", focus:"own vehicles vs steal, Grand Theft Auto achievement beat, vehicle skill",
   missions:["first-car","garage-cash","windshield-test"], choice:{ id:"car", options:["buy-yours","jack-theirs"] } },
 { n:4, id:"rooftops", title:"Rooftops", focus:"parkour free roam, Mirror's Edge routes, Bruce Lee flying kick beat",
   missions:["wall-run","roof-gap","kick-the-rival-crew"], choice:{ id:"crew", options:["ride-with-crew","solo"] } },
 { n:5, id:"thirteen-turns", title:"Thirteen Turns", focus:"#13 rivalry ignites, respect vs heat choices, MyRISE-style promos/interviews",
   missions:["callout","head-to-head-board","promo-choice"], choice:{ id:"thirteen", options:["respect","heat"] } },
 { n:6, id:"moon-exhibition", title:"Moon Exhibition", focus:"moon/zero-g/Mars gravity exhibition, Big Bill chase",
   missions:["moon-bail","zero-g-bail","big-bill-attempt"], choice:{ id:"risk", options:["safe-score","full-send"] } },
 { n:7, id:"hall-of-meat-final", title:"Hall of Meat Final", focus:"overall umbrella board final vs #13, debt settled, ending",
   missions:["final-run","beat-the-board","settle-the-bill"], choice:{ id:"final", options:["champion","legend-or-bust"] } },
];
export const ENDINGS = [
 { id:"hall-of-meat-legend", when:"champion + debt cleared + respect", title:"Hall of Meat Legend" },
 { id:"respect-earned", when:"champion + respect, debt remains", title:"Respect Earned, #13 ally" },
 { id:"heel-champion", when:"champion + heat", title:"Heel Champion, #13 beaten rival" },
 { id:"big-bill", when:"debt at max, not champion", title:"Big Bill, hospital owns you" },
 { id:"still-riding", when:"finished, none of above", title:"Still Riding, free roam continues" },
];
export function createStory(customName = "Spawn Rider #13") {
  return { schema:1, protagonist: customName, isCustom: customName !== STORY_LEAD.defaultName,
    chapter:1, completedMissions:[], choices:{}, debt:0, paid:0, careerCash:0,
    rivalry13:0, respect13:50, heat:0, champion:false,
    stats:{ boneStrength:1, painTolerance:1, style:1, vehicleSkill:1, parkour:1 } };
}
export function addBill(s, amount) { // hospital bill becomes career debt, 10% garage cash rule kept
  if (!(amount > 0)) return { ok:false, errs:["bill must be positive"] };
  s.debt += amount; s.careerCash += Math.round(amount * 0.10); return { ok:true, debt:s.debt };
}
export function payDebt(s, amount) {
  const pay = Math.min(amount, s.debt, s.careerCash);
  if (pay <= 0) return { ok:false, errs:["nothing payable"] };
  s.debt -= pay; s.paid += pay; s.careerCash -= pay; return { ok:true, paid:pay, debt:s.debt };
}
export function completeMission(s, missionId) {
  const ch = CHAPTERS.find(c => c.n === s.chapter);
  if (!ch) return { ok:false, errs:["story finished"] };
  if (!ch.missions.includes(missionId)) return { ok:false, errs:["mission not in chapter "+s.chapter] };
  if (!s.completedMissions.includes(missionId)) s.completedMissions.push(missionId);
  const done = ch.missions.every(m => s.completedMissions.includes(m));
  return { ok:true, chapterComplete: done && !!s.choices[ch.choice.id] };
}
export function applyChoice(s, choiceId, option) {
  const ch = CHAPTERS.find(c => c.choice.id === choiceId);
  if (!ch) return { ok:false, errs:["unknown choice"] };
  if (!ch.choice.options.includes(option)) return { ok:false, errs:["bad option"] };
  s.choices[choiceId] = option;
  if (option === "respect") { s.respect13 += 25; s.rivalry13 += 10; }
  if (option === "heat") { s.heat += 25; s.respect13 -= 25; s.rivalry13 += 30; }
  if (option === "full-send") s.heat += 10;
  if (option === "champion") s.champion = true;
  return { ok:true };
}
export function advanceChapter(s) {
  const ch = CHAPTERS.find(c => c.n === s.chapter);
  if (!ch) return { ok:false, errs:["story finished"] };
  if (!ch.missions.every(m => s.completedMissions.includes(m)))
    return { ok:false, errs:["chapter missions incomplete"] };
  if (!s.choices[ch.choice.id]) return { ok:false, errs:["chapter choice required"] };
  s.chapter += 1; return { ok:true, chapter:s.chapter, finished:s.chapter > CHAPTERS.length };
}
export function resolveEnding(s) {
  if (s.champion && s.debt === 0 && s.respect13 >= 50) return ENDINGS[0];
  if (s.champion && s.respect13 >= 50) return ENDINGS[1];
  if (s.champion) return ENDINGS[2];
  if (s.debt >= 1000000) return ENDINGS[3];
  return ENDINGS[4];
}
export function storyCounts() { return { chapters:CHAPTERS.length,
  missions:CHAPTERS.reduce((a,c)=>a+c.missions.length,0),
  choices:CHAPTERS.length, endings:ENDINGS.length }; }
