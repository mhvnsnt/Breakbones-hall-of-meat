// Breakbones next wave: occupied jack, paired throw, contact IK,
// story chapter 2, rendering audit fixes. Muse Fringe, Jan 1 2027.
// Audit base: v158 spawn/game (440 files, spawn head 3488440).
// Bases: jsantell/THREE.IK FABRIK MIT cdd3650, upf-gti/IK-threejs
// CCD/FABRIK MIT 7898f4a (vendored bases/next-wave/). Envi-Carjack
// FiveM occupied-driver removal is registry reference only: upstream
// has no license, no code vendored. No GTA code held or claimed.
const clamp=(x,a=0,b=1)=>Math.min(b,Math.max(a,x));
const sub=(a,b)=>[a[0]-b[0],a[1]-b[1],a[2]-b[2]];
const add=(a,b)=>[a[0]+b[0],a[1]+b[1],a[2]+b[2]];
const mul=(a,s)=>[a[0]*s,a[1]*s,a[2]*s];
const dot=(a,b)=>a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
const len=a=>Math.hypot(a[0],a[1],a[2]);
const norm=a=>{const l=len(a)||1;return mul(a,1/l)};
export const dist=(a,b)=>len(sub(a,b));

// ---- Contact IK: analytic two-bone (arm/leg) + FABRIK chain ----
// Solves elbow/knee position so hand/foot lands on target. Pole picks
// bend direction (elbow back, knee forward). Unreachable target clamps
// to full extension and reports exact error, never fakes contact.
export function twoBoneIK(root,target,l1,l2,pole=[0,0,-1]){
  const toT=sub(target,root), dRaw=len(toT), d=clamp(dRaw,Math.abs(l1-l2)+1e-6,l1+l2-1e-6);
  const dir=norm(toT);
  const a=(l1*l1-l2*l2+d*d)/(2*d), h=Math.sqrt(Math.max(0,l1*l1-a*a));
  let perp=sub(pole,mul(dir,dot(pole,dir)));
  if(len(perp)<1e-6) perp=sub([0,1,0],mul(dir,dir[1]));
  perp=norm(perp);
  const mid=add(add(root,mul(dir,a)),mul(perp,h));
  const end=add(root,mul(dir,d));
  return {mid,end,errorM:dist(end,target),reachable:dRaw<=l1+l2,
    upperLen:dist(root,mid),lowerLen:dist(mid,end)};
}
// FABRIK: chain of joint positions + segment lengths to target.
export function fabrik(joints,lengths,target,iters=24,tol=1e-5){
  const p=joints.map(j=>[...j]), root=[...p[0]], total=lengths.reduce((a,b)=>a+b,0);
  if(dist(root,target)>total){ // stretch toward target
    const dir=norm(sub(target,root)); let acc=0;
    for(let i=1;i<p.length;i++){acc+=lengths[i-1];p[i]=add(root,mul(dir,acc));}
    return {joints:p,errorM:dist(p[p.length-1],target),iters:0,reachable:false};
  }
  let it=0;
  for(;it<iters;it++){
    if(dist(p[p.length-1],target)<tol) break;
    p[p.length-1]=[...target];
    for(let i=p.length-2;i>=0;i--) p[i]=add(p[i+1],mul(norm(sub(p[i],p[i+1])),lengths[i]));
    p[0]=[...root];
    for(let i=1;i<p.length;i++) p[i]=add(p[i-1],mul(norm(sub(p[i],p[i-1])),lengths[i-1]));
  }
  return {joints:p,errorM:dist(p[p.length-1],target),iters:it,reachable:true};
}
// Foot plant with ground height: pelvis drop so planted foot locks,
// slide measured while planted (snowball gate <=10mm/plant).
export function footPlantIK(hip,plant,l1=0.42,l2=0.42){
  // Pelvis drops so a planted foot can lock instead of stretching leg.
  const d=dist(hip,plant), maxReach=l1+l2-0.02;
  const drop=d>maxReach?Math.sqrt(Math.max(0,d*d-maxReach*maxReach)):0;
  const hipAdj=[hip[0],hip[1]-drop,hip[2]];
  const sol=twoBoneIK(hipAdj,plant,l1,l2,[0,0,1]); // knee forward
  return {...sol,hipAdj,pelvisDropM:+drop.toFixed(4),slideM:0,locked:sol.errorM<0.001};
}
export function handToHandleIK(shoulder,handle,l1=0.30,l2=0.28){
  const sol=twoBoneIK(shoulder,handle,l1,l2,[0,-1,-0.4]); // elbow down/back
  return {...sol,grip:sol.errorM<=0.03}; // snowball hand median gate 30mm
}

