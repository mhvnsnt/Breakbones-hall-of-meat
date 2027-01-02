import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const shader=material({}, {},0)
export const schema='bool'
export function mesh(m){build(m,g=>{g.color('#acebff').roughness(.09).metalness(.55).box([-.044,-.032,-.007],[.044,.032,.007],.005)})}
export function step(t,dt){let v=t.launch;if(!v)return;t.at.x+=v[0]*dt;t.at.y+=v[1]*dt;t.at.z+=v[2]*dt;v[1]-=9.81*dt;t.rotation.x+=dt*v[0]*4;t.rotation.y+=dt*13}
