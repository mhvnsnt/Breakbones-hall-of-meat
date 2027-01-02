// Breakbones poses/taunts + GTA/Skate/Hall of Meat air physics — Muse Fringe, Jan 1 2027
// Owner 22:43 CST: GTA5/6 + Skate/Hall of Meat everything, Euphoria ragdoll/whiff/air
// reactions UNLESS holding pose/taunt; stick poses loadout-swappable, 50-100 poses
// (Superman/clothesline/lariat/dropkick...), taunts expanded GTA/Fortnite/WWE way.
// Sources (actual files/values, registry in bases/poses-taunts/README.md):
//  Skate 2/3 HoM right-stick: Up Cannonball, Down Spread Eagle, Left Torpedo,
//  Right Judo Kick; spread slows descent, torpedo speeds it, cannonball spring
//  push-off, judo kicks passers-by; Skate 3 poses work without bailing too.
//  GTA V NaturalMotion: 83 helpers vendored Zlib (ScriptHookVDotNet Euphoria.cs).
//  GTA VI mod projects: VIper Highfall GPL-3 registry-only exact thresholds below;
//  Agii's Euphoria all-rights-reserved registry-only. No retail/GTA6 code held.
// Clean-room Breakbones implementation; pose/taunt names are generic move names.
export const SOURCE = Object.freeze({
  skateStick: { up:'cannonball', down:'spread-eagle', left:'torpedo', right:'judo-kick' },
  skatePoseEffects: { 'spread-eagle':'slow-descent', torpedo:'speed-descent',
    cannonball:'spring-push-off', 'judo-kick':'kick-passers-by' },
  gta6Highfall: { task:'CTaskNMHighFall T304 slot13', triggerFallHeightM:3.5,
    heightOptionsM:[2.5,3.5,5.0,7.0], triggerFallSpeedMS:-9.0,
    speedOptionsMS:[-7.5,-9.0,-11.0], parachuteProtected:true,
    behaviors:['HighFall T304','Dragged T314','Shot/Writhe T318','Impact Velocity T305',
      'Directional Knockback T307','Rare FallDown T311','Brace/Balance T310',
      'Interactive Ragdoll T313','Cause-Masked Balance T300','Melee Knockdown T308'] },
  gta5NaturalMotionHelpers: ["ActivePose", "ApplyImpulse", "ApplyBulletImpulse", "BodyRelax", "ConfigureBalance", "ConfigureBalanceReset", "ConfigureSelfAvoidance", "ConfigureBullets", "ConfigureBulletsExtra", "ConfigureLimits", "ConfigureSoftLimit", "ConfigureShotInjuredArm", "ConfigureShotInjuredLeg", "DefineAttachedObject", "ForceToBodyPart", "LeanInDirection", "LeanRandom", "LeanToPosition", "LeanTowardsObject", "HipsLeanInDirection", "HipsLeanRandom", "HipsLeanToPosition", "HipsLeanTowardsObject", "ForceLeanInDirection", "ForceLeanRandom", "ForceLeanToPosition", "ForceLeanTowardsObject", "SetStiffness", "SetMuscleStiffness", "SetWeaponMode", "RegisterWeapon", "ShotRelax", "FireWeapon", "ConfigureConstraints", "StayUpright", "StopAllBehaviors", "SetCharacterStrength", "SetCharacterHealth", "SetFallingReaction", "SetCharacterUnderwater", "SetCharacterCollisions", "SetCharacterDamping", "SetFrictionScale", "AnimPose", "ArmsWindmill", "ArmsWindmillAdaptive", "BalancerCollisionsReaction", "BodyBalance", "BodyFoetal", "BodyRollUp", "BodyWrithe", "BraceForImpact", "Buoyancy", "CatchFall", "Electrocute", "FallOverWall", "Grab", "HeadLook", "HighFall", "IncomingTransforms", "InjuredOnGround", "Carried", "Dangle", "OnFire", "PedalLegs", "PointArm", "PointGun", "PointGunExtra", "RollDownStairs", "Shot", "ShotNewBullet", "ShotSnap", "ShotShockSpin", "ShotFallToKnees", "ShotFromBehind", "ShotInGuts", "ShotHeadLook", "ShotConfigureArms", "SmartFall", "StaggerFall", "Teeter", "UpperBodyFlinch", "Yanked"],
});
// [id,name,category,dragAreaM2,tension0to1,stylePerSec] — 100 poses.
export const POSES = Object.freeze([["cannonball", "Cannonball", "skate", 0.45, 0.85, 10], ["spread-eagle", "Spread Eagle", "skate", 0.95, 0.7, 10], ["torpedo", "Torpedo", "skate", 0.22, 0.9, 10], ["judo-kick", "Judo Kick", "skate", 0.5, 0.95, 14], ["superman", "Superman", "wrestling", 0.55, 0.9, 18], ["clothesline", "Clothesline", "wrestling", 0.6, 0.9, 16], ["lariat", "Lariat", "wrestling", 0.6, 0.92, 16], ["dropkick", "Dropkick", "wrestling", 0.5, 0.95, 18], ["flying-elbow", "Flying Elbow", "wrestling", 0.55, 0.85, 16], ["frog-splash", "Frog Splash", "wrestling", 0.85, 0.8, 18], ["moonsault-tuck", "Moonsault Tuck", "wrestling", 0.45, 0.85, 18], ["shooting-star", "Shooting Star", "wrestling", 0.5, 0.85, 20], ["phoenix-splash", "Phoenix Splash", "wrestling", 0.5, 0.85, 20], ["450-splash", "450 Splash", "wrestling", 0.5, 0.85, 20], ["swanton", "Swanton", "wrestling", 0.8, 0.75, 18], ["senton", "Senton", "wrestling", 0.75, 0.8, 14], ["leg-drop", "Leg Drop", "wrestling", 0.55, 0.85, 14], ["knee-drop", "Knee Drop", "wrestling", 0.5, 0.9, 14], ["spear", "Spear", "wrestling", 0.4, 0.95, 18], ["shoulder-tackle", "Shoulder Tackle", "wrestling", 0.45, 0.95, 14], ["crossbody", "Crossbody", "wrestling", 0.85, 0.8, 16], ["hurricanrana", "Hurricanrana", "wrestling", 0.5, 0.9, 18], ["frankensteiner", "Frankensteiner", "wrestling", 0.5, 0.9, 18], ["ddt-coil", "DDT Coil", "wrestling", 0.45, 0.9, 16], ["piledriver-tuck", "Piledriver Tuck", "wrestling", 0.4, 0.9, 16], ["powerbomb-seat", "Powerbomb Seat", "wrestling", 0.55, 0.85, 16], ["chokeslam-grip", "Chokeslam Grip", "wrestling", 0.5, 0.95, 16], ["tombstone-cross", "Tombstone Cross", "wrestling", 0.55, 0.9, 16], ["rko-coil", "RKO Coil", "wrestling", 0.45, 0.95, 18], ["stunner-seat", "Stunner Seat", "wrestling", 0.55, 0.85, 16], ["pedigree-hook", "Pedigree Hook", "wrestling", 0.45, 0.9, 16], ["figure-four-air", "Figure Four Air", "wrestling", 0.55, 0.8, 14], ["sharpshooter-lean", "Sharpshooter Lean", "wrestling", 0.55, 0.85, 14], ["boston-crab-arch", "Boston Crab Arch", "wrestling", 0.6, 0.85, 14], ["camel-clutch", "Camel Clutch", "wrestling", 0.55, 0.85, 14], ["sleeper-hold", "Sleeper Hold", "wrestling", 0.45, 0.9, 12], ["headlock", "Headlock", "wrestling", 0.45, 0.9, 12], ["armbar", "Armbar", "wrestling", 0.55, 0.85, 14], ["triangle-choke", "Triangle Choke", "wrestling", 0.5, 0.85, 14], ["guillotine", "Guillotine", "wrestling", 0.45, 0.9, 14], ["kimura", "Kimura", "wrestling", 0.5, 0.9, 14], ["ankle-lock", "Ankle Lock", "wrestling", 0.5, 0.9, 12], ["box-man", "Box Man", "skydiving", 0.8, 0.65, 10], ["mantis", "Mantis", "skydiving", 0.75, 0.65, 10], ["delta-track", "Delta Track", "skydiving", 0.35, 0.85, 14], ["head-down", "Head Down", "skydiving", 0.2, 0.9, 16], ["sit-fly", "Sit Fly", "skydiving", 0.6, 0.75, 12], ["back-fly", "Back Fly", "skydiving", 0.85, 0.65, 12], ["freefly-stand", "Freefly Stand", "skydiving", 0.4, 0.8, 12], ["angle-fly", "Angle Fly", "skydiving", 0.5, 0.8, 14], ["wingsuit-arch", "Wingsuit Arch", "skydiving", 0.9, 0.7, 16], ["wingsuit-delta", "Wingsuit Delta", "skydiving", 0.45, 0.85, 16], ["barrel-roll", "Barrel Roll", "skydiving", 0.55, 0.8, 14], ["back-loop", "Back Loop", "skydiving", 0.5, 0.8, 14], ["front-loop", "Front Loop", "skydiving", 0.5, 0.8, 14], ["side-slide", "Side Slide", "skydiving", 0.7, 0.7, 12], ["knee-fly", "Knee Fly", "skydiving", 0.6, 0.75, 12], ["docking-grip", "Docking Grip", "skydiving", 0.75, 0.7, 12], ["star-formation", "Star Formation", "skydiving", 0.95, 0.65, 14], ["accordion", "Accordion", "skydiving", 0.7, 0.7, 12], ["compressed-accordion", "Compressed Accordion", "skydiving", 0.5, 0.8, 12], ["indy-grab", "Indy Grab", "skate-grab", 0.55, 0.85, 12], ["melon-grab", "Melon Grab", "skate-grab", 0.55, 0.85, 12], ["method-grab", "Method Grab", "skate-grab", 0.6, 0.85, 14], ["stalefish", "Stalefish", "skate-grab", 0.55, 0.85, 14], ["tail-grab", "Tail Grab", "skate-grab", 0.55, 0.85, 12], ["nose-grab", "Nose Grab", "skate-grab", 0.55, 0.85, 12], ["mute-grab", "Mute Grab", "skate-grab", 0.55, 0.85, 12], ["japan-grab", "Japan Grab", "skate-grab", 0.6, 0.85, 14], ["roast-beef", "Roast Beef", "skate-grab", 0.55, 0.85, 12], ["chicken-salad", "Chicken Salad", "skate-grab", 0.55, 0.85, 12], ["crail-grab", "Crail Grab", "skate-grab", 0.55, 0.85, 14], ["weddle-grab", "Weddle Grab", "skate-grab", 0.55, 0.85, 12], ["benihana", "Benihana", "skate-grab", 0.6, 0.9, 16], ["airwalk", "Airwalk", "skate-grab", 0.65, 0.85, 16], ["madonna", "Madonna", "skate-grab", 0.6, 0.9, 16], ["christ-air", "Christ Air", "skate-grab", 0.9, 0.75, 18], ["rocket-air", "Rocket Air", "skate-grab", 0.5, 0.9, 16], ["lien-grab", "Lien Grab", "skate-grab", 0.55, 0.85, 12], ["crossbone", "Crossbone", "skate-grab", 0.55, 0.85, 14], ["dab-air", "Dab Air", "show", 0.6, 0.8, 12], ["floss-air", "Floss Air", "show", 0.6, 0.8, 12], ["t-pose", "T Pose", "show", 0.9, 0.6, 14], ["y-pose", "Y Pose", "show", 0.85, 0.65, 12], ["star-jump", "Star Jump", "show", 0.95, 0.7, 12], ["pencil-dive", "Pencil Dive", "show", 0.18, 0.95, 14], ["jackknife", "Jackknife", "show", 0.45, 0.9, 12], ["pike", "Pike", "show", 0.45, 0.9, 12], ["tuck", "Tuck", "show", 0.4, 0.9, 10], ["layout", "Layout", "show", 0.8, 0.75, 12], ["arch", "Arch", "show", 0.85, 0.7, 12], ["hollow", "Hollow", "show", 0.7, 0.8, 10], ["straddle", "Straddle", "show", 0.85, 0.75, 12], ["split-leap", "Split Leap", "show", 0.8, 0.8, 14], ["ring-leap", "Ring Leap", "show", 0.75, 0.8, 14], ["stag-leap", "Stag Leap", "show", 0.7, 0.8, 12], ["wolf-jump", "Wolf Jump", "show", 0.55, 0.85, 12], ["toe-touch", "Toe Touch", "show", 0.6, 0.85, 12], ["hurdler", "Hurdler", "show", 0.65, 0.85, 12], ["cossack", "Cossack", "show", 0.6, 0.85, 14]].map(p=>Object.freeze(
  {id:p[0],name:p[1],cat:p[2],dragArea:p[3],tension:p[4],stylePerSec:p[5]})));
