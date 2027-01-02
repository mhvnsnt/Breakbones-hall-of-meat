// Breakbones v167 upgrade wave — Muse Fringe, Jan 1 2027
// Moving jack/window/counter, ranked throw injury, rendered-IK measurement,
// chapter-2 venues, true instancing plan. Pure math, engine feeds real samples.
export const clamp=(v,a=0,b=1)=>Math.max(a,Math.min(b,v));
// --- Moving jack: relative speed decides grab window; car keeps rolling ---
export function movingJack({carSpeed=0,playerSpeed=0,locked=false,driver='comply',witnesses=0}={}){
 const rel=Math.abs(carSpeed-playerSpeed);
 const canGrab=rel<=3.2, chase=rel>3.2&&rel<=7;
 const phases=locked?['runAlongside','smashWindow','reachLock','openDoor','pullDriver','sit']
                      :['runAlongside','openDoor','pullDriver','sit'];
 const baseMs=locked?3850:2900, speedPenalty=Math.round(rel*180);
 return {rel:+rel.toFixed(2),canGrab,chase,tooFast:rel>7,phases,
  totalMs:baseMs+speedPenalty,carCoastAfterMs:Math.round(1200+carSpeed*400),
  heat:4+(witnesses?8:0)+(locked?3:0)+(carSpeed>4?4:0),
  driver,counter:driver==='fight',achievement:'Grand Theft Auto'};
}
// --- Window smash: glass fracture energy, shards, hand injury ---
export function windowSmash({strikeSpeed=6,handMass=0.45,tempered=true}={}){
 const ke=0.5*handMass*strikeSpeed*strikeSpeed; // J
 const threshold=tempered?7.5:3.2;
 const broke=ke>=threshold;
 const shards=broke?Math.round(40+ke*6):0;
 const laceration=broke?clamp((ke-threshold)/18):0;
 return {ke:+ke.toFixed(2),threshold,broke,shards,
  shardSpeedMs:broke?+(strikeSpeed*0.55).toFixed(2):0,
  laceration:+laceration.toFixed(3),bill:broke?Math.round(1800+laceration*9500):0,
  gripPenalty:+clamp(laceration*0.5).toFixed(3)};
}
// --- Driver counterattack: real hit test, not animation only ---
export function counterAttack({distance=1.1,facingDot=1,playerGuarding=false,playerSpeed=0}={}){
 const inReach=distance<=1.45, facing=facingDot>=0.55;
 const connect=inReach&&facing&&!playerGuarding;
 const whiff=!connect;
 return {connect,whiff,blocked:inReach&&facing&&playerGuarding,
  impulseNs:connect?+(38-playerSpeed*2).toFixed(1):0,
  staggerMs:connect?620:0,recoveryMs:whiff?540:180,
  reaction:connect?'stagger':(inReach&&facing?'brace':'none')};
}
// --- Ranked throw injury: impact energy -> anatomy bill, counts ranked ---
const BONES=[['skull',14000,42000],['ribs',2600,9800],['femur',6500,26000],
 ['tibia',5200,17500],['humerus',3100,12400],['radius',2100,8600],['pelvis',5800,31000]];
export function rankedThrow({mass=75,dropM=1.51,throwSpeed=3.4,surface='asphalt',ranked=true}={}){
 const v=Math.sqrt(2*9.81*dropM)+throwSpeed*0.55;
 const ke=0.5*mass*v*v, stopM=surface==='asphalt'?0.045:surface==='grass'?0.16:0.09;
 const force=ke/stopM/mass*9.81/9.81* mass/stopM*0+ke/stopM; // N avg
 const peakG=+(force/mass/9.81).toFixed(1);
 const hits=BONES.filter(([,thr])=>force>thr*2.2).map(([n,,cost])=>({bone:n,cost}));
 const bill=hits.reduce((s,h)=>s+h.cost,0)+Math.round(ke*2.4);
 return {impactMs:+v.toFixed(2),keJ:Math.round(ke),avgForceN:Math.round(force),peakG,
  bones:hits,bill,ranked,countsTowardBill:ranked&&bill>0,
  score:Math.round(bill/100)+hits.length*1000};
}
// --- Rendered IK measurement: score ACTUAL joint world positions vs targets ---
export function measureRenderedIK(samples=[]){ // {hand:[x,y,z],handle:[...],foot,plant,slideM}
 if(!samples.length)return{pass:false,reason:'no samples'};
 const d=(a,b)=>Math.hypot(a[0]-b[0],a[1]-b[1],a[2]-b[2]);
 const hand=samples.map(s=>d(s.hand,s.handle)*1000);
 const foot=samples.map(s=>d(s.foot,s.plant)*1000);
 const slide=Math.max(...samples.map(s=>s.slideM||0))*1000;
 const med=a=>[...a].sort((x,y)=>x-y)[Math.floor(a.length/2)];
 const r={samples:samples.length,handMedianMm:+med(hand).toFixed(1),
  handWorstMm:+Math.max(...hand).toFixed(1),footMedianMm:+med(foot).toFixed(1),
  footWorstMm:+Math.max(...foot).toFixed(1),slideMm:+slide.toFixed(1)};
 r.pass=r.handMedianMm<=30&&r.handWorstMm<=60&&r.footWorstMm<=25&&r.slideMm<=10;
 return r;
}
// --- Chapter 2 venues: real collision volumes, not distance checkpoints ---
export const VENUES=[
 {id:'rooftop-gap',name:'Rooftop Gap',box:[-8,18,-60,8,24,-38],floorY:18,slopeDeg:0,surface:'concrete'},
 {id:'parking-deck',name:'Parking Deck',box:[-14,6,-34,14,12,-12],floorY:6,slopeDeg:7,surface:'asphalt'},
 {id:'sponsor-yard',name:'Sponsor Yard',box:[-10,0,-10,10,5,14],floorY:0,surface:'grass',slopeDeg:2}];
export function venueAt([x,y,z]){return VENUES.find(v=>x>=v.box[0]&&x<=v.box[3]&&y>=v.box[1]-1&&y<=v.box[4]&&z>=v.box[2]&&z<=v.box[5])||null}
export function venueLanding(venue,fallM){const soft=venue?.surface==='grass'?0.55:1;
 return {venue:venue?.id||'street',billScale:soft,peakG:+(Math.sqrt(2*9.81*fallM)/0.05/9.81*soft).toFixed(1)}}
// --- True instancing: one draw per (geometry,material,tier) batch ---
export function instancingPlan(items=[]){ // {key,tier}
 const batches=new Map();
 for(const it of items){const k=it.key+':'+it.tier;batches.set(k,(batches.get(k)||0)+1)}
 return {items:items.length,drawCalls:batches.size,
  batches:[...batches].map(([k,count])=>({batch:k,count})),
  saved:items.length-batches.size};
}
export function frustumVisible(cam,point,radius=1){ // cam {pos,forward,fovDeg,far}
 const v=point.map((p,i)=>p-cam.pos[i]),dist=Math.hypot(...v);
 if(dist>cam.far+radius)return false;
 const dot=v.reduce((s,x,i)=>s+x*cam.forward[i],0)/(dist||1);
 return dot>=Math.cos(cam.fovDeg*Math.PI/360)-radius/(dist||1);
}
