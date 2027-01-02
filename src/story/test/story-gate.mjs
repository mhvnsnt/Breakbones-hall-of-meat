import { CHAPTERS, ENDINGS, STORY_LEAD, createStory, addBill, payDebt,
  completeMission, applyChoice, advanceChapter, resolveEnding, storyCounts }
  from "../story.mjs";
let pass = 0; const ok = (c,m) => { if(!c) throw new Error(m); pass++; };
ok(STORY_LEAD.defaultName === "Spawn Rider #13", "13 default");
ok(storyCounts().chapters === 7 && storyCounts().missions === 21, "7 chapters 21 missions");
ok(ENDINGS.length === 5, "5 endings");
let s = createStory("My Custom"); ok(s.isCustom && s.protagonist === "My Custom", "custom lead");
ok(createStory().isCustom === false, "default 13 lead");
ok(addBill(s, 60150).ok && s.debt === 60150 && s.careerCash === 6015, "bill debt + 10% cash");
ok(payDebt(s, 6015).ok && s.debt === 54135, "pay debt");
ok(!advanceChapter(s).ok, "cannot advance incomplete");
for (const ch of CHAPTERS) {
  for (const m of ch.missions) ok(completeMission(s,m).ok, "mission "+m);
  ok(applyChoice(s, ch.choice.id, ch.choice.options[0]).ok, "choice "+ch.choice.id);
  ok(advanceChapter(s).ok, "advance "+ch.n);
}
ok(s.chapter === 8, "finished");
s.champion = true; s.debt = 0;
ok(resolveEnding(s).id === "hall-of-meat-legend", "legend ending");
let h = createStory("Heel"); applyChoice(h,"thirteen","heat"); h.champion = true;
ok(resolveEnding(h).id === "heel-champion" && h.rivalry13 === 30, "heel ending rivalry");
let b = createStory("Broke"); addBill(b, 1000000);
ok(resolveEnding(b).id === "big-bill", "big bill ending");
ok(!applyChoice(s,"nope","x").ok && !completeMission(s,"nope").ok, "bad inputs rejected");
console.log("story gate PASS", pass, "checks", JSON.stringify(storyCounts()));