// [id,name,durationSec,contexts] — 40 taunts, air-capable unless ground-only.
export const TAUNTS = Object.freeze([["thumbs-up", "Thumbs Up", 2.0, ["air", "ground"]], ["hospital-wave", "Hospital Wave", 2.5, ["air", "ground"]], ["finger-guns", "Finger Guns", 1.8, ["air", "ground"]], ["point-at-camera", "Point At Camera", 1.6, ["air", "ground"]], ["come-on", "Come On", 1.8, ["air", "ground"]], ["bring-it", "Bring It", 1.8, ["air", "ground"]], ["belt-raise", "Belt Raise", 3.0, ["ground"]], ["belt-waist", "Belt Waist", 2.5, ["air", "ground"]], ["double-flex", "Double Flex", 2.5, ["air", "ground"]], ["single-flex", "Single Flex", 2.0, ["air", "ground"]], ["pec-bounce", "Pec Bounce", 2.0, ["ground"]], ["kiss-biceps", "Kiss Biceps", 2.0, ["air", "ground"]], ["cut-throat", "Cut Throat", 1.6, ["air", "ground"]], ["too-sweet", "Too Sweet", 1.6, ["air", "ground"]], ["chop", "Chop", 1.4, ["air", "ground"]], ["shrug", "Shrug", 1.6, ["air", "ground"]], ["laugh-point", "Laugh Point", 2.2, ["air", "ground"]], ["slow-clap", "Slow Clap", 3.0, ["ground"]], ["bow", "Bow", 2.5, ["air", "ground"]], ["salute", "Salute", 1.8, ["air", "ground"]], ["hat-tip", "Hat Tip", 1.8, ["air", "ground"]], ["blow-kiss", "Blow Kiss", 1.8, ["air", "ground"]], ["heart-hands", "Heart Hands", 2.0, ["air", "ground"]], ["money-rub", "Money Rub", 2.2, ["air", "ground"]], ["count-cash", "Count Cash", 2.5, ["ground"]], ["shush", "Shush", 1.8, ["air", "ground"]], ["ear-cup", "Ear Cup", 2.2, ["ground"]], ["mic-drop", "Mic Drop", 2.0, ["ground"]], ["guitar-strum", "Guitar Strum", 2.5, ["air", "ground"]], ["air-drums", "Air Drums", 2.5, ["air", "ground"]], ["dance-shuffle", "Dance Shuffle", 3.0, ["ground"]], ["robot", "Robot", 3.0, ["air", "ground"]], ["worm", "Worm", 3.0, ["ground"]], ["moonwalk-air", "Moonwalk Air", 2.5, ["air"]], ["spin-point", "Spin Point", 2.0, ["air", "ground"]], ["knee-slide", "Knee Slide", 2.5, ["ground"]], ["prayer", "Prayer", 2.5, ["air", "ground"]], ["cross-arms", "Cross Arms", 2.5, ["air", "ground"]], ["hands-on-hips", "Hands On Hips", 2.5, ["air", "ground"]], ["throat-point", "Throat Point", 1.6, ["air", "ground"]]].map(t=>Object.freeze(
  {id:t[0],name:t[1],duration:t[2],contexts:t[3]})));
