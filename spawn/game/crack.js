import {themes} from './tour.js'
let selection=-1,tourRound=-1,previous=0
import {sound} from 'lib/sound'
let music,roll,crowd,last='', snaps=0, beat=0
const tracks=['cdn/sfx-skateboard-wheels-rolling-on-pavement-loop.mp3','cdn/sfx-fast-running-footsteps-on-tarmac-loop.mp3','cdn/sfx-bmx-chain-and-freewheel-loop.mp3','cdn/sfx-sports-car-rev-loop.mp3']
const sfx={tap:'cdn/sfx-ratchet-click.mp3',boost:'cdn/sfx-accelerating-motor-zip.mp3',launch:'cdn/sfx-skateboard-pop-and-air-whoosh.mp3',bail:'cdn/sfx-spring-loaded-eject.mp3',smash:'cdn/sfx-heavy-metallic-crash-bone-crunch.mp3',break:'cdn/sfx-short-sharp-dry-twig-snap-crack.mp3',bounce:'cdn/sfx-punchy-body-thud-on-concrete.mp3',receipt:'cdn/sfx-fast-cash-register-ding-and-paper-rip.mp3',win:'cdn/sfx-short-punk-guitar-victory-stinger-and-cheers.mp3',fail:'cdn/sfx-two-note-buzzer-fail.mp3',target:'cdn/sfx-arcade-bonus-coin-jingle.mp3'}
let pitch=1;export function pitchFocus(v){pitch=v;for(let a of [music,crowd])if(a?.playing&&a.name?.includes('.mp3')&&a.rate!==v)a.rate=v}export function cue(n,gain=.7,rate=1){let clip=sfx[n]||n;sound(clip,null,clip.includes('.mp3')?{gain,rate:rate*pitch}:{gain})}
export function fracture(){snaps=Math.min(5,snaps+1)}
export function mix(w,dt,t){listen(t,music,selection);
 if(w.screen===1||music){if(w.screen===1&&previous!==1&&w.attempt===1&&w.phase===0&&previous!==2&&previous!==3)tourRound++;let pick=((w.level-1)*5+Math.max(0,tourRound)%5)%60;w.song=pick;if(music&&!music.playing&&t.lastHandle===music){console.log("FINISH | "+songs[selection]);t.endedSongs??=[];t.endedSongs.push(selection);selection=(selection+1)%60;music=null}if(selection<0)selection=pick;pick=selection;w.song=pick;music??=sound(themes[pick]||'cdn/music-punchy-skate-punk-clockwork-breakbeat-loop.mp3',null,{loop:false,gain:.24,group:'music'});crowd??=sound('cdn/sfx-stadium-winter-wind-and-distant-crowd-cheers-loop.mp3',null,{loop:true,gain:.12});beat-=dt;if(snaps&&beat<=0){cue('break',.56,1.25-snaps*.085);snaps--;beat=.1}}
 else snaps=0
 previous=w.screen
 if(music)music.gain=w.screen===1?w.phase===3?.12:.24:.085
 if(w.screen===1&&!w.phase&&w.mode===0&&w.speed>1){
 t.seam=(t.seam||0)+dt*w.speed;if(t.seam>3.15){t.seam-=3.15;cue('pop',.15)}}
 let track=w.screen===1&&!w.phase&&w.speed>.5?['deck',tracks[1],tracks[2],tracks[3],'','tire','tire'][w.mode]:''
 if(track!==last){roll?.stop(.05);roll=track?sound(track,null,{gain:.19,loop:true}):null;last=track}
 if(roll){if(track==='tire'||track==='deck')roll.gain=.11+.019*w.speed;else roll.rate=(.76+w.speed*.026)*pitch}
 t.rolling=track
 if(track==='tire'){let side=Math.sign(Math.cos(w.ride?.gear.spin||0));if(side!==t.stroke)cue('hub',.22);t.stroke=side}
}

import {songs} from './venueData.js'
export function listen(t,h,i){if(!h?.voice||!h.playing||h.name!==themes[i]||t.lastHandle===h)return;t.lastHandle=h;t.airLog??={};t.airLog[i]=h.name;console.log('FIRE PRO | '+songs[i]+' | '+h.name)}
