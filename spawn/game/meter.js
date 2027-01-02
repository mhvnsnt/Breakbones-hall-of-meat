import {BI} from 'lib/avatar/person'
import {measureRenderedIK} from './upgradeV167.js'
export const riders=having('walk','player')
const rigSample=new Float32Array(12)
export const buffers={rigSample}
export const passes=[{target:'rigSample',shader:`fn probeRig(r:vec4f,i:u32)->vec4f{for(var j=0u;j<riders_count();j++){let k=riders_k(j);if(player(k)==me()){return vec4f(boneAt(k,array<u32,3>(${BI.rightHand}u,${BI.leftFoot}u,${BI.rightFoot}u)[i]),1.);}}return vec4f(0.);}`}]
let busy=false
on('frame',()=>{if(busy)return;for(let t of riders){let s=t.street;if(t.player!==me||!s||s.drive||s.menu)continue;let h=s.door.at,a=s.door.rotation.y,handle=[h.x+.96*Math.sin(a),h.y+.47,h.z+.96*Math.cos(a)],grabbing=s.jacking&&s.age>1.12&&s.age<1.79,anchor=s.left,plant=anchor&&!anchor.swing&&s.ground&&!s.trans?[anchor.x,t.at.y-.92,anchor.z]:null;if(!plant&&!grabbing)return;busy=true;gpu.readBuffer(rigSample).then(v=>{busy=false;let u=v?.length?v:rigSample;if(!u[3])return;let hand=Array.from(u.slice(0,3)),foot=Array.from(u.slice(4,7));if(plant){let slideM=s.ankle&&anchor===s.prevAnchor?Math.hypot(foot[0]-s.ankle[0],foot[2]-s.ankle[2]):0;s.prevAnchor=anchor;s.ankle=foot;s.floorSample={plant,foot,slideM};s.maxSlip=Math.max(s.maxSlip||0,slideM)}if(grabbing&&s.floorSample){let samples=s.samples??=[];samples.push({...s.floorSample,hand,handle,slideM:s.maxSlip});s.ik=measureRenderedIK(samples)}})}})