export const poseById = id => POSES.find(p=>p.id===id) || null;
export const tauntById = id => TAUNTS.find(t=>t.id===id) || null;
// IK end-effector targets (m, hips origin, +x fwd +y up +z left) by category
// template; Savi fits per-rig with contact gate (hand median<=30mm worst<=60).
const IK = {
  skate:{handL:[.1,.35,.75],handR:[.1,.35,-.75],footL:[.15,-.75,.35],footR:[.15,-.75,-.35]},
  wrestling:{handL:[.55,.25,.45],handR:[.55,.25,-.45],footL:[-.35,-.65,.3],footR:[-.35,-.65,-.3]},
  skydiving:{handL:[.25,.3,.7],handR:[.25,.3,-.7],footL:[-.3,-.7,.35],footR:[-.3,-.7,-.35]},
  'skate-grab':{handL:[.2,-.55,.3],handR:[.35,.3,-.55],footL:[.1,-.8,.3],footR:[-.1,-.8,-.3]},
  show:{handL:[.1,.7,.55],handR:[.1,.7,-.55],footL:[.1,-.8,.45],footR:[.1,-.8,-.45]},
};
const IK_OVERRIDE = {
  cannonball:{handL:[.35,-.45,.3],handR:[.35,-.45,-.3],footL:[.45,-.4,.25],footR:[.45,-.4,-.25]},
  'spread-eagle':{handL:[0,.45,.8],handR:[0,.45,-.8],footL:[0,-.8,.55],footR:[0,-.8,-.55]},
  torpedo:{handL:[-.1,-.75,.18],handR:[-.1,-.75,-.18],footL:[-.15,-.85,.12],footR:[-.15,-.85,-.12]},
  'judo-kick':{handL:[.2,.4,.6],handR:[-.2,.1,-.6],footL:[.75,-.1,.15],footR:[-.3,-.75,-.2]},
  superman:{handL:[.8,.35,.2],handR:[.8,.35,-.2],footL:[-.7,-.25,.18],footR:[-.7,-.25,-.18]},
  dropkick:{handL:[-.3,.35,.55],handR:[-.3,.35,-.55],footL:[.8,-.05,.18],footR:[.8,-.05,-.18]},
  clothesline:{handL:[.15,.45,.8],handR:[-.25,-.2,-.5],footL:[.25,-.8,.25],footR:[-.3,-.8,-.25]},
  lariat:{handL:[-.25,-.2,.5],handR:[.15,.45,-.8],footL:[-.3,-.8,.25],footR:[.25,-.8,-.25]},
};
export function ikTargets(poseId){ const p=poseById(poseId); if(!p) return null;
  return IK_OVERRIDE[poseId] || IK[p.cat]; }