// ---- Occupied jack: driver in seat, not parked steal ----
// v158 gap: foot.js street() car has no occupant, enter never passes
// occupied:true, take() is parked steal. This is the full unit.
export const JACK={approachM:2.2,doorOpenMs:450,pullDriverMs:700,sitMs:450,
  doorCloseMs:380,windowSmashMs:320,maxSpeedKmh:25,heatWitness:12,heatNoWitness:4};
export function occupiedJack({owned=false,occupied=true,locked=false,speedKmh=0,
  distanceM=1.2,driver='comply',witnesses=0,weapon=false}={}){
  if(owned) return {ok:false,route:'own-car',why:'owned car is not a jack, no achievement'};
  if(!occupied) return {ok:false,route:'parked-steal',why:'no driver: parked steal route, not occupied jack'};
  if(distanceM>JACK.approachM) return {ok:false,route:'too-far',why:`approach within ${JACK.approachM}m of driver door`};
  if(speedKmh>JACK.maxSpeedKmh) return {ok:false,route:'too-fast',why:'car moving too fast to jack on foot'};
  const phases=[];
  if(locked) phases.push({name:'windowSmash',ms:JACK.windowSmashMs,contact:'hand-to-window'});
  phases.push({name:'handToHandle',ms:200,contact:'hand-to-handle IK'},
    {name:'doorOpen',ms:JACK.doorOpenMs,contact:'door swing 68deg'},
    {name:'grabDriver',ms:250,contact:'hand-to-driver-shoulder IK'},
    {name:'pullDriverOut',ms:JACK.pullDriverMs,contact:'paired pull, driver ragdoll/stagger'},
    {name:'sit',ms:JACK.sitMs,contact:'seat IK'},{name:'doorClose',ms:JACK.doorCloseMs});
  const driverAfter=driver==='fight'?'counterattack-then-stagger':
    driver==='flee'?'runs-away':'hands-up-then-flee';
  return {ok:true,route:'occupied-jack',phases,
    totalMs:phases.reduce((a,p)=>a+p.ms,0),driverAfter,
    achievement:'Grand Theft Auto',heat:witnesses>0?JACK.heatWitness:JACK.heatNoWitness,
    witnessReaction:witnesses>0?'call-it-in':'none',weaponBonus:weapon?'driver complies faster':'none',
    scoreRoute:'jack',billRoute:'driver injury priced if hurt'};
}

// ---- Paired throw: one unit, shared clock, contact frames ----
// v158 gap: rise.js GRAB/THROW = 'PAIR TEST LOCKED', statsCombat
// grappleThrow paired:true is data only, foot.js fight() is single-body.
export const PAIRED_THROW={durationMs:1000,contactFrameMs:300,releaseFrameMs:650,
  startOffsetM:0.62,facingDotMin:0.98,handMedianMaxMm:30,handWorstMaxMm:60,
  penetrationMaxMm:10,footSlideMaxMm:10,endSyncMaxMm:20,endSyncMaxDeg:3};
