import {gravity} from './medic.js'
import {createChassis,stepSoftBody,ejectionCheck,occupantInjury} from './bases/softbody.js'
import {MeatScoring,MEAT_GESTURES} from './bases/meat.js'
export function resetCard(t){t.card=new MeatScoring();t.card.reset();t.originZ=null;t.spinSum=0;t.gestureIndex=0;t.walk.peakG=t.walk.beams=0;t.walk.combo='';t.walk.points='';t.walk.buckets='';t.crashTime=0}
export function scoreCard(t,dt){let w=t.walk;if(!t.card)resetCard(t);if(w.phase<2)return false
 if(w.gesture.pressed){t.card.addGesture(MEAT_GESTURES[t.gestureIndex++%5])}
 if(t.originZ==null){t.originZ=t.at.z;t.lastYaw=t.rotation.y}
 let r=t.rotation.y-t.lastYaw;t.lastYaw=t.rotation.y;t.spinSum+=Math.abs(Math.atan2(Math.sin(r),Math.cos(r)))/6.283
 let contact=w.phase===3&&t.doll?.first>=0,s=t.card.update(dt,{bailed:true,airborne:!contact,contact,speed:w.speed,bill:w.bill,brokenCount:w.bones,pose:w.styled?['Spread Eagle','Cannonball','Torpedo','Judo Kick'][w.trick]:'none',rotations:t.spinSum,flightDist:Math.abs(t.at.z-t.originZ)})
 let b=s.buckets;w.combo=(s.gestureName&&s.gestureName!=='none'?s.gestureName+'  ':'')+s.multiplier+'×  '+s.comboLeft.toFixed(1)+'s';w.points=Math.round(s.total)+' PTS';w.buckets='AIR '+Math.round(b.points)+'   BODY '+Math.round(b.bodyDamage)+'   STYLE '+Math.round(b.style)+'   OBJ '+Math.round(b.objects);return s.closed}
export function crash(t){let w=t.walk,v=w.speed,s=createChassis({occupant:true}),peak=v*1.1,prev=0,crush=0
 for(let n of s.nodes){n.pos[1]+=.35;n.vel[2]=-v}
 for(let k=0;k<72;k++){stepSoftBody(s,1/60,{gravity:-gravity(w.orbit)});for(let n of s.nodes.slice(0,8))if(n.pos[2]<-2.6){peak=Math.max(peak,Math.abs(n.vel[2])*7.2/9.81);n.pos[2]=-2.6;n.vel[2]=Math.max(0,n.vel[2])}let vy=s.nodes[8].vel[1];peak=Math.max(peak,Math.abs(vy-prev)*3/9.81);prev=vy;crush=Math.max(crush,4.2-s.nodes[2].pos[2]+s.nodes[0].pos[2])}
 w.peakG=peak;w.beams=s.brokenBeams;t.crumple=Math.min(1.35,crush*.47);t.crashTime=.8
 return ejectionCheck({deltaV:v,belted:w.belt})}
export function trauma(t,d){let w=t.walk,bones=d.nodes.filter((n,i)=>i!==1).map(n=>({id:n.name,breakImpulse:n.limit*6.5,cost:Math.round(n.limit*9)*50})),result=occupantInjury({peakG:w.peakG,ejected:!w.belt,belted:w.belt,bones});for(let name of result.brokenBones){if(d.touched.has(name))continue;let fee=bones.find(b=>b.id===name).cost;d.touched.add(name);d.hits.push([name,fee]);w.bill+=fee;w.total+=fee;w.bones++;w.sum++}w.hits=JSON.stringify(d.hits)}
