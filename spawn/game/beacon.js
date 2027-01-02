import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const schema='bool',local=true,shader=material({}, {},0)
export function mesh(m){build(m,g=>{g.color('#ffd335').emissive('#ff8844',1).torus([0,.03,0],[0,1,0],1,.06,24);g.cylinder([0,0,0],[0,4,0],.026,.01,6);g.rotate(0,0,.785);g.box([1.8,1.8,-.08],[2.52,2.52,.08],.06);g.color('#181328').emissive('#000',0).box([1.96,1.96,-.09],[2.36,2.36,.09])})}