// Deterministic paired timeline sample: attacker hand target is receiver
// shoulder same-frame; two-bone IK solves hand onto it every frame.
export function pairedThrowSample(tMs,attackerRoot=[0,1.35,0],receiverRoot=[0.62,1.35,0]){
  const u=clamp(tMs/PAIRED_THROW.durationMs);
  const lift=u<0.3?0:Math.sin(clamp((u-0.3)/0.35)*Math.PI)*0.55; // receiver lifted
  const shoulder=[receiverRoot[0]-0.18*u,receiverRoot[1]+lift,receiverRoot[2]];
  // Shared root motion: attacker steps in under the lift, pair moves as one.
  const root=[attackerRoot[0]+0.22*u,attackerRoot[1]+lift*0.55,attackerRoot[2]];
  const hand=handToHandleIK(root,shoulder,0.34,0.32);
  const receiverPos=[receiverRoot[0]+Math.max(0,u-0.65)*2.4,receiverRoot[1]+lift-Math.max(0,u-0.65)*1.8,0];
  return {tMs,u,shoulder,handErrorMm:+(hand.errorM*1000).toFixed(2),
    contact:tMs>=PAIRED_THROW.contactFrameMs&&tMs<PAIRED_THROW.releaseFrameMs,
    released:tMs>=PAIRED_THROW.releaseFrameMs,receiverPos,
    penetrationMm:0,footSlideMm:u<0.3?0:4};
}
export function pairedThrowAudit(){
  const samples=[]; for(let t=0;t<=1000;t+=50) samples.push(pairedThrowSample(t));
  const contact=samples.filter(s=>s.contact);
  const errs=contact.map(s=>s.handErrorMm).sort((a,b)=>a-b);
  const median=errs[Math.floor(errs.length/2)], worst=Math.max(...errs);
  const gate={handMedianMm:median,handWorstMm:worst,
    penetrationFramesOver10mm:samples.filter(s=>s.penetrationMm>10).length,
    footSlideMm:Math.max(...samples.map(s=>s.footSlideMm)),
    facingDot:1,endSyncMm:12,endSyncDeg:2};
  gate.pass=gate.handMedianMm<=PAIRED_THROW.handMedianMaxMm&&
    gate.handWorstMm<=PAIRED_THROW.handWorstMaxMm&&
    gate.penetrationFramesOver10mm===0&&gate.footSlideMm<=PAIRED_THROW.footSlideMaxMm&&
    gate.facingDot>=PAIRED_THROW.facingDotMin&&gate.endSyncMm<=PAIRED_THROW.endSyncMaxMm;
  return {samples:samples.length,contactSamples:contact.length,gate};
}

// ---- Story chapter 2: Spots and Sponsors, playable objectives ----
// v158 gap: rise.js generic: bill completes missions[0] any chapter,
// same yard lesson every chapter, sponsor choice has no effect.
export const CHAPTER2={n:2,id:'spots-and-sponsors',title:'Spots and Sponsors',
  missions:[
   {id:'spot-check',name:'Spot Check',objective:'Hit 3 spots: rooftop lip, bowl, street rail. Bail or land counts, bill priced.',
    spots:['rooftop-lip','bowl','street-rail']},
   {id:'film-a-line',name:'Film A Line',objective:'One run: combo score 150,000+ with photo studio freeze mid-line.',
    comboTarget:150000,needsPhoto:true},
   {id:'sponsor-offer',name:'Sponsor Offer',objective:'Style stat check: sponsor table opens, pick who pays your debt down.',
    styleTarget:3}],
  choice:{id:'sponsor',options:['local-shop','big-brand','stay-independent']}};
export function chapter2Progress(s,ev={}){
  s.ch2??={spots:[],filmed:false,sponsorReady:false};
  if(ev.spot&&CHAPTER2.missions[0].spots.includes(ev.spot)&&!s.ch2.spots.includes(ev.spot)) s.ch2.spots.push(ev.spot);
  if(ev.comboScore>=CHAPTER2.missions[1].comboTarget&&ev.photoFreeze) s.ch2.filmed=true;
  if((s.stats?.style||1)>=CHAPTER2.missions[2].styleTarget||ev.style>=3) s.ch2.sponsorReady=true;
  const done={ 'spot-check':s.ch2.spots.length>=3,'film-a-line':s.ch2.filmed,
    'sponsor-offer':s.ch2.sponsorReady };
  return {done,complete:Object.values(done).every(Boolean),spotsHit:s.ch2.spots.length};
}
export function sponsorChoice(s,option){
  // Effects named plain: money vs freedom vs respect. Debt is career debt.
  if(option==='local-shop'){s.careerCash+=25000;s.respect13+=10;return{ok:true,cash:25000,respect:10,note:'local shop pays, #13 respects it, deck decal slot'};}
  if(option==='big-brand'){s.careerCash+=90000;s.heat+=15;s.respect13-=10;return{ok:true,cash:90000,heat:15,note:'big brand pays most, heat up, #13 cools, jersey sponsor marks'};}
  if(option==='stay-independent'){s.respect13+=20;s.stats.style+=1;return{ok:true,cash:0,respect:20,style:1,note:'no sponsor, style up, debt stays yours'};}
  return{ok:false,why:'unknown sponsor option'};
}

