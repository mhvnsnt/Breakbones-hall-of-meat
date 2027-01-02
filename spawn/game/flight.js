const fetchers=[()=>import('./moves0.js'),()=>import('./moves1.js'),()=>import('./moves2.js'),()=>import('./moves3.js'),()=>import('./moves4.js'),()=>import('./moves5.js'),()=>import('./moves6.js'),()=>import('./moves7.js')], streams=[],busy=[]
export function ahead(i){if(fetchers[i]&&!busy[i]){busy[i]=true;fetchers[i]().then(m=>streams[i]=m.data)}return streams[i]}
import {bank} from './bank.js'
import {pose} from 'lib/motion'
import {sample} from './balance.js'
import {rows} from './riderBank.js'
const panic=['G_BODYTWEAK_BR_CYC_FLAIL','G_BODYTWEAK_NB_CYC_FLAIL','G_BODYTWEAK_NB_CYC_FLAIL_H'].map(n=>rows.flat().find(c=>c[0]===n))
const blocks=streams,alphabet='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'
const names=['hips','spine','chest','neck','head',...['left','right'].flatMap(s=>['UpperArm','LowerArm','Hand','UpperLeg','LowerLeg','Foot'].map(k=>s+k))]
export function cast(t,active){
 let upcoming=bank[((t.take??(t.walk.level*31+t.walk.mode*7))+1)%bank.length];ahead(Math.floor(upcoming[1]/337500));ahead(Math.floor((upcoming[1]+upcoming[2]*68-1)/337500))
 if(!active){if(t.reel){for(let n of names)pose(t,n,0,0,0,0);t.reel=null}return}
 if(!t.walk.styled){
 let track=panic[t.walk.mode===1?1:t.walk.up< -6?2:0],u=t.airtime*track[3]%(track[2]-1),f=track[1]+Math.floor(u),v=u%1
 t.reel={id:-1,name:track[0],frame:Math.floor(u)}
 for(let b=0;b<17;b++){
 let slot=[-1,0,1,-1,2,3,4,-1,-1,-1,-1,5,6,-1,-1,-1,-1][b],r=[0,0,0],s=b<11?-1:1,a=t.airtime*9+s*1.57
 if(slot>=0)for(let i=0;i<3;i++){let j=slot*3+i;r[i]=.68*Math.sin(sample(f,j)*(1-v)+sample(f+1,j)*v)}
 if(b===5||b===11){r[2]+=s*(.69+.64*Math.sin(a));r[0]+=.75*Math.cos(a)}
 if(b===8||b===14)r=[.57*Math.sin(a)+.28,0,.25*s];if(b===9||b===15)r=[-.62-.46*Math.cos(a),0,0]
 pose(t,names[b],...r,.89)
 }return}
 let id=(t.take||0)%bank.length,[name,start,count,hit]=bank[id]
 if(!ahead(Math.floor(start/337500))||!ahead(Math.floor((start+count*68-1)/337500)))return
 if(t.reel?.id!==id){let buf=new Int8Array(count*68);for(let j=0;j<buf.length;j++){let k=start+j,o=Math.floor(k*4/3),p=o%450000,b=Math.floor(o/450000),a=alphabet.indexOf(blocks[b][p]),c=alphabet.indexOf(blocks[b+(p===449999?1:0)][(p+1)%450000]);buf[j]=(a*64+c)>>(4-2*(k%3))}t.reel={id,buf,name}}
 let u=Math.min(1,t.airtime/Math.min(1.95,count/60)),f=u*(count-1),i=Math.floor(f),j=Math.min(i+1,count-1),w=t.walk.styled?.24:.99
 t.reel.frame=i
 for(let b=0;b<17;b++){
 let a=i*68+b*4,c=j*68+b*4,q=t.reel.buf,h=f-i,d=0;for(let k=0;k<4;k++)d+=q[a+k]*q[c+k];let r=[0,1,2,3].map(k=>q[a+k]*(1-h)+q[c+k]*h*(d<0?-1:1)),l=Math.hypot(...r)||1,[x,y,z,v]=r.map(n=>n/l)
 pose(t,names[b],Math.asin(Math.max(-1,Math.min(1,2*(v*x-y*z)))),Math.atan2(2*(x*z+y*v),1-2*(x*x+y*y)),Math.atan2(2*(x*y+z*v),1-2*(x*x+z*z)),w)
 }
 if(hit&&i>=hit&&!t.reel.contact){t.reel.contact=true;t.rotation.z+=.12}
}
