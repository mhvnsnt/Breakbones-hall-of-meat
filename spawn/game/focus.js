import {createFocus,start,stop,tick,event,scoreStyle,bailDive} from './bulletTime.js'
import {pitchFocus} from './crack.js'
import {box} from 'lib/boxes/fit'
import {cue} from './crack.js'
const bar=box('',true)
export function focus(t,dt){let w=t.walk,s=t.street,f=t.focusState??={left:1,sec:0,style:0,near:0};let live=w.screen===1&&!s?.menu&&!t.lesson&&!t.lensKit
 let q=f.q??=createFocus(),ctx=t.lensKit?'photo':s?.drive?'drive':s?.attack?'combat':s?'run':w.phase===2?'duringBail':w.phase===3?'air':w.mode===1?'parkour':w.speed>5?'beforeBail':'ride'
 if(!w.screen){q.usedThisRun=false;f.sec=f.style=f.near=0}
 if(!live)stop(q);else if(w.holdFocus?!!(w.focusKey.held||bar.press.held)!==q.active:w.focusKey.pressed||bar.press.pressed){if(q.active)stop(q);else if(start(q,ctx))cue('cdn/sfx-whoosh.mp3')}
 let close=s?.taxi&&Math.hypot(t.at.x-s.taxi.at.x,t.at.z-s.taxi.at.z)<2.2
 if(q.active&&w.b.pressed)bailDive(q)
 for(let [k,val] of Object.entries({nearMiss:close,trick:t.caught,perfectEvade:s?.tested?.blocked,bailStyle:w.styled,bigBill:w.bill>=100000,marker:w.wallet>f.cash,photo:t.lensKit,drift:s?.drive&&s.v>6&&Math.abs(w.move.right)>.6})){if(val&&!f[k])event(q,k);f[k]=!!val}
 if(s?.drive&&(s.v< -3||s.v>16)){f.clock=(f.clock||0)+dt;if(f.clock>=1){event(q,s.v<0?'wrongWayPerSec':'topSpeedPerSec');f.clock=0}}
 f.cash=w.wallet;let h=tick(q,dt);f.on=q.active;f.left=q.meter*.01;pitchFocus(h.camera.audioPitch);if(f.on){f.sec+=dt;f.style+=dt*scoreStyle(w.phase===2||s?.attack||s?.down?800:100,q);if(close)f.near+=dt*500}
  bar.text=(w.holdFocus?'HOLD ':'')+'E  •  FOCUS   '+Math.ceil(f.left*100)+'%'+(f.sec?'   /   '+f.sec.toFixed(1)+'s   STYLE '+Math.round(f.style)+' + '+Math.round(f.near)+' NEAR   /   BILL ×1':'   /   BEFORE OR DURING BAIL');bar.style=live||w.screen===4?`position:absolute;left:3%;top:68%;width:clamp(215px,32%,440px);height:7%;display:grid;place-items:center;font:italic 900 clamp(10px,1vw,15px) Arial;color:white;background:linear-gradient(100deg,${f.on?'#ac3527':'#126664'} ${f.left*100}%,#111224 0);border-radius:9px;border-bottom:3px solid #ebff38;z-index:7401;text-align:center`:'display:none';return w.softFocus&&q.active?dt*.6:h.simDt}
