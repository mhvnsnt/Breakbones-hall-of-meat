import * as S from '../statsCombat.mjs';
let n=0; const ok=(c,m)=>{n++; if(!c) throw new Error('FAIL '+m);};
ok(Object.keys(S.TREES).length===8,'8 trees');
ok(Object.keys(S.PERKS).length===40,'40 perks');
for(const t of Object.values(S.TREES)) ok(t.perks.length===5,t.name+' 5 perks');
const c=S.newCharacter('Test');
ok(c.skills.skate.level===15,'start 15');
let r; for(let i=0;i<200;i++) r=S.gainUse(c,'skate','ollie',10);
ok(c.skills.skate.level>30,'use levels skate '+c.skills.skate.level);
ok(c.level>1&&c.perkPoints>0,'char level + perk points '+c.level+'/'+c.perkPoints);
try{S.gainUse(c,'skate','drive',10); ok(false,'wrong action rejected')}catch{ok(true,'wrong action rejected')}
ok(S.levelUpChoice(c,'body')===110,'attr +10');
// perk gating
const c2=S.newCharacter(); c2.perkPoints=5;
ok(!S.canTakePerk(c2,'pop').ok,'pop blocked low skill/prereq');
c2.skills.skate.level=40; S.takePerk(c2,'push-power'); S.takePerk(c2,'pop');
ok(c2.perks.pop===1&&c2.perkPoints===3,'perk taken, point spent');
// legendary
const c3=S.newCharacter(); c3.skills.body.level=100; c3.perks['bone-density']=3; c3.perks['pain-tolerance']=2;
const leg=S.makeLegendary(c3,'body'); ok(leg.refund===5&&c3.skills.body.level===15,'legendary refund/reset');
// combat
const f=S.newCharacter(); f.perkPoints=3; f.skills.combat.level=70;
ok(S.resolveHit(f,'flyingJudoKick',{target:'civilian'}).achievement==='Bruce Lee','Bruce Lee on person');
ok(S.resolveHit(f,'flyingJudoKick',{target:'wall'}).achievement===null,'no Bruce Lee on wall');
ok(S.resolveHit(f,'skateboardSwing',{}).hit===false,'board swing needs board');
ok(S.resolveHit(f,'skateboardSwing',{held:'skateboard-in-hand'}).hit,'board swing hits');
ok(S.resolveHit(f,'scooterKick',{vehicle:'scooter',speedKmh:25}).hit,'scooter kick');
ok(S.resolveHit(f,'bikeKick',{vehicle:'bicycle',speedKmh:20}).hit,'bike kick');
ok(S.resolveHit(f,'motorcycleKick',{vehicle:'motorcycle',speedKmh:40}).hit,'motorcycle kick');
ok(S.resolveHit(f,'motorcycleKick',{vehicle:'motorcycle',speedKmh:120}).hit===false,'too fast no clean kick');
ok(S.resolveHit(f,'carDoorHit',{vehicle:'car',door:'closed'}).hit===false,'door hit needs open');
ok(S.resolveHit(f,'carDoorHit',{vehicle:'car',door:'open',speedKmh:15}).hit,'car door hit');
ok(S.resolveHit(f,'kickDoorOut',{vehicle:'car',door:'none'}).hit,'kick out no door');
ok(S.resolveHit(f,'kickDoorOut',{vehicle:'car',door:'closed'}).hit===false,'kick out blocked closed door');
ok(S.resolveHit(f,'grappleThrow',{}).paired===true,'grapple paired');
ok(f.skills.combat.level>15,'combat xp by use');
// paired gate
ok(S.pairedGatePass({handMedianMm:20,handWorstMm:50,penetrationFramesOver10mm:0,facingDot:0.99,footSlideMm:5,endSyncMm:10,endSyncDeg:2}),'paired gate pass');
ok(!S.pairedGatePass({handMedianMm:20,handWorstMm:50,penetrationFramesOver10mm:3,facingDot:0.99,footSlideMm:5,endSyncMm:10,endSyncDeg:2}),'penetration fails gate');
console.log(`PASS ${n} checks, trees=${Object.keys(S.TREES).length} perks=${Object.keys(S.PERKS).length} moves=${Object.keys(S.MOVES).length}`);
