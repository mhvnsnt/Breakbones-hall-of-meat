import {half,diameter,levels,radius} from './ringside.js'
import {build,material} from 'lib/mesh'
import {K,W,R as red,Y as yellow,T as teal,textures as art} from './prints.js'
export {attributes} from 'lib/mesh'
export const textures={...art,slabC:{source:'cdn/value.8ceb9186d990b31fce785e06fdc6974c160f1d27c43f6160266f164deba713aa.jpg'},slabN:{source:'cdn/value.e509eb9dfa978e780fbebfd2acacc2ce158b5b7ced722ddc0759039dd51e18ca.jpg'},slabR:{source:'cdn/value.a4a9e39857a19afd23a778e5abf44fcdf6bd7f93918f1cf6878b41933e553511.jpg'}}
export const schema={kind:'u8',tour:'u8'}
export const local=true
export const surfaces={tarmac:'cdn/texture-worn-cold-gray-city-asphalt-with-fine-gravel.png.pbr.json',iron:'cdn/texture-iron.png.pbr.json'}
export const shader=material(surfaces,textures,.5,{recolor:['tarmac','iron'],wear:.016,normalScale:.22,fragment:`if(c.at.y>17.99 && c.at.y<19.81 && abs(c.at.x)<7.9){let uv=fract(c.at.xz*vec2f(.13,.26));s.color*=.38+slabC(uv).rgb*1.25;s.roughness=.72;if(camera.detail>.52){let q=slabN(uv).xy;s.normal=normalize(s.normal+vec3f(q.x-.215,0.,.215-q.y)*2.);s.roughness=.48+.46*slabR(uv).r;}}`})
export function mesh(m,l,t){build(m,g=>{
 const kind=t.stadium.kind,i=t.stadium.tour,R=['#fb3824','#117eff','#e99212','#bb4fff','#ffbb09','#04b89e','#ff387d','#09defa'][i],Y=[yellow,'#8bfdff','#fff5bd','#f5a4ff','#fff','#aaff41','#ffe778','#ff46ab'][i],T=i?R:teal
 if(kind===0){for(let side of [-1,1])for(let j=0;j<=i;j++){let x=side*(11+j*.48),h=4+Math.sin(i+j)*2;box(x,18+h/2,-15+j*1.7,.35,h,.35,R);box(x,18+h,-15+j*1.7,.47,.4,.47,Y)}
 for(let k=0;k<3+i;k++){let z=-11+k*2;box(0,27+i*.38,z,22,.23,.24,K);for(let j=-4;j<=4;j++){g.save().emissive(j%2?R:Y,1.8);box(j*2.3,26.85+i*.38,z,1.9,.11,.28,j%2?R:Y);g.restore()}}}
 function box(x,y,z,w,h,d,c,b=0){g.color(c).box([x-w/2,y-h/2,z-d/2],[x+w/2,y+h/2,z+d/2],b>=.04?b:0)}
 function sign(n,x,y,z,w,h,r=0){g.save().translate(x,y,z).rotate(0,r,0).color('#fff').texture(n).quad([-w/2,h/2,0,0,0],[w/2,h/2,0,1,0],[w/2,-h/2,0,1,1],[-w/2,-h/2,0,0,1]).restore()}
 function top(n,x,w,a,y,z,h,u=0,v=1){g.save().color('#fff').texture(n).quad([x-w/2,y,a,0,u],[x+w/2,y,a,1,u],[x+w/2,h,z,1,v],[x-w/2,h,z,0,v]).restore()}
 if(kind===0){
 top('deck',0,18,-16,19.8,-10,18,0,.25);top('deck',0,18,-10,18,8,18,.25,1);box(0,17.95,16,18,.1,16,K);box(0,18.84,-15.98,18,1.88,.04,K)
 for(let s of [-1,1]){
 for(let j=0;j<2;j++){
 g.save().translate(s*8.5,18,-10).rotate(j?.291457:0,0,0);let d=j?6.264:34,z=(j?-1:1)*d/2
 box(0,.55,z,.95,1.1,d,K,.04);box(0,1.15,z,1,.1,d,Y);box(0,.23,z,.96,.1,d,T);for(let k=0;k<(j?1:5);k++)sign(j||k===1?'mars':k===2?'bannon':k%2?'hall':'bb',-.5*s,.63,j?-3:3+k*6,5.7,.87,-s*1.571);g.restore()}
 g.save().surface('iron',1.4).roughness(.36).metalness(.62)
 for(let j=0;j<10;j++){
 let z=7-j*2.4,y=18+Math.max(0,-10-z)*.3,x=s*8.61
 box(x,y+2.07,z,.105,3.85,.105,K,.012);box(x,y+4,z,.135,.11,.135,Y,.01)
 if(j<9){let h=18+Math.max(0,-7.6-z)*.3;for(let dy of [1.38,3.97])g.color('#8297a9').cylinder([x,y+dy,z],[x,h+dy,z-2.4],.039,.039,8)
 g.save().surface(null).texture('meshFence').color(W).quad([x,y+3.96,z,0,0],[x,h+3.96,z-2.4,2,0],[x,h+1.38,z-2.4,2,2],[x,y+1.38,z,0,2]).restore()
 for(let a of [.12,2.28])box(s*7.99,y+.11,z-a,.08,.2,.13,'#a0adc1',.02)
 }
 }
 g.restore()
 for(let j=0;j<6;j++){let z=6-3*j;box(7.88*s,18.045,z,.22,.09,2.97,K,.02);g.save().emissive(T,.95);box(7.88*s,18.095,z,.06,.013,2.72,T);g.restore()}
 box(s*9.7,22,-15,.22,8,.22,K);sign('flag',s*9.42,23,-14.8,2.38,6,-s*.29)
 for(let z of [-12,-5,2]){box(s*10,20,z,.18,6,.18,K);box(s*10,23,z,2.6,1.12,.22,K);g.save().emissive(W,3);for(let i=-2;i<=2;i++)for(let j of [-1,1])box(s*10+i*.49,23+j*.25,z+.13,.39,.39,.06,W);g.restore()}
 }
 for(let side of [-1,1]){
 for(let k=0;k<4;k++){let x=side*(24+k%2*2),z=-27-k*18,h=22+((k+side+2)%3)*4
 box(x,h/2,z,10,h,17,'#533a42',.14);x-=side*5
 for(let y=8;y<h;y+=3){box(x,y,z,.42,.22,17,'#998d85');for(let j=-2;j<=2;j++){let lit=(y+j*k)%5<2;g.save();if(lit)g.emissive('#ffbe68',.74);box(x,y+1.42,z+j*3,.25,2.1,2.42,lit?'#ffcf97':'#29354b');g.restore();box(x-side*.14,y+1.42,z+j*3,.09,2.15,.095,K)}
 box(x-side*.82,y,z,1.68,.14,5,K);box(x-side*1.61,y+1,z,.08,.08,5,K);for(let j=-5;j<=5;j++)box(x-side*1.61,y+.5,z+j*.47,.05,1,.05,K);g.color(K).cylinder([x-side,y,z-2],[x-side,y+3,z+2],.19,.19,6)}
 box(x-side,7.65,z,2,.35,14,R);sign('mars',x-side*1.8,12,z,10,1.5,-side*1.571)}
 let x=side*6.6;box(x,18.68,-7,2,1.36,2,K,.09);for(let j=0;j<9;j++)box(x,18.14+j*.125,-5.98,1.85,.055,.09,'#8292a4');g.color('#536476').cylinder([x,19.36,-7],[x,19.46,-7],.76,.76,24)
 g.color('#945335').cylinder([x,18,3],[x,21,3],1,1,28);for(let j=0;j<5;j++)g.color(K).torus([x,18.2+j*.68,3],[0,1,0],1,.05,24);g.color('#384356').cylinder([x,21,3],[x,21.65,3],1.12,.08,24)}
 // emergency entrance with lit bay edges, rooftop lattice and runway lights
 for(let side of [-1,1]){
 for(let n=0;n<3;n++){let x=side*(14.8+n*4.3);box(x,2.4,-95.32,4,4.8,.23,K);for(let j=0;j<12;j++)box(x,.18+j*.34,-95.17,3.62,.32,.055,j===8?'#182034':'#647384');g.save().emissive(R,1.6);box(x,4.57,-95.14,3.8,.12,.08,R);g.restore()}
 for(let j=0;j<8;j++){let x=side*(6+j*2.6);box(x,34.2,-95.4,.17,1.8,.17,K);box(x,35,-95.4,2.6,.14,.14,K);g.color(K).cylinder([x,33.5,-95.4],[x+2.55*side,35,-95.4],.061,.061,7)}
 for(let j=0;j<24;j++){let z=-19-j*3.2;box(side*7.58,.009,z,.12,.016,2.64,K);g.save().emissive(T,1.2);box(side*7.58,.023,z,.082,.012,2.37,T);g.restore()}}
 box(0,17,-95.69,52,34,.24,W);for(let j=0;j<9;j++){box(0,8+j*2.8,-95.46,51,1.75,.14,'#23304b');for(let i=-10;i<=10;i++)box(i*2.39,8+j*2.8,-95.31,2.22,1.57,.08,(i+j*7)%7?'#55748f':'#ffcf86')}
 sign('mars',0,9,-94.93,28,4);sign('bannon',0,27,-94.92,22,2.7);sign('med',0,3,-95,25,4.8);sign('hall',0,15,-95,29,5);sign('bb',0,22,-95,36,7);box(0,32,-95.16,11,11,.14,R);g.save().emissive(W,.8);box(0,32,-95.048,8,2.8,.04,W);box(0,32,-95.02,2.8,8,.04,W);g.restore()
 }else if(kind===1){
 box(8.446,.61,0,.828,1.22,13,K,.04);box(8.43,1.25,0,.86,.09,13,Y)
 for(let s of [-1,1])sign(s>0?'hall':'bb',8,.62,3.25*s,6.1,1,-Math.PI/2)
 box(14,1.3,0,10,2.6,13,'#364256');sign('med',8.97,1.86,0,12,1.2,-Math.PI/2)
 for(let y of levels){
 box(8.004,y,0,.02,2*radius,half*2,K,.008)
 g.save().emissive(T,1.45);box(7.99,y,0,.012,diameter,half*2,T);g.restore()
 for(let s of [-1,1])box(7.99,y,s*(half-.06),.019,.19,.12,Y,.008)
 }
 for(let row=0;row<5+i%5;row++){let i=row,x=10+i*1.2,y=2.68+i*.75;box(x,y,0,1.2,.76,13,i%3?K:R);box(x,y+.4,0,1.2,.06,13,'#728898');for(let j of [-1,1])sign('fans',x,y+1.26,j*3.19,6.4,1.95,-1.35-(i%2)*.43)}
 for(let n=0;n<i;n++)box(19,10+n*.85,0,.5,.4,12.9,n%2?Y:R);box(20,8,0,1,4,13,K);sign(i%2?'mars':'bannon',19.43,9,0,12,2,-Math.PI/2);box(19,12,0,.2,9,.2,K);sign('flag',18.72,13,0,2.3,6,-1.21)
 for(let j=-2;j<=2;j++){box(9.22,3.06,j*2.54,.08,1.1,.08,K);g.save().emissive(Y,.74);box(9.19,3.63,j*2.54,.09,.067,2.5,Y);g.restore()}
 }else if(kind===2){box(0,.09,0,4,.20,6,K,.07);top('plus',0,4,-3,.2,3,.2)}
 else{box(0,.785,0,1.96,1.59,1.96,K,.065);for(let j=0;j<4;j++){g.save().rotate(0,j*1.57079633,0);sign('face',0,.8,1,1.72,1.42);box(.917,.795,.917,.16,1.61,.16,R,.03);g.restore()}top('face',0,1.84,-.92,1.6,.92,1.6)}
})}
