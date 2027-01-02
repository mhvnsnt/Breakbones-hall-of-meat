import {box} from 'lib/boxes/fit'
import {scrubScale} from './bulletTimeDecomp.js'
const keys={copyShot:'KeyE',fogUp:'Period',fogDown:'Comma',watchKey:'F7',shiftKey:'ShiftLeft',fps:'KeyF',freeze:'F6',fly:'F8',upKey:'KeyQ',downKey:'KeyZ',slow:'KeyT',wide:'BracketLeft',tight:'BracketRight',film:'NumpadMultiply',prev:'ArrowLeft',next:'ArrowRight',enter:'Enter',erase:'Backspace',l:'KeyL',c:'KeyC',sep:'Space',...Object.fromEntries(Array.from({length:10},(_,i)=>['num'+i,'Digit'+i]))}
export const inputs=Object.fromEntries(Object.keys(keys).map(k=>[k,'button'])),bindings=keys
let badge=box('')
export function command(t,tile){let w=t.walk;t.line??='';for(let [k,v] of Object.entries({l:'l',c:'c',pause:'p',fps:'f',a:' ',...Object.fromEntries(Array.from({length:10},(_,i)=>['num'+i,i]))}))if(w[k].pressed)t.line=(t.line+v).slice(-15);if(w.erase.pressed)t.line=t.line.slice(0,-1);tile(-164,119,328,37,'> '+(t.line||'l 0 2   /   cp 1   /   f')+'    ↵',false,'#282839',12);if(!w.enter.pressed)return false;let [op,a,b]=t.line.trim().split(/ +/);t.line='';if(op==='f'){t.first=!t.first;return true}let lev=op==='l'?Number(a)+1:w.level,n=Number(op==='l'?b:a);if(['cp','l'].includes(op)&&lev>=1&&lev<=w.record&&[0,1,2].includes(n)){w.level=lev;t.jumpTo=n;return true}return false}
export function direct(t,dt){let w=t.walk;badge.style='display:none';if(w.screen!==1||w.home.pressed||w.reset.pressed){t.fly=null;t.freeze=t.slow=t.first=false;t.zoom=0;t.rec=0;t.mist=0;t.spectating=null;return dt}
 if(w.freeze.pressed)t.freeze=!t.freeze;if(w.slow.pressed)t.slow=!t.slow;if(w.fps.pressed)t.first=!t.first
 if(w.fly.pressed)t.fly=t.fly?null:[mainCamera.at.x,mainCamera.at.y,mainCamera.at.z,mainCamera.rotation.x,mainCamera.rotation.y];t.zoom=Math.max(-.36,Math.min(.6,(t.zoom||0)+dt*(Number(w.wide.held)-Number(w.tight.held))+(t.fly?pointer.wheel*.0004:0)))
 if(w.watchKey.pressed){let others=[...having('walk')].filter(o=>o!==t);t.spectating=others[others.indexOf(t.spectating)+1]||null}
 t.mist=Math.max(0,Math.min(.09,(t.mist||0)+dt*.04*(Number(w.fogUp.held)-Number(w.fogDown.held))))
 if(w.film.pressed){t.rec=((t.rec||0)+1)%3;if(t.rec===1){t.tape=[];t.marks=[];t.copyStatus=null;t.practice=true}if(t.rec===2){t.pos=t.cursor=t.tape.length-1;t.rate=0}if(!t.rec&&t.tape.length){restore(t,t.tape.at(-1));t.fly=null}}
 if(t.rec===1&&t.tape.length<3600)t.tape.push(snapshot(t));if(t.rec===2&&t.tape.length){
 if(w.copyShot.pressed){let data=JSON.stringify({course:w.course,frames:t.tape,marks:t.marks});t.copyStatus='COPY FAILED';try{navigator.clipboard.writeText(data).then(()=>t.copyStatus='COPIED',()=>{})}catch{}}
 let speed=scrubScale(w.shiftKey.held?1:w.move.forward);if(w.a.pressed)t.rate=t.rate?0:w.shiftKey.held?-1:1;let seek=Number(w.next.held)-Number(w.prev.held);if(seek)t.rate=0;t.pos=Math.max(0,Math.min(t.tape.length-1,t.pos+(seek||t.rate)*speed));t.cursor=Math.round(t.pos);restore(t,t.tape[t.cursor]);
 for(let i=1;i<=9;i++)if(w['num'+i].pressed){let f=t.fly||view(mainCamera);t.marks[i]=[t.cursor,...f,mainCamera.camera];t.fly=null}
 }
 if(t.fly){let f=t.fly;f[4]-=pointer.dx*.004;f[3]=Math.max(-1.56,Math.min(1.56,f[3]-pointer.dy*.004));let c=Math.cos(f[4]),s=Math.sin(f[4]);f[0]+=dt*12*(c*w.move.right-s*w.move.forward);f[1]+=dt*12*(Number(w.upKey.held)-Number(w.downKey.held));f[2]-=dt*12*(s*w.move.right+c*w.move.forward)}
 if(t.mist||t.spectating||t.freeze||t.first||t.fly||t.slow||t.rec){t.practice=true;badge.style='position:absolute;bottom:19%;left:3%;max-width:90%;z-index:80;background:#191924;padding:7px;color:#efff39;font:bold 12px Arial';badge.text='PRACTICE   '+(t.rec===2?'◀ '+t.cursor+' / '+t.tape.length+' ▶   SPACE PLAY    '+t.marks.filter(Boolean).length+' KEYS   '+(t.copyStatus||'E COPY'):t.rec?'● REC ':'')+(t.fly?'FREE Q/Z ':t.first?'POV ':'')+(t.freeze?'FROZEN ':t.slow?'½ SPEED ':'')+'   M EXIT'}return t.freeze||t.rec===2||t.fly?0:t.slow?dt*.5:dt}
export function lens(t,e){if(t.walk.screen!==1)return;let f=t.fly;if(t.rec===2&&!f){let K=t.marks.filter(Boolean).sort((a,b)=>a[0]-b[0]);if(K.length){let a=K.filter(x=>x[0]<=t.cursor).at(-1)||K[0],b=K.find(x=>x[0]>t.cursor)||a,u=Math.max(0,(t.cursor-a[0])/(b[0]-a[0]||1));f=a.slice(1).map((x,i)=>x+(b[i+1]-x)*u);e.camera=f[5]}}
 if(t.spectating?.walk){let p=t.spectating.at;f=[p.x,p.y+3,p.z+4,-.58,0]}
 if(f){e.at=[1,...f.slice(0,3)];e.rotation=[f[3],f[4],0]}else if(t.first){e.at=[1,t.at.x,t.at.y+.67,t.at.z-.5];e.rotation=[-.25,0,0]}e.camera=Math.max(.45,e.camera+(t.zoom||0))}

function view(o){return [o.at.x,o.at.y,o.at.z,o.rotation.x,o.rotation.y,o.rotation.z]}
function snapshot(t){let g=t.walk.ride||t.loose;return [[...view(t),t.rotation.z],g?.gear?[...view(g),g.rotation.z]:null,t.doll?.nodes.map(n=>n.p.slice())]}
import {dress as redress} from './anatomy.js'
function restore(t,[a,b,n]){t.at=[1,...a.slice(0,3)];t.rotation=a.slice(3);let g=t.walk.ride||t.loose;if(g?.gear&&b){g.at=[1,...b.slice(0,3)];g.rotation=b.slice(3)}if(n&&t.doll){n.forEach((p,i)=>{for(let j=0;j<3;j++)t.doll.nodes[i].p[j]=p[j]});redress(t,t.doll)}}
