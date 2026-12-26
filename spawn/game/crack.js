import {sound} from 'lib/sound'
let music,roll,crowd,last='', snaps=0, beat=0
const tracks=['cdn/sfx-skateboard-wheels-rolling-on-pavement-loop.mp3','cdn/sfx-fast-running-footsteps-on-tarmac-loop.mp3','cdn/sfx-bmx-chain-and-freewheel-loop.mp3','cdn/sfx-sports-car-rev-loop.mp3']
const sfx={tap:'cdn/sfx-ratchet-click.mp3',boost:'cdn/sfx-accelerating-motor-zip.mp3',launch:'cdn/sfx-skateboard-pop-and-air-whoosh.mp3',bail:'cdn/sfx-spring-loaded-eject.mp3',smash:'cdn/sfx-heavy-metallic-crash-bone-crunch.mp3',break:'cdn/sfx-short-sharp-dry-twig-snap-crack.mp3',bounce:'cdn/sfx-punchy-body-thud-on-concrete.mp3',receipt:'cdn/sfx-fast-cash-register-ding-and-paper-rip.mp3',win:'cdn/sfx-short-punk-guitar-victory-stinger-and-cheers.mp3',fail:'cdn/sfx-two-note-buzzer-fail.mp3',target:'cdn/sfx-arcade-bonus-coin-jingle.mp3'}
export function cue(n,gain=.7,rate=1){sound(sfx[n],null,{gain,rate})}
export function fracture(){snaps=Math.min(5,snaps+1)}
export function mix(w,dt){
 if(w.screen===1){music??=sound('cdn/music-punchy-skate-punk-clockwork-breakbeat-loop.mp3',null,{loop:true,gain:.24,group:'music'});crowd??=sound('cdn/sfx-stadium-winter-wind-and-distant-crowd-cheers-loop.mp3',null,{loop:true,gain:.12});beat-=dt;if(snaps&&beat<=0){cue('break',.56,1.25-snaps*.085);snaps--;beat=.1}}
 else snaps=0
 if(music)music.gain=w.screen===1?w.phase===3?.12:.24:.085
 let track=w.screen===1&&!w.phase&&w.speed>.5?tracks[w.mode]:'';if(track!==last){roll?.stop(.13);roll=track?sound(track,null,{gain:.26,loop:true}):null;last=track}if(roll)roll.rate=.76+w.speed*.026
}
