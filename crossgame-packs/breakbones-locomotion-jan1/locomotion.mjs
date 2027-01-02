// Breakbones locomotion + body reaction + vehicle door. Muse Fringe.
// Owner Jan 1 20:34 CST: walking physics, body/anatomy, whiff + reaction,
// GTA simulation style; convertible top bail KEEP, plus door button to
// open door / jump out side / get in-out GTA way. Bases: ecctrl animation
// state (MIT), three.js CCDIKSolver (MIT), FiveM Euphoria already in repo
// bases/photo-euphoria, photoEuphoria EUPHORIA table. No GTA code held.
export const GAITS={
 idle:{speed:0,accel:0,turnDegS:240,leanDeg:0,strideM:0,cadenceHz:0},
 walk:{speed:1.6,accel:6,turnDegS:200,leanDeg:4,strideM:0.72,cadenceHz:1.9},
 jog:{speed:3.4,accel:7,turnDegS:160,leanDeg:8,strideM:1.05,cadenceHz:2.5},
 run:{speed:5.6,accel:8,turnDegS:130,leanDeg:12,strideM:1.45,cadenceHz:3.0},
 sprint:{speed:7.8,accel:9,turnDegS:100,leanDeg:16,strideM:1.85,cadenceHz:3.4}};
// Facing must equal velocity direction (walk-facing standard, dot gate).
export function facingDot(facingRad,vel){const s=Math.hypot(vel.x,vel.z);if(s<0.01)return 1;
 return +((Math.sin(facingRad)*vel.x+Math.cos(facingRad)*vel.z)/s).toFixed(4);}
export function turnToward(cur,target,dt,gait="walk"){const max=GAITS[gait].turnDegS*Math.PI/180*dt;
 let d=((target-cur+Math.PI*3)%(Math.PI*2))-Math.PI;return cur+Math.max(-max,Math.min(max,d));}
export function stepSpeed(cur,target,dt,gait="run"){const a=GAITS[gait].accel*dt;
 return cur<target?Math.min(target,cur+a):Math.max(target,cur-a);}
// Foot IK plant targets: stride phase, ground height per foot (CCD IK solves).
export function footPlants(phase,gait="walk",groundL=0,groundR=0){const g=GAITS[gait];
 const s=Math.sin(phase*Math.PI*2);return{
  left:{forwardM:+(s*g.strideM/2).toFixed(3),liftM:+(Math.max(0,s)*0.14).toFixed(3),groundM:groundL,planted:s<=0},
  right:{forwardM:+(-s*g.strideM/2).toFixed(3),liftM:+(Math.max(0,-s)*0.14).toFixed(3),groundM:groundR,planted:s>0}};}
// Whiff: swing that misses carries momentum, recovery by implement mass.
export const WHIFF={fist:{swingMs:280,recoverMs:220,overshootDeg:35},
 skateboard:{swingMs:420,recoverMs:480,overshootDeg:70},
 bat:{swingMs:460,recoverMs:560,overshootDeg:85},
 flyingKick:{swingMs:520,recoverMs:700,overshootDeg:110}};
export function whiffState(impl,hit){const w=WHIFF[impl];if(!w)throw new Error("unknown implement");
 return hit?{state:"connect",recoverMs:120,overshootDeg:0}
  :{state:"whiff",recoverMs:w.recoverMs,overshootDeg:w.overshootDeg,
    stagger:impl==="flyingKick"||impl==="bat"};}
// Body reaction by region + impulse (N*s) + direction. Anatomy regions
// match physics-medical 13-region bill. Euphoria strength/damp per state.
export const REACTIONS={flinch:{minImpulse:8,strength:0.95,damp:0.7,ms:350},
 stagger:{minImpulse:35,strength:0.6,damp:0.4,ms:1100},
 brace:{minImpulse:70,strength:1,damp:0.8,ms:600},
 catchFall:{minImpulse:110,strength:0.8,damp:0.5,ms:800},
 knockdown:{minImpulse:170,strength:0.35,damp:0.25,ms:1600},
 ragdoll:{minImpulse:260,strength:0.15,damp:0.1,ms:2500}};
