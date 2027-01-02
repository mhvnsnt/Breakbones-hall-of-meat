import {StreamingManager,lodTier,planInstancing,sphereVisible,RENDER_SETTINGS} from './streaming.js'
const lots=[],ring=new StreamingManager(),active=[]
for(let i=0;i<4;i++)for(let j=0;j<9;j++)for(let s of [-1,1]){
 let h=14+i*8+((i*23+j*37+(s+1)*17)%39)
 lots.push({tower:{n:(j+i+(s+1))%3},at:[1,s*(32+i*24+Math.sin(j*31)*4),h/2,20-j*22-i*4],size:[14+3*Math.sin(j*17),h,15+2*Math.sin(i+j)],color:[.77,.058,235+12*j%50]})
}


for(let {key} of planInstancing(lots.map(o=>({key:o.tower.n}))).groups){let group=lots.filter(o=>o.tower.n===key);for(let j=0;j<3;j++)ring.register(key*3+j,0,-j*55,()=>{for(let o of group.slice(j*8,j*8+8)){let [,x,y,z]=o.at;if(!sphereVisible([[0,0,1,RENDER_SETTINGS.cameraFar]],x,y,z,y))continue;o.tower.tier=lodTier(Math.hypot(x,z));active.push(spawn(o))}},.8)}
export function step(){let p=mainCamera?.at;let v=0;for(let t of having('walk'))if(t.player===me)v=-t.walk.speed;ring.update(p?.x||0,p?.z||0,0,v,()=>Date.now());if(p)for(let o of active){let n=lodTier(Math.hypot(p.x-o.at.x,p.z-o.at.z),o.tower.tier);if(n!==o.tower.tier)o.tower.tier=n}}
