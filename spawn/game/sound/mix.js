// Short, cached foley: filtered tire hiss, hard urethane chatter and resonant spring.
const bank={}
function foley(name,len,loop=false){return c=>{
 let b=bank[name];if(!b){let hz=c.sampleRate;b=bank[name]=c.createBuffer(1,Math.floor(hz*len),hz);let v=b.getChannelData(0),seed=1234,l=0,h=0
 for(let i=0;i<v.length;i++){let t=i/hz,u=t/len;seed=16807*seed%2147483647;let n=seed/1073741824-1;l+=.041*(n-l);h+=.23*(n-h);let f=h-l,S=x=>Math.sin(6.283185*x),E=x=>Math.exp(-x*t),y=0
 if(name==='tire')y=(l*.93+.22*f)*(.81+.18*S(u*7))
 if(name==='deck')y=(.5*f+.48*l+.12*n)*(.69+.17*S(u*33)+.12*S(u*79))+.23*f*Math.pow(Math.max(0,S(u*11)),8)
 if(name==='rush')y=(l*2+.55*f)*Math.sin(Math.PI*u)**2
 if(name==='sole')y=(.43*S(114*t+17*t*E(26))+f)*E(33)+.48*n*E(120)+.26*f*Math.sin(Math.PI*u)**2
 if(name==='pop')y=(.33*S(420*t)+.23*S(712*t)+n*.61)*E(61)+.41*S(190*t)*E(33)
 if(name==='spring')y=(.23*S(237*t+4*S(6*t)*E(6))+.11*S(561*t+3*S(5*t)))*E(8)+(.5*S(103*t)+.5*n)*E(38)
 if(name==='hub')y=(.22*S(1560*t)+.26*S(861*t)+.5*n)*E(146)
 v[i]=y*Math.min(1,500*t,500*(len-t))}}
 let a=c.createBufferSource();a.buffer=b;a.loop=loop;a.start();return a}}
export const sounds={tire:foley('tire',1,true),deck:foley('deck',1,true),rush:foley('rush',.42),sole:foley('sole',.19),spring:foley('spring',.48),pop:foley('pop',.18),hub:foley('hub',.065)}
