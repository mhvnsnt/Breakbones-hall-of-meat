import {parents} from './rigData.js'
import {base} from './alignment.js'
import {load} from './banks.js'
import {pose} from 'lib/motion'
const abc='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/',cache=new Map(),pending=new Set()
function get(f){let n=Math.floor(f/480);if(!cache.has(n)&&!pending.has(n)){pending.add(n);load(n).then(({data})=>{let buf=new Uint8Array(data.length*3/4);for(let i=0;i<buf.length;i++){let k=Math.floor(i*4/3);buf[i]=(64*abc.indexOf(data[k])+abc.indexOf(data[k+1]))>>(4-i%3*2)}cache.set(n,new Int16Array(buf.buffer));pending.delete(n);if(cache.size>12)cache.delete(cache.keys().next().value)})}return cache.get(n)}
function mul([x,y,z,w],[a,b,c,d]){return [w*a+x*d+y*c-z*b,w*b+y*d+z*a-x*c,w*c+z*d+x*b-y*a,w*d-x*a-y*b-z*c]}
const map=[['hips',0,1,25],['spine',2,3],['chest',4,5],['neck',6,7],['head',8],...['left','right'].flatMap((s,i)=>{let a=i*4,b=i*3;return [[s+'UpperArm',9+a,10+a],[s+'LowerArm',11+a],[s+'Hand',12+a,32+i],[s+'UpperLeg',17+a,26+b],[s+'LowerLeg',18+a,27+b],[s+'Foot',19+a,20+a,28+b,34+i]]})]
export function warm(f){get(f)}
export function clearSource(t){if(t.fullRig){for(let [tag] of map)pose(t,tag,0,0,0,0);t.fullRig=null}}
import {frameWorldTransforms} from './bases/abin36.js'
export function drive(t,a,b,v,mode,screenOnly=false){let A=get(a),B=get(b);get(b+30<131834?b+30:b);if(!A||!B)return
 let rig=t.fullRig??=[];t.fullFrame=a
 for(let i=0;i<36;i++){let j=(a%480*36+i)*7,k=(b%480*36+i)*7,q=[],p=[],dot=0;for(let h=0;h<4;h++)dot+=A[j+h]*B[k+h];for(let h=0;h<4;h++)q.push((1-v)*A[j+h]+(dot<0?-v:v)*B[k+h]);let l=Math.hypot(...q);q=l?q.map(x=>x/l):[0,0,0,1];for(let h=4;h<7;h++)p.push(((1-v)*Math.sinh(A[j+h]/3276.6)+v*Math.sinh(B[k+h]/3276.6))/80);let parent=rig[parents[i]],rot=parent?.rotation||[0,0,0,1],delta=mul(mul(rot,[...p,0]),[-rot[0],-rot[1],-rot[2],rot[3]]);rig[i]={p,q,rotation:mul(rot,q),point:p.map((_,k)=>delta[k]+(parent?.point[k]||0))}}
 let floats=new Float32Array(360);for(let j=0;j<36;j++)floats.set([1,1,1,...rig[j].q,...rig[j].p],j*10);let native=frameWorldTransforms(floats,0,parents);for(let j=0;j<36;j++){rig[j].point=native[j].pos;rig[j].rotation=native[j].quat}t.native36=native
 if(screenOnly)return rig;
 for(let [tag,...ids] of map){let q=[0,0,0,1],offset=[0,0,0];for(let id of ids){let [,,,x,y,z,w]=base[id],r=rig[id],d=mul(r.q,[-x,-y,-z,w]);if(d[3]<0)d=d.map(x=>-x);for(let j=0;j<3;j++)offset[j]+=Math.tanh(r.p[j]-base[id][7+j]);if(id>=25||id===0){for(let j=0;j<3;j++)d[j]*=.13;d[3]=1}q=mul(q,d)}let world=rig[ids[0]].point;for(let j=0;j<3;j++)offset[j]+=.18*Math.tanh(world[j]-rig[1].point[j]);let sign=q[3]<0?-1:1,leg=/Leg|Foot/.test(tag);pose(t,tag,...offset.map((o,j)=>Math.tanh(q[j]*sign*2+o*.15)),leg?(mode?.28:.1):tag==='hips'?.13:.38)}
}