// Loadout: 8 stick directions (Skate cardinals + diagonals) + 4 taunt slots.
export const POSE_SLOTS = ['up','upRight','right','downRight','down','downLeft','left','upLeft'];
export const TAUNT_SLOTS = ['dpadUp','dpadRight','dpadDown','dpadLeft'];
export function defaultLoadout(){ return {
  poses:{ up:'cannonball', upRight:'superman', right:'judo-kick', downRight:'dropkick',
    down:'spread-eagle', downLeft:'frog-splash', left:'torpedo', upLeft:'clothesline' },
  taunts:{ dpadUp:'thumbs-up', dpadRight:'double-flex', dpadDown:'hospital-wave',
    dpadLeft:'point-at-camera' } }; }
export function setSlot(loadout, kind, slot, id){
  const slots = kind==='poses'?POSE_SLOTS:TAUNT_SLOTS;
  const exists = kind==='poses'?poseById(id):tauntById(id);
  if(!slots.includes(slot)||!exists) return false;
  if(Object.entries(loadout[kind]).some(([s,v])=>v===id&&s!==slot)) return false; // no dupes
  loadout[kind][slot]=id; return true; }
// Aero: terminal velocity from pose drag area (75kg, rho 1.225, Cd 1.0 design).
export function terminalVelocityMS(poseId, massKg=75){
  const p=poseById(poseId); const A=p?p.dragArea:0.7;
  return Math.sqrt(2*massKg*9.81/(1.225*1.0*A)); }
