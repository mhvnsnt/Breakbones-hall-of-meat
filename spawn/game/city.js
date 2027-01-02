import {cameraFrustumPlanes,sphereVisibleReal,lodByCamera} from './nextWave.js'
import {StreamingManager,lodTier,planInstancing,sphereVisible,RENDER_SETTINGS} from './streaming.js'
const lots=[],ring=new StreamingManager(),active=[]
for(let i=0;i<4;i++)for(let j=0;j<9;j++)for(let s of [-1,1]){
 let h=14+i*8+((i*23+j*37+(s+1)*17)%39)
 lots.push({tower:{n:(j+i+(s+1))%3},at:[1,s*(32+i*24+Math.sin(j*31)*4),h/2,20-j*22-i*4],size:[14+3*Math.sin(j*17),h,15+2*Math.sin(i+j)],color:[.77,.058,235+12*j%50]})
}


// Three permanent GPU batches; hardware clips per instance. No residency churn on camera turns.
let misses=0,ready=false
export function step(){if(!ready){ready=true;for(let n=0;n<3;n++)active.push(spawn({tower:{n,tier:0},at:[1,0,0,0],color:[.77,.058,254],passable:true}))}
 let e=mainCamera;if(e){let count=0;for(let b of having("tower"))count+=24;if(count===72)e.skyReady=true;else if(e.skyReady)misses++;e.skyAudit=[count,misses]}}
