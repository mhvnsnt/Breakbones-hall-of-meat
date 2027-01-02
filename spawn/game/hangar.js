import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const schema={type:'u8'},local=true,shader=material({}, {},0)
export function mesh(m,l,t){build(m,g=>{let k=t.hangar.type,red='#f74418',ink='#152138',gold='#faff38',white='#fff3cd';function b(c,x,y,z,X,Y,Z){g.color(c).box([x-X,y-Y,z-Z],[x+X,y+Y,z+Z],.035)}
if(k===4){b(ink,0,0,0,.079,.21,.08);b(gold,0,.13,0,.085,.035,.084);return}
if(k===3){for(let i=-4;i<=4;i++){g.color(i%2?red:white).sphere([i*.53,3.55-i*i*.047,0],[.42,.38,.98],12);if(i%2===0)g.color(ink).cylinder([i*.53,3.5-i*i*.047,0],[Math.sign(i)*.24,.32,0],.014,.014,5)}return}
if(k===2){b(ink,0,0,0,3.25,.04,.105);b(gold,0,0,0,.105,.04,3.25);return}
g.color(red).sphere([0,1,0],[.81,.71,1.83],24);g.color('#203951').roughness(.16).sphere([0,1.39,-.52],[.76,.72,1.16],24);b(white,0,1.96,-.43,.09,.08,.69);b(red,0,1.2,2.23,.2,.22,1.65);b(ink,0,1.6,3.62,.095,.73,.34);b(gold,0,2.22,3.62,.1,.09,.34);b(white,0,1.26,3.17,1.16,.06,.34)
if(!k)b(white,0,.84,0,3.75,.108,.64);else b(ink,0,2,0,.1,.35,.1)
for(let i of [-1,1]){if(!k){b(red,i*3.5,.92,0,.26,.19,.64);g.color(ink).sphere([i*1.6,.78,0],[.38,.38,1],16)}b(ink,i*.59,.14,0,.084,.084,1.34);b(white,i*.59,.41,0,.06,.28,.08);b(gold,i*.78,1,0,.05,.074,.68)} })}