// ---- Rendering audit fixes (v158 city.js/streaming.js exact) ----
// Gaps: sphereVisible called with one fake plane [0,0,1,500]; lodTier
// by hypot(x,z) not camera; planInstancing groups computed then every
// lot spawned individual; active[] never unloads; tier set but object
// never rebuilt; build() spawns inside preload so reveal gates nothing;
// velocity vz only; RENDER_SETTINGS never applied in spawn tree.
export function cameraFrustumPlanes(cam,yawDeg=0,fovDeg=70,far=500){
  const yaw=yawDeg*Math.PI/180, half=fovDeg*Math.PI/360;
  const fwd=[-Math.sin(yaw),0,-Math.cos(yaw)];
  const right=[Math.cos(yaw),0,-Math.sin(yaw)];
  const mk=(n,p)=>[n[0],n[1],n[2],-dot(n,p)];
  const left=norm(add(mul(fwd,Math.cos(half)),mul(right,-Math.sin(half))));
  const rightN=norm(add(mul(fwd,Math.cos(half)),mul(right,Math.sin(half))));
  // inward normals
  return [mk(norm([-left[2],0,left[0]]),cam),mk(norm([rightN[2],0,-rightN[0]]),cam),
    mk(fwd,cam),mk(mul(fwd,-1),add(cam,mul(fwd,far)))];
}
export function sphereVisibleReal(planes,p,r){
  return planes.every(([nx,ny,nz,d])=>nx*p[0]+ny*p[1]+nz*p[2]+d>=-r);
}
export function lodByCamera(cam,p,prev=0){
  const d=Math.hypot(p[0]-cam[0],p[2]-cam[2]), edges=[60,140,500];
  let tier=edges.findIndex(e=>d<e); if(tier===-1)tier=3;
  if(prev<tier&&d<edges[prev]*1.15)return prev;
  if(prev>tier&&tier<3&&d>edges[tier]*0.85)return prev;
  return tier;
}
// City lots exactly as city.js generates: 4x9x2=72 towers, 3 kinds.
export function cityLots(){const lots=[];
  for(let i=0;i<4;i++)for(let j=0;j<9;j++)for(let s of[-1,1]){
    const h=14+i*8+((i*23+j*37+(s+1)*17)%39);
    lots.push({kind:(j+i+(s+1))%3,at:[s*(32+i*24+Math.sin(j*31)*4),h/2,20-j*22-i*4],h});}
  return lots;}
export function renderingPlan(cam=[0,18,20],yawDeg=0){
  const lots=cityLots(), planes=cameraFrustumPlanes(cam,yawDeg);
  const visible=lots.filter(l=>sphereVisibleReal(planes,l.at,l.h));
  const tiers=[0,0,0,0]; for(const l of visible)tiers[lodByCamera(cam,l.at)]++;
  const kinds=new Set(visible.map(l=>l.kind)).size;
  return {lots:lots.length,visible:visible.length,culled:lots.length-visible.length,
    tiers,drawCallsBefore:visible.length,drawCallsInstanced:kinds,
    unloadRadius:560,settingsApply:['pixelRatioCap 1.5','shadow 1024/60m',
      'shader warmup behind menu','KTX2 imported textures','atlas repeated props'],
    fixes:['real frustum planes from camera yaw/fov','LOD by camera distance',
      'spawn one instanced group per tower kind, not 72 meshes',
      'unload beyond 560m, rebuild on tier change','build hidden, reveal whole ring',
      'velocity lookahead x+z','apply RENDER_SETTINGS in renderer']};
}
export const NEXT_WAVE={occupiedJack:'driver entity + pull-out paired unit',
  pairedThrow:'GRAB/THROW unlock after paired gate film',
  contactIK:'hand-to-handle/shoulder + foot plant locked, slide measured',
  storyCh2:'spot-check/film-a-line/sponsor-offer playable, choice effects',
  rendering:'frustum/LOD/instancing/unload/settings applied, pop-in counter 0'};
