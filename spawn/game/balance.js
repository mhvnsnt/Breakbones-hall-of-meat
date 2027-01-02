import {drive,clearSource,warm} from './sourceRig.js'
import {rows,idle,blocks,ahead} from './riderBank.js'
import {pose} from 'lib/motion'
const letters='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'
export function sample(f,i){let byte=f*21+i,k=Math.floor(byte/3)*4+byte%3,block=ahead(Math.floor(k/420000)),p=k%420000;if(!block)return 0;let n=(letters.indexOf(block[p])*64+letters.indexOf(block[p+1]))>>(4-byte%3*2)&255;return (n>127?n-256:n)/40}
// Adapted BoneInfo, BoneNode and manager: tagged pose-relative xyz limits, recycled nodes.
// IKChain/manager: update by pivot slot then blend targets. Preserve foot and hand IK.
const slots=[['spine',.34,.33,.32],['chest',.35,.42,.38],['head',.33,.52,.33],['leftUpperArm',.75,.61,.65],['leftLowerArm',.6,.4,.4],['rightUpperArm',.75,.61,.65],['rightLowerArm',.6,.4,.4]]
const pushes=['R_PUSHLSP_HSTR_MONGO_LEFT_CYC1','R_PUSHHSP_HSTR_MONGO_LEFT_CYC1'].map(n=>rows[0].find(a=>a[0]===n))
const tricks=['R_ANTIC_360SHUVIT_N_0_CYC','T_N_KICKFLIP_LOW_DCATCH_OUT1'].map(k=>rows[0].find(r=>r[0]===k))
const pool=[],ready=rows[0].find(v=>v[0]===idle)||rows[0][0]
export function balance(t,i){let w=t.walk,mode=i===8?1:i===13?0:i
 if(mode!==0&&mode!==1){clearSource(t);if(t.chain){for(let n of t.chain){pose(t,n.tag,0,0,0,0);if(pool.length<128)pool.push(n)}t.chain=null}return}
 if(!t.chain)t.chain=slots.map(([tag,...limits])=>Object.assign(pool.pop()||{},{tag,limits,turn:[0,0,0]}))
 let run=w.screen===1,seq=Math.max(0,t.sequences?.[mode]||0),bank=rows[mode*2],poses=rows[mode*2+1],clip=(mode===0&&w.phase===1&&tricks[w.flip===1?1:0])||(!run&&!mode?ready:bank[seq%bank.length]),stance=poses[seq%poses.length],u=Math.max(0,time.now-(t.sportTime??time.now)),f=Math.min(clip[2]-1,(w.phase===1?t.airtime:u)*clip[3]),a=clip[1]+Math.floor(f),b=Math.min(a+1,clip[1]+clip[2]-1),v=f%1
 if(run&&!mode&&!w.phase&&w.speed>1){let push=pushes[Number(w.speed>10)];if(push){warm(push[1]);let j=push[1]+Math.floor((u*push[3])%push[2]);let weight=Math.min(.36,w.speed*.033);for(let slot of [1,3,4,5,6]){let n=t.chain[slot];for(let k=0;k<3;k++)n.turn[k]+=(sample(j,slot*3+k)-n.turn[k])*weight}t.pushMove=push[0]}}
 warm(bank[(mode?w.offTake:w.onTake)%bank.length][1]);t.sourceMove=clip[0];t.sourcePose=stance[0]
 for(let slot=0;slot<7;slot++){let n=t.chain[slot];for(let j=0;j<3;j++){let k=slot*3+j,limit=n.limits[j],target=(sample(a,k)*(1-v)+sample(b,k)*v)*.8+.2*sample(stance[1],k);if(slot===2&&j===1)target+=w.move.right*.34;n.turn[j]+=.25*(Math.max(-limit,Math.min(limit,target))-n.turn[j])}pose(t,n.tag,...n.turn,slot<3?.56:.29)}
 if(run)drive(t,a,b,v,mode);else clearSource(t)
}
