import { createChassis, stepSoftBody, occupantInjury, ejectionCheck } from '../softbody.mjs';
let fail=0; const ck=(n,c)=>{console.log(n,c?'PASS':'FAIL'); if(!c)fail++;};
// Drop chassis 3m: crumples (strain>0), settles on ground, finite.
const sb=createChassis({occupant:true}); sb.nodes.forEach(n=>{n.pos[1]+=3;});
let peakVy=0;
for(let t=0;t<3;t+=1/60){ const vy=sb.nodes[8].vel[1]; stepSoftBody(sb,1/60);
  peakVy=Math.max(peakVy,Math.abs(sb.nodes[8].vel[1]-vy)/(1/60)/9.81); }
console.log('maxStrain',sb.maxStrain.toFixed(3),'brokenBeams',sb.brokenBeams,'occupantY',sb.nodes[8].pos[1].toFixed(2),'peakG~',peakVy.toFixed(1));
ck('finite',sb.nodes.every(n=>n.pos.every(Number.isFinite)));
ck('crumple strain recorded',sb.maxStrain>0.01);
ck('settles above ground',sb.nodes.every(n=>n.pos[1]>=-0.01));
// Hard frontal: slam into wall via fixed front nodes velocity reversal proxy —
// injury mapping direct:
const bones=[{id:'skull',cost:42000,breakImpulse:22},{id:'l_radius',cost:9500,breakImpulse:12},{id:'spine',cost:75000,breakImpulse:24}];
const inj=occupantInjury({peakG:16,ejected:true,belted:false,bones});
console.log('injury',JSON.stringify(inj));
ck('ejected injury breaks bones + bill',inj.brokenBones.length>=2&&inj.bill>0);
ck('belted reduces effective g',occupantInjury({peakG:16,belted:true,bones}).effectiveG<16);
ck('ejection unbelted high deltaV',ejectionCheck({deltaV:14,belted:false})===true);
ck('no ejection belted',ejectionCheck({deltaV:14,belted:true})===false);
process.exit(fail?1:0);
