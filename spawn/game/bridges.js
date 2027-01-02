import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const schema='bool',local=true,shader=material({}, {},0)
export function mesh(m){build(m,g=>{for(let i=0;i<3;i++){for(let j=0;j<2;j++){for(let h of [0,1]){g.save().translate(h?i*48:24+j*48,0,h?24+j*48:i*48).rotate(0,h?1.5708:0,0);let l=h?12:16;g.color('#434a62').box([-l,-.8,-6],[l,-.02,6]);for(let s of [-1,1]){g.color('#ffb62e').box([-l,0,s*5.5-.08],[l,.08,s*5.5+.08]);for(let x=-l;x<l;x+=4)g.color('#e5e5d1').box([x,0,s*2.5],[x+2,.02,s*2.5+.12])}g.restore()}}}g.color('#39435c').box([-8,-.65,108],[8,0,204])})}
