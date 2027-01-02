import {shapes} from './shapes.js'
import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const schema='u8'
export const surfaces={iron:'cdn/texture-iron.png.pbr.json'}
export const shader=material(surfaces,{},0,{recolor:['iron']})
export function mesh(m,lod,t){let i=t.relic,[v,f]=shapes[i];build(m,g=>{g.surface('iron',1).roughness(.44).metalness(.35);for(let j=0;j<f.length;j+=3){let a=v[f[j]],b=v[f[j+1]],c=v[f[j+2]];g.color((a[1]+b[1]+c[1])/3<.1?'#23334a':null);g.tri(a,b,c)}})}
