import {build,material} from 'lib/mesh'
import {K,W,R,Y,T,textures} from './prints.js'
export {attributes} from 'lib/mesh'
export {textures}
export const schema={kind:'u8'}
export const shader=material({},textures,.5)
export function mesh(m,l,t){build(m,g=>{
 const kind=t.stadium.kind
 function box(x,y,z,w,h,d,c,b=0){g.color(c).box([x-w/2,y-h/2,z-d/2],[x+w/2,y+h/2,z+d/2],b)}
 function sign(n,x,y,z,w,h,r=0){g.save().translate(x,y,z).rotate(0,r,0).color('#fff').texture(n).quad([-w/2,h/2,0,0,0],[w/2,h/2,0,1,0],[w/2,-h/2,0,1,1],[-w/2,-h/2,0,0,1]).restore()}
 function top(n,x,w,a,y,z,h,u=0,v=1){g.save().color('#fff').texture(n).quad([x-w/2,y,a,0,u],[x+w/2,y,a,1,u],[x+w/2,h,z,1,v],[x-w/2,h,z,0,v]).restore()}
 if(kind===0){
 top('deck',0,18,-16,19.8,-10,18,0,.25);top('deck',0,18,-10,18,8,18,.25,1);box(0,17.95,16,18,.1,16,K);box(0,18.84,-15.98,18,1.88,.04,K)
 for(let s of [-1,1]){
 for(let j=0;j<2;j++){
 g.save().translate(s*8.5,18,-10).rotate(j?.291457:0,0,0);let d=j?6.264:34,z=(j?-1:1)*d/2
 box(0,.55,z,.95,1.1,d,K,.04);box(0,1.15,z,1,.1,d,Y);box(0,.23,z,.96,.1,d,T);for(let k=0;k<(j?1:5);k++)sign(k%2?'hall':'bb',-.5*s,.63,j?-3:3+k*6,5.7,.87,-s*1.571);g.restore()}
 box(s*9.7,22,-15,.22,8,.22,K);sign('flag',s*9.42,23,-14.8,2.38,6,-s*.29)
 for(let z of [-12,-5,2]){box(s*10,20,z,.18,6,.18,K);box(s*10,23,z,2.6,1.12,.22,K);g.save().emissive(W,3);for(let i=-2;i<=2;i++)for(let j of [-1,1])box(s*10+i*.49,23+j*.25,z+.13,.39,.39,.06,W);g.restore()}
 }
 box(0,17,-95.69,52,34,.24,W);for(let j=0;j<9;j++){box(0,8+j*2.8,-95.46,51,1.75,.14,'#23304b');for(let i=-10;i<=10;i++)box(i*2.39,8+j*2.8,-95.31,2.22,1.57,.08,(i+j*7)%7?'#55748f':'#ffcf86')}
 sign('med',0,3,-95,25,4.8);sign('hall',0,15,-95,29,5);sign('bb',0,22,-95,36,7);box(0,32,-95.16,11,11,.14,R);g.save().emissive(W,.8);box(0,32,-95.048,8,2.8,.04,W);box(0,32,-95.02,2.8,8,.04,W);g.restore()
 }else if(kind===1){
 box(8.446,.61,0,.828,1.22,13,K,.04);box(8.43,1.25,0,.86,.09,13,Y)
 for(let s of [-1,1])sign(s>0?'hall':'bb',8,.62,3.25*s,6.1,1,-Math.PI/2)
 box(14,1.3,0,10,2.6,13,'#364256');sign('med',8.97,1.86,0,12,1.2,-Math.PI/2)
 for(let i=0;i<8;i++){let x=10+i*1.2,y=2.68+i*.75;box(x,y,0,1.2,.76,13,i%3?K:R);box(x,y+.4,0,1.2,.06,13,'#728898');for(let j of [-1,1])sign('fans',x,y+1.26,j*3.19,6.4,1.95,-1.35-(i%2)*.43)}
 box(20,8,0,1,4,13,K);sign('bb',19.43,9,0,12,2,-Math.PI/2);box(19,12,0,.2,9,.2,K);sign('flag',18.72,13,0,2.3,6,-1.21)
 }else if(kind===2){box(0,.09,0,4,.20,6,K,.07);top('plus',0,4,-3,.2,3,.2)}
 else{box(0,.785,0,1.96,1.59,1.96,K,.065);for(let j=0;j<4;j++){g.save().rotate(0,j*1.57079633,0);sign('face',0,.8,1,1.72,1.42);box(.917,.795,.917,.16,1.61,.16,R,.03);g.restore()}top('face',0,1.84,-.92,1.6,.92,1.6)}
})}
