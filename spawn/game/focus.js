import {createFocus,start,stop,tick,event,scoreStyle,bailDive} from './bulletTime.js'
import {createRampFocus,rampSet,SOURCE_VALUES,perfectEvade,audioFreq} from './bulletTimeDecomp.js'
import {pitchFocus} from './crack.js'
import {box} from 'lib/boxes/fit'
import {cue} from './crack.js'
const bar=box('',true)
export function focus(t,dt){let w=t.walk,s=t.street,f=t.focusState??={left:1,sec:0,style:0,near:0};let live=w.screen===1&&!s?.menu&&!t.lesson&&!t.lensKit&&!w.shutter.pressed&&!w.pause.pressed&&!w.home.pressed&&!w.consoleKey.pressed&&!t.consoleFocus&&!t.freeze&&!t.fly&&t.rec!==2
 let q=f.q??=createFocus(),ctx=t.lensKit?'photo':s?.drive?'drive':s?.attack?'combat':s?'run':w.phase===2?'duringBail':w.phase===3?'air':w.mode===1?'parkour':w.speed>5?'beforeBail':'ride'
 if(!w.screen||f.reset){f.reset=false;f.evade=0;q.usedThisRun=false;f.sec=f.style=f.near=0}
 const down=!!(t.touch13.focus||w.focusKey.held||bar.press.held)
 if(!down)f.exhausted=false
 if(!live)stop(q);else if((pointer.touch||w.holdFocus)?(down&&!f.exhausted)!==q.active:w.focusKey.pressed||bar.press.pressed){if(q.active)stop(q);else if(start(q,ctx))cue('cdn/sfx-whoosh.mp3')}
 let close=s?.taxi&&Math.hypot(t.at.x-s.taxi.at.x,t.at.z-s.taxi.at.z)<2.2
 let gap=s?.taxi?s.taxi.at.z-t.at.z:null
 f.evade=Math.max(0,(f.evade||0)-dt)
 let dodge=live&&close&&f.gap>0&&gap<=0&&Math.abs(t.at.x-s.taxi.at.x)>1.18&&Math.abs(t.at.y-s.taxi.at.y)<2&&Math.hypot(s.x||0,s.z||0)>.6
 f.gap=gap
 if(live&&(dodge||s?.tested?.blocked&&!f.blocked)){
 let before=q.meter;perfectEvade(q);f.gain=q.meter-before;f.evade=1.65;cue('cdn/sfx-bell.mp3',.4,1.22)
 }
 f.blocked=!!s?.tested?.blocked
 if(q.active&&w.b.pressed)bailDive(q)
 for(let [k,val] of Object.entries({trick:t.caught,bailStyle:w.styled,bigBill:w.bill>=100000,marker:w.wallet>f.cash,photo:t.lensKit,drift:s?.drive&&s.v>6&&Math.abs(w.move.right)>.6})){if(live&&val&&!f[k])event(q,k);f[k]=!!val}
 if(live&&s?.drive&&(s.v< -3||s.v>16)){f.clock=(f.clock||0)+dt;if(f.clock>=1){event(q,s.v<0?'wrongWayPerSec':'topSpeedPerSec');f.clock=0}}
 f.cash=w.wallet;let styleRate=scoreStyle(w.phase===2||s?.attack||s?.down?800:100,q),h=tick(q,dt),r=f.r??=createRampFocus(),v=SOURCE_VALUES.gta
 if(h.paid&&!q.active)f.exhausted=true
 rampSet(r,q.active||h.paid>0)
 if(!live){r.lingerLeft=0;r.weight=0;f.evade=0}
 let held=Math.min(dt,r.lingerLeft),up=q.active?dt:held
 r.lingerLeft-=held
 // Normalize the pack's linear ramps to the selected depth, including soft focus.
 r.weight=live?Math.max(0,Math.min(1,(r.weight||0)+up/v.rampInSec)-(dt-up)/v.rampOutSec):0
 if(h.paid)r.depth=w.softFocus?.6:h.scale
 f.blend=r.weight;f.on=r.weight>0;f.scale=r.scale=1-(1-(r.depth??1))*r.weight
 f.elapsed=f.on?(f.elapsed||0)+dt:0;f.pitch=audioFreq(f.on,f.elapsed);pitchFocus(f.pitch)
 f.left=q.meter*.01;if(h.paid){f.sec+=h.paid;f.style+=h.paid*styleRate;if(close)f.near+=h.paid*500}
  bar.text=f.evade?'PERFECT EVADE   +'+Math.round(f.gain)+'    /    '+Math.ceil(q.meter)+'%':((pointer.touch||w.holdFocus)?(down?'HELD ':'HOLD '):'')+'E  •  FOCUS   '+Math.round(q.meter)+'%'+(f.sec?'   /   '+f.sec.toFixed(1)+'s   STYLE '+Math.round(f.style)+' + '+Math.round(f.near)+' NEAR   /   BILL ×1':'   /   BEFORE OR DURING BAIL');bar.style=live||w.screen===4?`position:absolute;left:3%;top:68%;width:clamp(215px,32%,440px);height:7%;display:grid;place-items:center;font:italic 900 clamp(10px,1vw,15px) Arial;color:white;background:linear-gradient(100deg,${f.on?'#ac3527':'#126664'} ${f.left*100}%,#111224 0);border-radius:9px;border-bottom:3px solid #ebff38;z-index:7401;text-align:center`:'display:none';if(w.screen===4)bar.style+=";top:91%;left:2%;width:27%";if(t.mobile?.touch&&live)bar.style+=';top:23%;height:4%;font-size:9px;pointer-events:none';return dt*f.scale}
