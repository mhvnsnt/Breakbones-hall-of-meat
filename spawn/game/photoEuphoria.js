// Breakbones Photo Studio + Euphoria upgrade + quality settings. Muse Fringe.
// GTA6 Photo Studio shape from public guides (freeze, tabs, FOV, DOF, filters,
// lights, vehicle toggles, selfie poses). No GTA6 code held, none claimed.
export const PHOTO_TABS=["Camera","Effects","Lighting","Vehicle","Overlays"];
export const ASPECTS={"16:9":16/9,"1.85:1":1.85,"2:1":2,"2.35:1":2.35,"4:3":4/3,"1:1":1,"4:5":0.8,"9:16":9/16};
export const FILTERS=["None","Hall of Meat","Big Bill","Leonida Heat","Hospital Fluorescent","X-Ray","Moonlight","Zero G","Crash Test","Skate Tape","FlatOut Dust","Mirror Edge","Wheelchair Chrome","Jersey 13","Windshield","Night Garage","Golden Bail"];
export const POSES=["Idle","Brace","Windmill","Judo Kick","Thumbs Up","Hospital Wave","Skate Grab","Moon Float"];
export function createPhotoState(){return{frozen:true,tab:"Camera",fov:48.5,roll:0,aspect:"16:9",dof:true,aperture:2.8,focusM:4,grid:true,hideHud:true,showCharacter:true,showVehicle:true,headlights:false,filter:"None",exposure:0,contrast:0,saturation:0,grain:0,lights:[],pose:"Idle",selfie:false,cam:{az:0,el:0.2,dist:5,speed:0.5}};}
export function orbit(s,dAz,dEl,dDist){s.cam.az+=dAz;s.cam.el=Math.max(-1.4,Math.min(1.4,s.cam.el+dEl));s.cam.dist=Math.max(0.5,Math.min(30,s.cam.dist+dDist));return s.cam;}
export function setFov(s,f){s.fov=Math.max(20,Math.min(90,f));return s.fov;}
export function addLight(s,preset="Stage"){if(s.lights.length>=5)return null;const l={preset,intensity:1,hue:0,sat:0,range:10,angle:45};s.lights.push(l);return l;}
export function captureMeta(s,ctx={}){return{...ctx,aspect:s.aspect,fov:s.fov,filter:s.filter,pose:s.pose,lights:s.lights.length,frozen:s.frozen,hideHud:s.hideHud,advertising:"Marsnetwork @marsnetwork9335",game:"Breakbones: Hall of Meat"};}
// Euphoria behaviors: balance/stagger/brace/catch/windmill/grab/writhe/flail
// strength/damping per state, FiveM script shape (per-bone, car-hit trigger).
export const EUPHORIA={balance:{strength:0.9,damp:0.6,ms:900},stagger:{strength:0.6,damp:0.4,ms:1100},brace:{strength:1,damp:0.8,ms:600},catchFall:{strength:0.8,damp:0.5,ms:800},windmill:{strength:0.5,damp:0.3,ms:1400},grab:{strength:0.7,damp:0.5,ms:1000},writhe:{strength:0.25,damp:0.2,ms:2000},flail:{strength:0.15,damp:0.1,ms:2500},protectHead:{strength:1,damp:0.9,ms:700}};
export function pickBehavior({speed=0,airborne=false,carHit=false,fallM=0}={}){
 if(carHit&&speed>12)return"flail"; if(airborne&&fallM>6)return"windmill";
 if(airborne)return"brace"; if(speed>8)return"stagger"; if(speed>3)return"balance"; return"protectHead";}
export function boneTorque(behavior,boneMassKg,impactMS){const b=EUPHORIA[behavior];if(!b)throw new Error("unknown behavior");return +(b.strength*boneMassKg*impactMS).toFixed(3);}
// Quality settings tiers, web-honest, GTA6-level target named not claimed.
export const QUALITY={low:{pixelRatio:1,shadow:512,aniso:2,drawM:120,post:false},medium:{pixelRatio:1.25,shadow:1024,aniso:4,drawM:220,post:true},high:{pixelRatio:1.5,shadow:2048,aniso:8,drawM:350,post:true},ultra:{pixelRatio:2,shadow:4096,aniso:16,drawM:500,post:true}};
export function autoQuality({fps=60,mobile=false}={}){if(mobile||fps<30)return"low";if(fps<50)return"medium";if(fps<90)return"high";return"ultra";}
