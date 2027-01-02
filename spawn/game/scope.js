import {ahead,chunks,parents,rest} from './rigData.js'
const alpha='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'
function byte(i){let o=Math.floor(i*4/3),b=chunks[Math.floor(o/419328)],p=o%419328,v=(64*alpha.indexOf(b[p])+alpha.indexOf(b[p+1]))>>(4-2*(i%3))&255;return (v>127?v-256:v)/126}
function mul([x,y,z,w],[a,b,c,d]){return [w*a+x*d+y*c-z*b,w*b+y*d+z*a-x*c,w*c+z*d+x*b-y*a,w*d-x*a-y*b-z*c]}
function sampled(tile,id){let points=[],quats=[],f=Math.floor(time.now*9)%12
 for(let i=0;i<36;i++){let j=parents[i],u=(id*12+f)*252+i*7,q=[0,1,2,3].map(k=>byte(u+k)),a=quats[j]||[0,0,0,1],v=rest[i].map((r,k)=>r+Math.sinh(byte(u+4+k)*8)/50);if(i>1&&i<25)v=rest[i].slice();let norm=Math.hypot(...q);q=norm>.01?q.map(n=>n/norm):[0,0,0,1];v.push(0);let b=mul(mul(a,v),[-a[0],-a[1],-a[2],a[3]]);points.push([0,1,2].map(k=>b[k]+(points[j]?.[k]||0)));quats.push(mul(a,q))}
 for(let i=1;i<36;i++){let p=points[i],a=points[1];tile(Math.max(-152,Math.min(145,68*(p[0]-a[0]+.42*(p[2]-a[2])))),Math.max(-85,Math.min(67,-6-63*(p[1]-a[1]))),6,6,'',false,i>=25?'#ff4822':'#efff39')}
}

import {drive} from './sourceRig.js'
let selected=-1,begin=0,scope={}
export function showRig(tile,id,clip){if(selected!==id){selected=id;begin=time.now}
 let u=((time.now-begin)*clip[3])%clip[2],a=Math.floor(u),rig=drive(scope,clip[1]+a,clip[1]+Math.min(clip[2]-1,a+1),u-a,0,true)
 if(!rig){begin=time.now;if(ahead(Math.floor(id*3024/314496)))sampled(tile,id);return}
 let center=rig[1].point,pts=rig.map(({point:p})=>[p[0]-center[0]+.48*(p[2]-center[2]),center[1]-p[1]]),s=64/Math.max(.86,...pts.slice(1,25).map(([x,y])=>Math.max(Math.abs(x)*.5,Math.abs(y))))
 for(let i=0;i<36;i++){let [x,y]=pts[i],q=pts[parents[i]];if(q&&i<25)for(let k=1;k<5;k++)tile((x+(q[0]-x)*k/5)*s,(y+(q[1]-y)*k/5)*s-5,3,3,'',false,'#93cfe3');tile(Math.max(-150,Math.min(150,x*s)),Math.max(-84,Math.min(62,y*s-5)),5,5,'',false,i>=25?'#ff4229':'#efff39')}
 tile(-155,49,84,20,`${a+1} / ${clip[2]}`,false,'#303040',10)
}
