import {balance} from './balance.js'
import {cast} from './flight.js'
const fbx=[[0.65099, 0.82479, 0.69289, 1.44272], [0.64889, 0.82206, 0.68617, 1.43925], [0.64591, 0.81895, 0.67701, 1.43451], [0.64233, 0.81577, 0.66679, 1.42924], [0.63889, 0.81354, 0.65796, 1.42479], [0.63623, 0.81252, 0.65116, 1.42167], [0.63468, 0.8125, 0.64632, 1.41993], [0.63414, 0.81281, 0.64324, 1.4194], [0.63436, 0.81296, 0.64163, 1.41987], [0.63502, 0.81261, 0.6413, 1.42105], [0.63587, 0.81176, 0.64216, 1.42267], [0.63687, 0.81066, 0.64409, 1.4246], [0.63816, 0.80961, 0.64674, 1.42675], [0.63988, 0.80884, 0.64973, 1.42913], [0.64208, 0.80869, 0.65299, 1.43178], [0.64462, 0.80945, 0.65684, 1.43474], [0.64724, 0.81115, 0.66164, 1.43788], [0.64969, 0.81336, 0.66746, 1.441], [0.65188, 0.81562, 0.67397, 1.44388], [0.65381, 0.81773, 0.68058, 1.44641], [0.65543, 0.81978, 0.68668, 1.44851], [0.65661, 0.82181, 0.6919, 1.45006], [0.6572, 0.82366, 0.69613, 1.45095], [0.65721, 0.82512, 0.69923, 1.45113], [0.65681, 0.82623, 0.70109, 1.45076], [0.65623, 0.82727, 0.70186, 1.45008], [0.6556, 0.82827, 0.70189, 1.44923], [0.6548, 0.82877, 0.70123, 1.44813], [0.65377, 0.82839, 0.69978, 1.44675], [0.65251, 0.82718, 0.69729, 1.44513], [0.65099, 0.82479, 0.69289, 1.44272]]
import {motion,play,stop} from 'lib/motion'
import {PERSON} from 'lib/avatar/motion'
const rideTrack=[[0.9001, 1.344, 1.439], [0.8998, 1.3432, 1.4393], [0.8997, 1.3426, 1.4395], [0.8997, 1.3426, 1.4396], [0.8998, 1.3431, 1.4395], [0.8999, 1.3435, 1.4392], [0.9001, 1.3433, 1.4386], [0.9004, 1.3426, 1.4382], [0.9008, 1.3419, 1.4379], [0.9012, 1.3411, 1.4368], [0.9014, 1.3409, 1.4349], [0.9016, 1.3416, 1.4327], [0.9019, 1.3418, 1.431], [0.902, 1.341, 1.4307], [0.902, 1.3402, 1.4322], [0.9019, 1.3408, 1.434], [0.9016, 1.3427, 1.4353], [0.9014, 1.3447, 1.4363], [0.9012, 1.3459, 1.4372], [0.901, 1.3456, 1.4377], [0.9008, 1.3446, 1.4379], [0.9006, 1.3443, 1.4383], [0.9004, 1.3445, 1.4386], [0.9001, 1.344, 1.439]]
const cycle=.66,pi=Math.PI
const clips=Array.from({length:14},(_,i)=>motion(PERSON,'stunt'+i,i===12?.29:i===11?.55:i===2?cycle:i===1?.52:2,(p,t)=>{
 let f=(1-Math.cos(2*pi*t))*.5*(rideTrack.length-1),i0=Math.floor(f),h=rideTrack[i0].map((v,j)=>Math.min(.14,Math.max(-.14,v+(rideTrack[Math.min(i0+1,rideTrack.length-1)][j]-v)*(f-i0)-rideTrack[0][j])))
 let key=fbx[Math.round(t*30)];for(let j=0;j<3;j++)h[j]+=key[j]-fbx[0][j]
 const wave=Math.sin(t*pi),a=t*2*pi,spin=i===2?a:0
 const skate=i===0||i>=12,run=i===1,bike=i===2||i===9,car=i===3,ready=i===8
 p.turn('root',0,0,0);p.turn('hips',0,skate?1.04:0,0)
 p.move('hips',bike?.013*Math.sin(spin):0,skate?-.104+.23*h[0]:bike?-.115:car?-.138:run?-.017-.025*Math.cos(a*2):ready?-.04:0,skate?.022:bike?.05:car?.02:0)
 const lean=skate?-.34:bike?-.71:car?.07:run?-.37:ready?-.24:i===5?-.8:i===7?-.18:0
 p.turn('spine',lean,skate?-.57:run?.18*Math.sin(a):0,bike?.07*Math.sin(spin):0)
 p.turn('chest',0,0,0);p.turn('neck',-lean*.65,skate?-.48:0,0);p.turn('head',0,0,0)
 for(let s of [-1,1]){
  let n=s===1?'left':'right',u=s*Math.sin(a),v=s*Math.cos(a)
  function hand(x,y,z,pole=.45){p.ik(n+'Hand',-x/1.8,y/1.8,z/1.8);p.pole(n+'Hand',-s*pole,-.06,.27)}
  function foot(x,y,z){p.ik(n+'Foot',-x/1.8,y/1.8,z/1.8);p.pole(n+'Foot',skate?-.45-s*.21:-s*.135,-.15,skate?-.22-s*.38:-.6)}
  if(skate){let kick=i===12&&s<0?wave:0;foot(-.061+.32*kick,-.826-.12*kick+(i===13?.164:0),-s*.286-.34*kick*Math.cos(pi*t));hand(.39*s+.12,-.094+.082*s+.55*h[s>0?1:2],-s*.44-.11)}
  if(bike){foot(.162*s,-.746-s*.14*Math.sin(spin),.101-s*.14*Math.cos(spin));hand(s*.308,-.109,-.39)}
  if(car){foot(.156*s,-.54,-.53);hand(.196*s,.127,-.42)}
  if(ready){foot(s*.139,-.798,s*.22);hand(s*.29,-.04,-.23-s*.21)}
  if(i===11){foot(.176*s,-.63+s*.137*Math.sin(a),s*.137*Math.cos(a));hand(s*.677,.32+.19*u,-.084)}
  if(i===10){foot(.142*s,-.82,-.09);hand(.222*s,.08,-.284)}
  if(run){foot(.113*s,-.795+.15*u*u+.315*Math.max(v,0),.488*u);hand(.245*s,.182-.168*u,-.288-.375*u,.26)}
  if(i===4){foot(.56*s,-.58,.11);hand(.66*s,.76+.06*wave,-.12)}
  if(i===5){foot(.128*s,-.18,-.245);hand(.148*s,-.02,-.446,.28)}
  if(i===6){foot(.073*s,-.8,.014);hand(s*.09,.997,-.134)}
  if(i===7){foot(s===1?.25:-.21,s===1?.16:-.45,s===1?-.742:.168);hand(.56*s,.32+.21*s,.12*s-.164)}
 }
},{loop:true,keys:i===2||i===11?65:24}))
export function pose(t,i){
 cast(t,i>=4&&i<=7)
 let w=t.walk
 if(w.speed<.25||w.screen===2||w.screen===3)i=i===1?8:i===2?9:i
 if(t.sportClip!==i){if(t.sportClip>=0)stop(t,clips[t.sportClip],0);if(i>=0)play(t,clips[i],{fade:0});t.sportClip=i;t.sportTime=time.now;t.pedalPaused=null}
 if(i===2&&w.ride){let crank=(time.now-t.sportTime)*2*pi/cycle;w.ride.gear.crank=crank
 // Bmx.h separates sprint lean and pedal angles from crank rotation.
 w.ride.gear.sprint=Math.min(1,w.speed/18);w.ride.gear.pedalL=crank;w.ride.gear.pedalR=crank+pi}
 if(i===11&&w.ride){let g=w.ride.gear,still=w.screen!==1||w.speed<.25
 if(still&&t.pedalPaused==null){t.pedalPaused=time.now;play(t,clips[11],{rate:0,fade:0})}
 if(!still&&t.pedalPaused!=null){t.sportTime+=time.now-t.pedalPaused;t.pedalPaused=null;play(t,clips[11],{start:t.sportTime,rate:1/.55,fade:0})}
 g.crank=g.spin=((t.pedalPaused??time.now)-t.sportTime)*2*pi/.55}
 balance(t,i===12?0:i)
 if(i===9&&w.ride){w.ride.gear.crank=0;w.ride.gear.sprint=0}
}

export function freezeBike(t,paused){
 if(t.sportClip!==2||paused===(t.pedalPaused!=null))return
 if(paused){t.pedalPaused=time.now;play(t,clips[2],{rate:0,fade:0});if(t.walk.ride){let g=t.walk.ride.gear;g.crank=(time.now-t.sportTime)*2*pi/cycle;g.pedalL=g.crank;g.pedalR=g.crank+pi}}
 else{t.sportTime+=time.now-t.pedalPaused;t.pedalPaused=null;play(t,clips[2],{start:t.sportTime,rate:1/cycle,fade:0})}
}