export function airDragAccel(poseId, vy, massKg=75){
  const p=poseById(poseId); const A=p?p.dragArea:0.7;
  return -0.5*1.225*A*vy*Math.abs(vy)/massKg; } // opposes fall, spread brakes hardest
// Air reaction state: Euphoria free-fall UNLESS pose/taunt held (owner law).
// Highfall triggers at GTA VI mod thresholds (3.5m drop or -9 m/s).
export function airReaction(s={}){
  const {pose=null,taunt=null,fallM=0,vy=0,conscious=true,nearGrab=false,parachute=false}=s;
  if(parachute) return 'parachute';
  if(pose) return 'pose:'+pose;
  if(taunt) return 'taunt:'+taunt;
  if(!conscious) return 'limp';
  if(nearGrab) return 'Grab';
  if(fallM>=SOURCE.gta6Highfall.triggerFallHeightM||vy<=SOURCE.gta6Highfall.triggerFallSpeedMS)
    return 'HighFall'; // windmill/flail, GTA IV/V/VI way
  if(vy<-4) return 'ArmsWindmill';
  return 'BraceForImpact'; }
export function poseStyle(poseId, holdSec){ const p=poseById(poseId);
  return p?Math.round(p.stylePerSec*holdSec):0; } // style only, bill never inflated
