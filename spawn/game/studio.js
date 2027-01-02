import {names} from './routes.js'
import {command} from './director.js'
import {stands} from './stands.js'
import {listen} from './crack.js'
let cp=0
import {box} from 'lib/boxes/fit'
import {venues,skins,songs,labels,archive} from './venueData.js'
import {rows} from './riderBank.js'
import {showRig} from './scope.js'
import {sound} from 'lib/sound'
import {themes} from './tour.js'
let tab=-1,pick=0,tune=0,take=0,list=[],preview,old=-1
export function panel(w,t){let line=t.visit?t.visit-1:t.inStory?Math.min(6,t.retake?t.replayIndex??1:(t.bio?.chapter||1)-1):pick;stands(line);if(w.course!==line)w.course=line;listen(t,preview,old);if(w.consoleKey.pressed&&[0,1,2].includes(w.screen)){if(tab===1)tab=-1;else{tab=1;t.debugLevel=w.level}}let [x,y,W,H]=canvas.safeArea,n=0,s=Math.min(W/350,H/340,1.35),cx=x+W/2,cy=y+H/2
 function tile(a,b,u,v,text,button=false,color='#161724',size=13){let e=list[n++]??=box('',true);e.style=`position:absolute;z-index:${100+n};left:${cx+a*s}px;top:${cy+b*s}px;width:${u*s}px;height:${v*s}px;display:flex;align-items:center;justify-content:center;text-align:center;white-space:pre;background:${color};color:${color==='#efff39'?'black':'white'};font:bold ${s*size}px Arial;${button?'&:hover{filter:brightness(1.3)}':'pointer-events:none'}`;e.text=text;return button&&e.press.pressed}
 if(tab>=0&&W<550){W-=55;cx=x+W/2;s=Math.min(s,W/350)}
 if(w.screen!==0&&tab!==1)tab=-1;t.consoleFocus=tab===1;if(tab<0)t.debugLevel=w.level
 if(t.practice&&w.screen===4)tile(-160,-160,320,36,"PRACTICE    /    NO PROGRESS",false,"#cb3419");if(w.screen===1&&w.phase<3)tile(-W/2/s+12,-H/2/s+118,140,18,'♫   '+songs[w.song],false,'#121222',10)
 if(w.screen===0&&tab>=0){let name=skins[pick].toLowerCase();for(let o of having('relic'))if(o.finishIndex!==pick){o.finishIndex=pick;o.color=[name.includes('iron')?.55:.74,name.includes('tile')?.05:.16,[36,214,278,160,85,255,16,195][pick]]}}
 if(w.screen===0&&tab<0){if(tile(W/2/s-124, -H/2/s+6,109,31,'ARENA +',true,'#161724'))tab=0}
 else if(tab>=0){tile(-W/s,-H/s,2*W/s,2*H/s,"",false,"#08081258");tile(-171,-164,342,328,'',false,'#101019');for(let i=0;i<5;i++)if((w.screen===0||i===1)&&tile(-165+i*66,-156,64,34,['ARENA','LEVEL','MUSIC','RIG','CREW'][i],true,i===tab?'#efff39':'#303040',11))tab=i
 let v=venues[pick],bank=w.mode===1?2:0,clips=rows[bank];take%=clips.length
 if(tab===0){tile(-161,-106,322,56,v[0],false,'#cb3419',19);tile(-161,-42,322,108,`${names[pick]}   /   ${v[1]} MESHES     /     ${v[2]} TRIANGLES\n\n${v.slice(3).join(' × ')} M\n\nLANDING FINISH   /   ${skins[pick]}`)}
 if(tab===1){tile(-161,-112,322,74,`LEVEL ${t.debugLevel||w.level}   /   ${w.record} OPEN    •    ${archive.files} ARCHIVE FILES\n${labels[labels.length-1].split(" -")[0]}\nPRACTICE ONLY    /    NO UNLOCKS`,false,'#232334',12)
 for(let j=0;j<3;j++)if(tile(-161+j*108,-31,106,37,['0 ROOF','1 LIP','2 AIR'][j],true,cp===j?'#cb3419':'#303040',11))cp=j
 if(tile(-161,13,322,48,`JUMP    /    L ${(t.debugLevel||w.level)-1}    CP ${cp}`,true,'#efff39')){w.level=t.debugLevel||w.level;t.jumpTo=cp;tab=-1;return false}}
 if(tab===2)tile(-161,-106,322,174,`FIRE PRO    /    ${tune+1} OF 60\n\n${songs[tune]}\n\n${t.airLog?.[tune]?"PLAYED  •  "+t.airLog[tune].slice(10,19):"AUDITION"}`,false,'#282439',17)
 if(tab===3){tile(-163,-116,326,26,clips[take][0],false,'#232334',10);showRig(tile,take+(bank?2672:0),clips[take])}
 if(tab===4)tile(-161,-106,322,175,'Breakbones is part of the Bannon universe.\nMarsnetwork on YouTube @marsnetwork9335\nARENA CREDITS\n\nWWE 2K19 Essential Pack\nModding Militia   /   8 merged GLBs\nConverted 2026-11-19   •   A1 lane\n\nBreakbones   /   @mhvnsnt')
 for(let d of [-1,1])if(tab!==4&&tile(d<0?-161:86,79,75,38,d<0?'‹ PREV':'NEXT ›',true,'#373745')){if(!tab)pick=(pick+d+8)%8;if(tab===1){t.debugLevel=1+((t.debugLevel||w.level)-1+d+w.record)%w.record};if(tab===2)tune=(tune+d+60)%60;if(tab===3)take=(take+d+clips.length)%clips.length}
 if(tile(-78,79,156,38,tab===3?'SET NEXT RUN':w.screen?'RESUME':'BACK TO ROOF',true,'#efff39')){if(tab===3){if(bank)w.offTake=take;else w.onTake=take}tab=-1}
 if(tab===1){if(command(t,tile)){tab=-1;return false}}else tile(-161,123,322,30,tab===2?'SOUND LOG   /   '+Object.keys(t.airLog||{}).length+' OF 60':'BREAKBONES    /    TOUR DESK',false,'#101019',10)}
 if(tab!==2||old!==tune){preview?.stop(.1);preview=null;old=tune}if(tab===2&&!preview)preview=sound(themes[tune],null,{gain:.45})
 for(;n<list.length;n++)list[n].style='display:none'
 return tab>=0}
export function finish(){return pick}
