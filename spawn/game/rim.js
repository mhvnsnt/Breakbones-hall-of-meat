import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const schema='bool',local=true,surfaces={rock:'cdn/texture-stone.png.pbr.json',iron:'cdn/texture-iron.png.pbr.json'},shader=material(surfaces,{},0)
export function mesh(m){build(m,g=>{
 for(let s of [-1,1]){for(let i=0;i<40;i++){
 let z=-i*2.7,x=s*(11.8+1.2*Math.sin(i)),h=(i<6?18:2)+Math.sin(i*37)*2
 g.surface('rock',3).color(i%3?'#878595':'#ada8ac').flat().sphere([x,h-7,z],[4,8,4],8)}
 g.surface(null);for(let i=0;i<8;i++){let x=s*6.7,z=-9-i,y=18+Math.max(0,i-1)*.3;g.color('#ffc341').emissive('#ffac23',1.4).box([x-.09,y+.07,z-.39],[x+.09,y+.13,z+.38],.02).emissive('#000',0)} }
 // Landed descent module straddles launch lip.
 g.save().translate(-4.4,19.7,-16).surface('iron',.8).metalness(.65).color('#db902a').lathe([[0,1.3],[1.48,1.3],[1.6,2.35],[1.2,2.6],[0,2.6]],8)
 for(let i=0;i<4;i++){g.rotate(0,1.571,0).color('#efeddd').cylinder([0,2.2,1],[0,.08,2.35],.085,.068,10).color('#fac74c').cylinder([0,0,2.35],[0,.12,2.35],.44,.3,10)}
 g.color('#dddfe7').lathe([[1,2.55],[1.36,3.3],[1,4.5],[0,4.7]],8).surface(null).color('#102038').box([-.75,3.35,.98],[.75,4,1.32],.1).color('#dec293').cylinder([0,4,0],[0,5.6,0],.04,.04,8).sphere([0,5.6,0],[.62,.14,.62],14).restore()
})}
