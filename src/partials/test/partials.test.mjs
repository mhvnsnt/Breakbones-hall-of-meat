import assert from 'node:assert';
import * as P from '../partials.mjs';
let n = 0; const ok = (c,m)=>{assert(c,m);n++;};
// stick
ok(P.processStick(0.05,0).active===false,'deadzone');
ok(P.processStick(1,0).magnitude===1,'full');
ok(P.poseSector(0,-1)==='up' && P.SKATE_CARDINALS.up==='cannonball','skate up');
ok(P.poseSector(0,1)==='down' && P.SKATE_CARDINALS.down==='spreadEagle','skate down');
ok(P.poseSector(-1,0)==='left' && P.SKATE_CARDINALS.left==='torpedo','skate left');
ok(P.poseSector(1,0)==='right' && P.SKATE_CARDINALS.right==='judoKick','skate right');
ok(P.poseSector(0.01,0.01)===null,'release flail');
ok(P.poseSector(Math.cos(0.45),-Math.sin(0.45),'right')==='right','hysteresis');
// grip IK
const g=P.solveTwoBone({x:0,y:0},{x:0.5,y:0.2},0.35,0.35);
ok(g.reachable && g.errorMm<1,'grip reach');
ok(P.solveTwoBone({x:0,y:0},{x:2,y:0},0.35,0.35).reachable===false,'grip unreachable named');
ok(P.gripGate([10,20,25,40]).pass,'grip gate pass');
ok(!P.gripGate([188,256]).pass,'v188 grip fail caught');
// plane
let s={speed:0,altitude:0,heading:0,gearDown:true};
for(let i=0;i<600;i++) s=P.planeStep(s,{throttle:1,pitch:0.4,roll:0,yaw:0},1/60);
ok(s.speed>28 && s.altitude>0,'takeoff');
ok(P.planeStep({speed:20,altitude:100,heading:0,gearDown:false},{throttle:0,pitch:0,roll:0,yaw:0},1/60).stalled,'stall');
ok(P.planeStep({speed:85,altitude:80,heading:0,gearDown:false},{throttle:0,pitch:0,roll:0,yaw:0},1/60).canEject,'eject parachute');
ok(P.planeStep({speed:100,altitude:0,heading:0,gearDown:false},{throttle:0,pitch:-1,roll:0,yaw:0},1/60).crashEnergy==='totaled-risk','nose-in totaled risk');
// digits individual
ok(P.DIGITS.length===20 && new Set(P.DIGITS).size===20,'20 digits');
ok(P.digitDamage('L-finger-1',250).state==='compound','finger compound');
ok(P.digitDamage('R-toe-5',100).state==='bruised','toe own threshold');
ok(P.digitDamage('L-finger-2',600).severed,'finger sever');
// morph deformation
const w=P.morphWeights({head:80,shin:40});
ok(w.head.dent>0.6 && w.head.protrusion>0,'head dent morph');
ok(w.shin.protrusion===0,'shin no protrusion');
// sever clean
const sev=P.severPiece('arm',{x:5,y:-3,z:0});
ok(sev.independent && sev.stumpCap && sev.ranked,'sever piece');
ok(P.severPiece('shredded',{x:0,y:0,z:0}).totalled,'shred totaled');
// districts/minimap/venues
ok(P.districtAt(0,0)==='the-gauntlet','center district');
ok(P.districtAt(-400,-400)==='trauma-row','corner district');
const blip=P.minimapBlip({x:0,z:0},{x:0,z:-100},0);
ok(blip.distM===100 && !blip.edgeClamped,'minimap plotted');
ok(P.minimapBlip({x:0,z:0},{x:900,z:0},0).edgeClamped,'minimap edge clamp');
ok(P.venueCollision({x:1,y:1,z:1},{min:{x:0,y:0,z:0},max:{x:2,y:2,z:2},surface:'rooftop'}).inside,'venue collision');
// renderer
const r=P.rendererPlan();
ok(r.drawCalls===3 && r.settingsApplied && r.frustumCulled,'renderer batches');
ok(P.lodTier(30)===0 && P.lodTier(100)===1 && P.lodTier(300)===2 && P.lodTier(600)===3,'lod tiers');
console.log(`PASS ${n} checks`);
