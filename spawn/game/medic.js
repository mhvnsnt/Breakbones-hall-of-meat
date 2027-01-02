import {wounds,digitHit,split} from "./ward.js"
import {GRAVITY_PRESETS,MOON_MISSION,assessImpact,ANATOMY,hospitalBill,JOINTS,windshieldEjection,kineticEnergy} from './physicsMedical.js'
export const gravity=i=>GRAVITY_PRESETS[['earth','moon','zeroG','mars'][i]].g
export const mass=w=>75+(w.orbit===1?MOON_MISSION.suitMassKg:0)
const ids=['pelvis','pelvis','l_clavicle','r_clavicle','skull','ribcage','spine','l_clavicle','l_radius','r_clavicle','r_radius','l_femur','l_tibia','r_femur','r_tibia'], names=['Pelvis','','L clavicle','R clavicle','Skull','Ribs','Spine','','L radius','','R radius','L femur','L tibia','R femur','R tibia','Neck']
function record(t,d,r){let w=(t.patient||t.walk);w.peakG=Math.max(w.peakG,r.peakG);let prev=d.chart[r.boneId];if(!r.severity||prev&&prev.keJ>=r.keJ)return
 d.chart[r.boneId]=r;d.dirty=true;if(r.severity>=2&&!(prev?.severity>=2)){w.bones++;w.sum++;d.touched.add(r.boneId)}if(r.keJ>t.sev){t.sev=r.keJ;w.severity=r.icd10+' '+r.type.toUpperCase()+' / '+r.keJ+' J'}}
function update(t,d){if(!d.dirty)return;d.dirty=false;let w=(t.patient||t.walk),rs=Object.values(d.chart),b=hospitalBill(rs),lines=b.lines
 d.hits=[];for(let [i,r] of rs.entries())if(r.severity>=2){if(w.styled)lines[i].cost*=2;d.hits.push([names[ids.indexOf(r.boneId)]||'Neck',lines[i].cost])}
 lines.push(...Object.values(d.dis));let total=lines.reduce((s,l)=>s+l.cost,0),delta=total-(d.cost||0);d.cost=total;w.bill+=delta;w.total+=delta;w.hits=JSON.stringify(d.hits);let invoice=lines.map((l,i)=>[l.icd10,l.label,l.cost,rs[i]?.boneId]);split(t,invoice);w.chart=JSON.stringify(invoice.map(l=>l.slice(0,3)))}
function init(d){d.chart??={};d.dis??={}}
export function examine(t,d,n,s){init(d);let i=d.nodes.indexOf(n),v=s.speed,w=(t.patient||t.walk),before=w.bones,dist=s.surface==='Glass'?.04:s.surface==='Bumper'?.13:.065
 function hit(id,u){record(t,d,assessImpact({boneId:id,speed:u,stopDistanceM:dist,bodyMassKg:mass(w),energyShare:ANATOMY[id].mass/75}))}
 digitHit(t,i,s);hit(ids[i],v);if(i===4)hit('cervical',v*.82)
 let j=['hip','hip','shoulder','shoulder','neck','','','elbow','wrist','elbow','wrist','knee','ankle','knee','ankle'][i],joint=JOINTS[j];if(joint&&!d.dis[i]){let a=d.nodes[[11,13,7,9,5,6,5,2,7,3,9,0,11,1,13][i]].p,x=n.p[0]-a[0],y=n.p[1]-a[1],z=n.p[2]-a[2],lever=Math.sqrt(Math.max(0,x*x+y*y+z*z-(x*s.a+y*s.b+z*s.c)**2)),torque=kineticEnergy(1/n.im,v)*lever*.18/dist
 if(torque>joint.dislocateTorqueNm){n.limp=true;d.dirty=true;d.dis[i]={label:(i===4?'':([0,2,7,8,11,12].includes(i)?'Left ':'Right '))+j+' dislocation',icd10:joint.icd10,cost:Math.round(joint.cost[0]+(joint.cost[1]-joint.cost[0])*Math.min(1,torque/joint.dislocateTorqueNm-1))}}}
 update(t,d);if(t.walk)wounds(t,d);return w.bones>before}
export function cabin(t,d){init(d);let w=(t.patient||t.walk),r=t.exit;if(r.ejected){for(let h of r.hits)record(t,d,mass(w)===75?h:assessImpact({boneId:h.boneId,speed:r.exitSpeed,stopDistanceM:.04,bodyMassKg:mass(w),energyShare:h.keJ/kineticEnergy(75,r.exitSpeed)}))}else{let v=t.entrySpeed;w.energy=Math.round(kineticEnergy(mass(w),v));w.peakHit=Math.round(v*3.6);w.surface='Belt';record(t,d,assessImpact({boneId:'ribcage',speed:v,bodyMassKg:mass(w),energyShare:.006,stopDistanceM:.64}));d.dirty=true}update(t,d)}
export function exit(t,eject){t.entrySpeed=(t.patient||t.walk).speed;t.exit=windshieldEjection(t.entrySpeed,!eject);if(eject)(t.patient||t.walk).speed=t.exit.exitSpeed;return t.exit.ejected}
