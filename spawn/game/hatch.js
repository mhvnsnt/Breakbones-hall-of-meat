import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const local=true,schema='bool',shader=material({}, {},0)
export function mesh(m){build(m,g=>{g.color('#ec4929').metalness(.45).box([-.06,0,0],[.06,.68,1.24],.04);g.color('#191830').box([-.07,.55,0],[.07,.64,1.24]);for(let z of [.04,1.2])g.box([-.04,.63,z-.04],[.04,1.24,z+.04]);g.box([-.04,1.2,0],[.04,1.26,1.24]);g.color('#eee2bd').box([-.1,.44,.85],[.1,.5,1.08],.015)})}
