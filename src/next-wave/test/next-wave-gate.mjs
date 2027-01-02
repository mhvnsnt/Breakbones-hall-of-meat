import {twoBoneIK,fabrik,footPlantIK,handToHandleIK,occupiedJack,
 pairedThrowAudit,pairedThrowSample,CHAPTER2,chapter2Progress,sponsorChoice,
 cameraFrustumPlanes,sphereVisibleReal,lodByCamera,cityLots,renderingPlan,dist}
 from '../nextWave.mjs';
let n=0; const ok=(c,m)=>{n++;if(!c)throw new Error(m)};
// IK
let s=twoBoneIK([0,1.4,0],[0.4,1.1,0.2],0.30,0.28); ok(s.errorM<0.001,'two-bone reaches');
ok(Math.abs(s.upperLen-0.30)<0.001&&Math.abs(s.lowerLen-0.28)<0.001,'segment lengths kept');
let far=twoBoneIK([0,0,0],[2,0,0],0.3,0.28); ok(!far.reachable&&far.errorM>1.4,'unreachable honest error');
let f=fabrik([[0,0,0],[0.3,0,0],[0.6,0,0]],[0.3,0.3],[0.4,0.3,0]);
ok(f.errorM<0.001,'fabrik reaches'); ok(dist(f.joints[0],[0,0,0])<1e-9,'fabrik root locked');
let foot=footPlantIK([0,0.84,0],[0.2,0,0.1]); ok(foot.locked&&foot.slideM===0,'foot plant locked');
let hand=handToHandleIK([0,1.35,0],[0.35,1.05,0.1]); ok(hand.grip,'hand grip within 30mm');
// occupied jack
let j=occupiedJack({witnesses:2}); ok(j.ok&&j.route==='occupied-jack','occupied jack ok');
ok(j.achievement==='Grand Theft Auto'&&j.heat===12,'achievement + witness heat');
ok(j.phases.some(p=>p.name==='pullDriverOut'),'pull driver phase');
ok(!occupiedJack({owned:true}).ok,'owned no jack');
ok(occupiedJack({occupied:false}).route==='parked-steal','parked separate');
ok(!occupiedJack({speedKmh:60}).ok,'too fast blocked');
ok(occupiedJack({locked:true}).phases[0].name==='windowSmash','locked window smash');
ok(occupiedJack({driver:'fight'}).driverAfter.includes('counterattack'),'driver fights back');
// paired throw
let a=pairedThrowAudit(); ok(a.gate.pass,'paired gate pass '+JSON.stringify(a.gate));
ok(a.contactSamples>=6,'contact samples');
ok(pairedThrowSample(0).contact===false&&pairedThrowSample(400).contact,'contact frame timing');
ok(pairedThrowSample(800).released,'release frame');
// story ch2
ok(CHAPTER2.missions.length===3,'ch2 3 missions');
let st={stats:{style:1},careerCash:0,respect13:50,heat:0};
let p=chapter2Progress(st,{spot:'bowl'}); ok(!p.complete&&p.spotsHit===1,'spot progress');
chapter2Progress(st,{spot:'rooftop-lip'}); chapter2Progress(st,{spot:'street-rail'});
p=chapter2Progress(st,{comboScore:160000,photoFreeze:true,style:3});
ok(p.complete,'ch2 complete when objectives done');
let low={stats:{style:1}}; ok(!chapter2Progress(low,{comboScore:160000}).done['film-a-line'],'film needs photo freeze');
let sp=sponsorChoice(st,'big-brand'); ok(sp.cash===90000&&st.heat===15,'big brand effect');
let st2={stats:{style:2},careerCash:0,respect13:50,heat:0};
ok(sponsorChoice(st2,'stay-independent').style===1&&st2.stats.style===3,'independent style');
// rendering
ok(cityLots().length===72,'72 city lots exact');
let planes=cameraFrustumPlanes([0,18,20],0);
ok(sphereVisibleReal(planes,[0,18,-40],10),'ahead visible');
ok(!sphereVisibleReal(planes,[0,18,200],10),'behind culled');
ok(lodByCamera([0,0,0],[0,0,-30])===0&&lodByCamera([0,0,0],[0,0,-200])===2,'lod by camera');
let plan=renderingPlan(); ok(plan.drawCallsInstanced<=3&&plan.drawCallsBefore>plan.drawCallsInstanced,'instancing cuts draw calls');
ok(plan.visible+plan.culled===72,'visible+culled=72');
console.log(`PASS ${n} checks; paired gate`,a.gate,'rendering',plan);
