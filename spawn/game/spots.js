import {VENUES,venueAt,venueLanding} from './upgradeV167.js'
import {build,material} from 'lib/mesh'
import {cue} from './crack.js'
export {attributes} from 'lib/mesh'
export const local=true,schema={kind:'u8',snapped:'bool'},shader=material({}, {},0)
export function mesh(m,l,t){build(m,g=>{let i=t.spots.kind,w=4-i*.48,h=[3,7,11][i],c=['#eaff29','#31fbd9','#ff5628'][i];for(let s of [-1,1]){let x=s*w;g.color('#272337').cylinder([x,-h,0],[x,h,0],.12,.12,8);for(let k=-h;k<h;k++)g.color(c).cylinder([x,k,0],[x,k+.2,0],.135,.135,8);g.color(c).emissive(c,.55).box([x-.19,h-.55,-.19],[x+.19,h+.2,.19],.06);g.emissive('#000',0)}
 g.color(c);if(i===1)g.tube(Array.from({length:25},(_,j)=>[w*Math.cos(j*Math.PI/24),-h-1.5*Math.sin(j*Math.PI/24),0]),.21,8);else for(let k=0;k<=i;k++)g.cylinder([-w,-h-k*.38,0],[w,-h-k*.38,0],.12,.12,8)
 if(!t.spots.snapped)for(let k=0;k<16;k++){let x=w*(k/8-1);g.color(k%2?c:'#18162e').box([x,-.05,-.02],[x+w/8,.07,.02])}
})}
export function clearLine(t){for(let a of t.tape||[])destroy(a.o);t.tape=[]}
export function setLine(t){clearLine(t);t.tape=['rooftop-lip','bowl','street-rail'].map((id,i)=>({id,min:[25000,75000,82500][i],o:spawn({spots:{kind:i},at:[1,0,[19.9,21,20][i],[-14,-23,-34][i]],passable:true})}));t.prevSpot=null}
export function crossings(t){let p=t.at,v=t.prevSpot;t.prevSpot=[p.x,p.y,p.z];if(!v)return;for(let [i,a] of t.tape.entries()){let q=a.o.at;if(a.hit||v[2]<q.z||p.z>q.z||p.z===v[2])continue;let u=(q.z-v[2])/(p.z-v[2]),x=v[0]+(p.x-v[0])*u,y=v[1]+(p.y-v[1])*u;if(Math.abs(x)>4.22-i*.48||Math.abs(y-q.y)>[3,7,11][i]||Math.hypot(p.z-v[2],p.x-v[0])<.001)continue;let zone=VENUES[i],box=zone.box;a.site=venueAt([x,zone.floorY+(y-q.y+1)*.2,(box[2]+box[5])/2]);if(!a.site)continue;a.scale=venueLanding(a.site,Math.abs(y-q.y)).billScale;a.hit=true;a.o.spots.snapped=true;cue('target')}}
