import {route,courses} from './routes.js'
let pieces=[];let last=-1,building
const dims=[[-101.12720608711243, 126.0, 27.490598678588867, 217.74558782577515], [-101.12720608711243, 125.99845886230469, 27.490598678588867, 217.74558782577515], [-101.18966841697693, 126.0052261352539, 37.44969177246094, 217.62066316604614], [-101.29063010215759, 126.0, 21.53964614868164, 217.41873979568481], [-102.84359955787659, 125.99845886230469, 21.059646606445312, 214.31280088424683], [-103.5, 125.99415969848633, 40.043190002441406, 213.0], [-98.6771912574768, 123.7722282409668, 104.0, 216.85344219207764], [-78.17399597167969, 126.0, 22.979646682739258, 162.34799194335938]]
export function stands(i){if(last===i)return;last=i;for(let o of pieces)destroy(o);pieces=[];function add(o){o.stadium.tour=last;o.passable=true;pieces.push(spawn(o))}add({stadium:{kind:0},at:[1,0,0,0]});
for(let s of [-1,1])for(let i=0;i<6;i++)add({stadium:{kind:1},at:[1,0,0,-23-i*13],rotation:[0,s<0?Math.PI:0,0],passable:true})
route(i);for(let [x,z,,, ,name] of courses[i])add({stadium:{kind:name==='Cross'?2:3},at:[1,x,0,z]})
if(building)destroy(building);let [z,...size]=dims[i];building=spawn({['venue'+i]:true,at:[1,0,0,z],rotation:[0,Math.PI,0],size,passable:true})}