export function pickReaction({impulse=0,region="torso",airborne=false,carHit=false}={}){
 if(carHit||impulse>=REACTIONS.ragdoll.minImpulse)return"ragdoll";
 if(airborne&&impulse>=70)return"catchFall";
 if(region==="head"&&impulse>=35)return"stagger"; // head snaps, protect next
 for(const k of["knockdown","catchFall","brace","stagger","flinch"])
  if(impulse>=REACTIONS[k].minImpulse)return k;
 return"balance";}
export const STATES=["idle","walk","jog","run","sprint","turnInPlace","stopSkid",
 "whiff","flinch","stagger","brace","catchFall","knockdown","getUp","ragdoll",
 "enterVehicle","seated","exitVehicle","bailTop","bailSide"];
export function nextState(cur,ev={}){ // ev: speed, impulse, whiff, grounded, door
 if(ev.impulse!==undefined&&ev.impulse>=35)return pickReaction(ev);
 if(ev.whiff)return"whiff";
 if(cur==="knockdown"&&ev.grounded)return"getUp";
 if(cur==="getUp")return"idle";
 if(ev.speed===undefined)return cur;
 if(ev.speed<0.1)return cur==="sprint"||cur==="run"?"stopSkid":"idle";
 if(ev.speed<2.4)return"walk";if(ev.speed<4.5)return"jog";
 if(ev.speed<6.6)return"run";return"sprint";}
// Vehicle door, GTA way. Bail button keeps convertible-top bail; door
// button (F / triangle) opens door, side exit, get in. Phases timed so
// Savi animates hand-to-handle (IK), door swing, step in/out, seated.
export const DOOR={openDeg:68,openMs:450,closeMs:380,handleReachM:0.55,
 enterMs:1100,exitMs:950,jackMs:1600,movingExitMaxKmh:30};
export function doorSequence({action,door="closed",convertible=false,speedKmh=0,occupied=false}={}){
 if(action==="bail")return{route:convertible?"bailTop":"bailSide",phases:[
   {name:convertible?"launchOverTop":"diveOutSide",ms:420},
   {name:"airborneRagdoll",ms:0}],doorAfter:door,scoreRoute:"bail"};
 if(action==="exit"){if(door==="missing")return{route:"kickDoorOutExit",phases:[
     {name:"kickOutOpening",ms:300},{name:"stepOut",ms:500},{name:"stand",ms:250}],
     doorAfter:"missing",scoreRoute:"exit"};
   return{route:speedKmh>DOOR.movingExitMaxKmh?"rollOut":"doorExit",phases:[
     {name:"handToHandle",ms:200},{name:"doorOpen",ms:DOOR.openMs},
     {name:"stepOut",ms:500},{name:"doorClose",ms:speedKmh>5?0:DOOR.closeMs}],
     doorAfter:speedKmh>5?"open":"closed",scoreRoute:"exit"};}
 if(action==="enter"){if(occupied)return{route:"jack",phases:[
     {name:"doorOpen",ms:DOOR.openMs},{name:"pullDriverOut",ms:700},
     {name:"sit",ms:450},{name:"doorClose",ms:DOOR.closeMs}],
     doorAfter:"closed",achievement:"Grand Theft Auto",scoreRoute:"jack"};
   return{route:"doorEnter",phases:[{name:"handToHandle",ms:200},
     {name:"doorOpen",ms:DOOR.openMs},{name:"sit",ms:450},
     {name:"doorClose",ms:DOOR.closeMs}],doorAfter:"closed",scoreRoute:"enter"};}
 throw new Error("unknown door action");}
export function sequenceMs(seq){return seq.phases.reduce((a,p)=>a+p.ms,0);}
export const CONTROLS={move:"WASD/stick",sprint:"Shift",door:"F / triangle",
 bail:"Bail button (existing, convertible top keep)",photo:"O",shop:"U",riders:"I"};
