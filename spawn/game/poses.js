import {motion,play,stop} from 'lib/motion'
import {PERSON} from 'lib/avatar/motion'
const cycle=.66,pi=Math.PI
const clips=Array.from({length:10},(_,i)=>motion(PERSON,'stunt'+i,i===2?cycle:i===1?.52:2,(p,t)=>{
 const wave=Math.sin(t*pi),a=t*2*pi,spin=i===2?a:0
 const skate=i===0,run=i===1,bike=i===2||i===9,car=i===3,ready=i===8
 p.turn('root',0,0,0);p.turn('hips',0,skate?1.04:0,0)
 p.move('hips',bike?.013*Math.sin(spin):0,skate?-.104+.009*wave:bike?-.115:car?-.138:run?-.017-.025*Math.cos(a*2):ready?-.04:0,skate?.022:bike?.05:car?.02:0)
 const lean=skate?-.34:bike?-.71:car?.07:run?-.37:ready?-.24:i===5?-.8:i===7?-.18:0
 p.turn('spine',lean,skate?-.57:run?.18*Math.sin(a):0,bike?.04*Math.sin(spin):0)
 p.turn('chest',0,0,0);p.turn('neck',-lean*.65,skate?-.48:0,0);p.turn('head',0,0,0)
 for(let s of [-1,1]){
  let n=s===1?'left':'right',u=s*Math.sin(a),v=s*Math.cos(a)
  function hand(x,y,z,pole=.45){p.ik(n+'Hand',-x/1.8,y/1.8,z/1.8);p.pole(n+'Hand',-s*pole,-.06,.27)}
  function foot(x,y,z){p.ik(n+'Foot',-x/1.8,y/1.8,z/1.8);p.pole(n+'Foot',skate?-.45-s*.21:-s*.135,-.15,skate?-.22-s*.38:-.6)}
  if(skate){foot(-.061,-.826,-s*.286);hand(.39*s+.12,-.094+.082*s+.025*wave,-s*.44-.11)}
  if(bike){foot(.162*s,-.746-s*.14*Math.sin(spin),.101-s*.14*Math.cos(spin));hand(s*.308,-.109,-.39)}
  if(car){foot(.156*s,-.54,-.53);hand(.196*s,.127,-.42)}
  if(ready){foot(s*.139,-.798,s*.22);hand(s*.29,-.04,-.23-s*.21)}
  if(run){foot(.113*s,-.795+.15*u*u+.315*Math.max(v,0),.488*u);hand(.245*s,.182-.168*u,-.288-.375*u,.26)}
  if(i===4){foot(.56*s,-.58,.11);hand(.66*s,.76+.06*wave,-.12)}
  if(i===5){foot(.128*s,-.18,-.245);hand(.148*s,-.02,-.446,.28)}
  if(i===6){foot(.073*s,-.8,.014);hand(s*.09,.997,-.134)}
  if(i===7){foot(s===1?.25:-.21,s===1?.16:-.45,s===1?-.742:.168);hand(.56*s,.32+.21*s,.12*s-.164)}
 }
},{loop:true,keys:i===2?65:24}))
export function pose(t,i){
 let w=t.walk
 if(w.speed<.25||w.screen===2||w.screen===3)i=i===1?8:i===2?9:i
 if(t.sportClip!==i){if(t.sportClip>=0)stop(t,clips[t.sportClip],0);if(i>=0)play(t,clips[i],{fade:0});t.sportClip=i;t.sportTime=time.now;t.pedalPaused=null}
 if(i===2&&w.ride)w.ride.gear.crank=(time.now-t.sportTime)*2*pi/cycle
 if(i===9&&w.ride)w.ride.gear.crank=0
}

export function freezeBike(t,paused){
 if(t.sportClip!==2||paused===(t.pedalPaused!=null))return
 if(paused){t.pedalPaused=time.now;play(t,clips[2],{rate:0,fade:0});if(t.walk.ride)t.walk.ride.gear.crank=(time.now-t.sportTime)*2*pi/cycle}
 else{t.sportTime+=time.now-t.pedalPaused;t.pedalPaused=null;play(t,clips[2],{start:t.sportTime,rate:1/cycle,fade:0})}
}
