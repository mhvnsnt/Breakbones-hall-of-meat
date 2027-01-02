import {cameraFrustumPlanes,sphereVisibleReal,lodByCamera} from './nextWave.js'
import {StreamingManager,lodTier,planInstancing,sphereVisible,RENDER_SETTINGS} from './streaming.js'
const lots=[],ring=new StreamingManager(),active=[]
for(let i=0;i<4;i++)for(let j=0;j<9;j++)for(let s of [-1,1]){
 let h=14+i*8+((i*23+j*37+(s+1)*17)%39)
 lots.push({tower:{n:(j+i+(s+1))%3},at:[1,s*(32+i*24+Math.sin(j*31)*4),h/2,20-j*22-i*4],size:[14+3*Math.sin(j*17),h,15+2*Math.sin(i+j)],color:[.77,.058,235+12*j%50]})
}


for(let {key} of planInstancing(lots.map(o=>({key:o.tower.n}))).groups){let group=lots.filter(o=>o.tower.n===key);for(let j=0;j<3;j++)ring.register(key*3+j,0,-j*55,()=>{for(let o of group.slice(j*8,j*8+8)){let [,x,y,z]=o.at;if(!sphereVisible([[0,0,1,RENDER_SETTINGS.cameraFar]],x,y,z,y))continue;o.tower.tier=Math.min(2,lodTier(Math.hypot(x,z)));active.push(spawn(o))}},.8)}
// Prewarm the whole short corridor. Keep the silhouette and trim stable across the run.
let last=0,pops=0
export function step(){if(active.length<lots.length)ring.update(0,-55,0,0,()=>0);let e=mainCamera;if(!e||time.now-last<.1)return;last=time.now;let c=[e.at.x,e.at.y,e.at.z],fov=Math.atan(Math.tan(e.camera/2)*canvas.width/canvas.height)*360/Math.PI,planes=cameraFrustumPlanes(c,e.rotation.y*180/Math.PI,Math.min(166,fov+30));let drawn=0
 for(let o of active){let p=[o.at.x,o.at.y,o.at.z],d=Math.hypot(c[0]-p[0],c[2]-p[2]),visible=d<560&&(d<240||Math.abs(e.rotation.x)>.54||sphereVisibleReal(planes,p,o.size.y+21));let tier=lodByCamera(c,p,o.rank||0);o.rank=tier;if(visible){drawn++;if(o.hidden&&sphereVisibleReal(cameraFrustumPlanes(c,e.rotation.y*180/Math.PI,fov),p,0))pops++}o.hidden=!visible;let level=visible?tier:3;if(o.tower.tier!==level)o.tower.tier=level}
 e.skyAudit=[drawn,pops]}
