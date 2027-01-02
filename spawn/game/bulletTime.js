// Breakbones bullet time / Focus — Muse Fringe, Jan 1 2027
// Owner: Mighty Bean (Killer Bean Bean Time), Max Payne, Dead to Rights,
// GTA focus, bail/sports way: before bail, during bail, running, activities.
// Clean-room design from researched mechanics; no commercial code/assets.
export const FOCUS = {
  meterMax: 100, minStart: 15, drainPerSec: 100/6, // full meter = 6s real time
  passiveRefillPerSec: 100/90, // Max Payne 2 style slow trickle
  bailDiveCost: 10, // shootdodge analog, needs >=1
  worldScaleBase: 0.35, worldScaleDeep: 0.18, // efficiency deepens
  playerInputScale: 0.85, cameraScale: 0.9, audioPitch: 0.6,
  fovDelta: -6, vignette: 0.35, desaturate: 0.25,
  efficiencyPerEvent: 0.4, efficiencyHoldSec: 5, efficiencyDecayPerSec: 0.15,
  refill: { nearMiss:6, trick:8, perfectEvade:10, bailStyle:12, bigBill:15,
            drift:4, wrongWayPerSec:3, topSpeedPerSec:2, marker:5, photo:4 },
  styleBonus: 0.25, // style only, never bill dollars (ranked fairness)
};
export const CONTEXTS = ['run','parkour','ride','drive','beforeBail','duringBail','air','combat','photo'];
export function createFocus(){return {meter:100,active:false,efficiency:0,effHold:0,context:null,usedThisRun:false,focusSimSec:0};}
export function worldScale(s){return s.active?FOCUS.worldScaleBase+(FOCUS.worldScaleDeep-FOCUS.worldScaleBase)*Math.min(1,s.efficiency):1;}
export function canStart(s,ctx){return CONTEXTS.includes(ctx)&&s.meter>=FOCUS.minStart&&!s.active;}
export function start(s,ctx){if(!canStart(s,ctx))return false;s.active=true;s.context=ctx;s.usedThisRun=true;return true;}
export function stop(s){s.active=false;s.context=null;return s;}
export function bailDive(s){ // Dead to Rights/Max Payne dive: burst even low meter
  if(s.active){s.context='duringBail';return true;}
  if(s.meter<1)return false;s.meter=Math.max(0,s.meter-FOCUS.bailDiveCost);
  s.active=true;s.context='duringBail';s.usedThisRun=true;return true;}
export function tick(s,realDt){ // returns sim dt; physics uses sim dt + substeps
  const scale=worldScale(s);
  const paid=s.active?Math.min(realDt,s.meter/FOCUS.drainPerSec):0;
  if(s.active){s.meter-=FOCUS.drainPerSec*paid;s.focusSimSec+=paid*scale;
    if(s.meter<=1e-8){s.meter=0;stop(s);}}
  else s.meter=Math.min(FOCUS.meterMax,s.meter+FOCUS.passiveRefillPerSec*realDt);
  if(s.effHold>0){const excess=realDt-s.effHold;s.effHold=Math.max(0,s.effHold-realDt);
    if(excess>0)s.efficiency=Math.max(0,s.efficiency-FOCUS.efficiencyDecayPerSec*excess);}
  else s.efficiency=Math.max(0,s.efficiency-FOCUS.efficiencyDecayPerSec*realDt);
  return {paid,simDt:realDt*scale,scale,substeps:Math.max(1,Math.ceil(realDt*scale/(1/240))),
          inputScale:s.active?FOCUS.playerInputScale:1,
          camera:{fovDelta:s.active?FOCUS.fovDelta:0,vignette:s.active?FOCUS.vignette:0,
                  desaturate:s.active?FOCUS.desaturate:0,audioPitch:s.active?FOCUS.audioPitch:1,
                  orbitScale:s.active?FOCUS.cameraScale:1}};}
export function event(s,kind){const r=FOCUS.refill[kind];if(r==null)return false;
  s.meter=Math.min(FOCUS.meterMax,s.meter+r);
  s.efficiency=Math.min(1,s.efficiency+FOCUS.efficiencyPerEvent);s.effHold=FOCUS.efficiencyHoldSec;return true;}
export function scoreStyle(base,s){return Math.round(base*(s.active?1+FOCUS.styleBonus:1));}
export function billScore(billDollars,s){return billDollars;} // focus never inflates bill
export function airtimeScore(simAirSec){return Math.round(simAirSec*1000);} // sim time, anti-exploit
export function runGate(){let n=0;const ok=(c,m)=>{if(!c)throw new Error(m);n++;};
  const s=createFocus();
  ok(s.meter===100,'full'); ok(start(s,'beforeBail'),'start before bail');
  ok(Math.abs(worldScale(s)-0.35)<1e-9,'base scale');
  let t=tick(s,1); ok(Math.abs(t.simDt-0.35)<1e-9,'sim dt'); ok(t.substeps>=84,'substeps');
  ok(Math.abs(s.meter-(100-100/6))<1e-6,'drain 6s full');
  ok(t.camera.fovDelta===-6&&t.camera.audioPitch===0.6,'camera/audio');
  event(s,'nearMiss');event(s,'trick');event(s,'perfectEvade');
  ok(s.efficiency===1,'efficiency cap'); ok(Math.abs(worldScale(s)-0.18)<1e-9,'deep scale');
  ok(scoreStyle(1000,s)===1250,'style bonus'); ok(billScore(60000,s)===60000,'bill untouched');
  stop(s); s.meter=50; const m=s.meter; tick(s,9); ok(s.meter>m&&s.meter<=100,'passive refill');
  const low=createFocus();low.meter=10;ok(!start(low,'run'),'min start gate');
  ok(bailDive(low)&&low.meter===0,'bail dive cost'); tick(low,0.1);ok(!low.active,'empty auto stop');
  for(const c of CONTEXTS){const x=createFocus();ok(start(x,c),'ctx '+c);}
  ok(!start(createFocus(),'menu'),'no menu focus');
  ok(airtimeScore(2)===2000,'airtime sim');
  const e=createFocus();event(e,'bigBill');ok(e.meter===100,'refill cap');
  ok(!event(e,'kill'),'no kill refill naming'); // sports refill, not shooter
  const d=createFocus();start(d,'drive');event(d,'drift');ok(d.efficiency===0.4,'drift efficiency');
  tick(d,6);ok(d.efficiency<0.4,'efficiency decay after hold');
  return n;}
//if(import.meta.url===`file://${process.argv[1]}`)console.log('PASS',runGate());
