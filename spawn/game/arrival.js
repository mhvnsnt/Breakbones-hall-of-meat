import {sound} from 'lib/sound'
export const schema='bool';export const local=true
// Two grandstand cannons send ticket stubs up and out over the start. The center lane stays open.
let t=0,burst=false,ring=[]
export function step(dt){t+=dt;if(t<2.7||t>10.5)return
 if(!ring.length){for(let i=0;i<128;i++){let s=i%2?1:-1;ring.push(spawn({arrival:true,passable:true,ends:time.now+8,at:[1,7.7*s,19,-14],rotation:[0,0,i],size:[.12+(i%4)*.023,.42,.021],color:[[.92,.21,107],[.74,.19,36],[.94,.038,120],[.85,.14,192]][i%4],'shape/box':true}))}sound('cdn/sfx-metallic-wind-up-rising-whirr.mp3',null,{gain:.18})}
 let u=Math.max(0,t-5.3);if(u&&!burst){burst=true;for(let s of [-1,1])spawn({arrival:true,ends:time.now+1,passable:true,at:[1,s*7.2,21,-14],color:[.8,.13,64],'light/lamp':{intensity:340,range:10},'fx/emit':{kind:'sparkBurst'}});sound('cdn/sfx-huge-ice-glass-shattering-clatter.mp3',null,{gain:.16})}
 ring.forEach((b,i)=>{let s=i%2?1:-1,a=i*2.4+Math.min(5.3,t)*1.6,r=Math.min(1,(t-2.7)*.56)*(1.2+2*(i%25)/25)+u*1.45;b.at.x=s*(7.3+Math.cos(a)*r);b.at.y=Math.max(17.5,19+Math.min(5.3,t-2.7)*2+Math.sin(a)*r+u*(3+i%7)-2.9*u*u);b.at.z=-14+Math.sin(i)*.7+u*(1+i%4);b.rotation.z=a+1.57+u*i%7;b.rotation.x=u*3})}