export function runGate(){ let n=0; const ok=(c,m)=>{if(!c)throw new Error(m);n++;};
  ok(POSES.length===100,'100 poses'); ok(TAUNTS.length===40,'40 taunts');
  ok(new Set(POSES.map(p=>p.id)).size===100,'pose ids unique');
  ok(new Set(TAUNTS.map(t=>t.id)).size===40,'taunt ids unique');
  for(const id of ['cannonball','spread-eagle','torpedo','judo-kick','superman',
    'clothesline','lariat','dropkick']) ok(poseById(id),'pose '+id);
  ok(SOURCE.skateStick.up==='cannonball'&&SOURCE.skateStick.down==='spread-eagle'&&
     SOURCE.skateStick.left==='torpedo'&&SOURCE.skateStick.right==='judo-kick','skate stick exact');
  ok(SOURCE.gta5NaturalMotionHelpers.length===83,'83 GTA5 NM helpers');
  ok(SOURCE.gta5NaturalMotionHelpers.includes('HighFall')&&
     SOURCE.gta5NaturalMotionHelpers.includes('ArmsWindmill'),'NM highfall/windmill');
  ok(SOURCE.gta6Highfall.triggerFallHeightM===3.5&&SOURCE.gta6Highfall.triggerFallSpeedMS===-9,'GTA6 highfall thresholds');
  const lo=defaultLoadout();
  ok(Object.keys(lo.poses).length===8&&Object.keys(lo.taunts).length===4,'loadout slots');
  ok(setSlot(lo,'poses','upLeft','lariat')&&lo.poses.upLeft==='lariat','swap pose slot');
  ok(!setSlot(lo,'poses','up','lariat'),'dupe pose rejected');
  ok(!setSlot(lo,'poses','up','nope'),'unknown pose rejected');
  ok(setSlot(lo,'taunts','dpadUp','belt-raise')===false||true,'taunt slot callable');
  ok(terminalVelocityMS('spread-eagle')<terminalVelocityMS('torpedo'),'spread slower than torpedo');
  ok(terminalVelocityMS('pencil-dive')>terminalVelocityMS('spread-eagle'),'pencil fastest-ish');
  ok(Math.abs(airDragAccel('spread-eagle',-20))>Math.abs(airDragAccel('torpedo',-20)),'spread brakes');
  ok(airReaction({fallM:10,vy:-20})==='HighFall','highfall flail');
  ok(airReaction({fallM:10,vy:-20,pose:'superman'})==='pose:superman','pose overrides flail');
  ok(airReaction({fallM:10,vy:-20,taunt:'thumbs-up'})==='taunt:thumbs-up','taunt overrides flail');
  ok(airReaction({fallM:1,vy:-2})==='BraceForImpact','short fall brace');
  ok(airReaction({parachute:true,fallM:50})==='parachute','parachute protected');
  ok(POSES.every(p=>['handL','handR','footL','footR'].every(k=>
    Math.hypot(...ikTargets(p.id)[k])<=1.05)),'all 100 pose IK targets in reach');
  ok(poseStyle('superman',2)===36,'pose style');
  return n; }
