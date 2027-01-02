import {ADVERTISING} from './bases/advertising.js'
export const K='#111928',R='#ff4423',Y='#eeff23',W='#f9f6ec',T='#50ecdf'
let seed=97
function rand(){seed=(Math.imul(seed,1664525)+1013904223)>>>0;return seed/4294967296}
function paint(w,h,bg,fn){
 let a=new OffscreenCanvas(w,h),c=a.getContext('2d')
 function b(x,y,w,h,col){c.fillStyle=col;c.fillRect(x,y,w,h)}
 function txt(t,x,y,w,h,col){c.save();c.translate(x,y);c.transform(1,0,-.19,1,0,0);c.font='1000 100px sans-serif';c.scale(w/c.measureText(t).width,h/73);c.fillStyle=col;c.fillText(t,0,0);c.restore()}
 function path(points,col){c.beginPath();for(let [x,y] of points)c.lineTo(x,y);c.closePath();c.fillStyle=col;c.fill()}
 b(0,0,w,h,bg);fn(b,txt,path,c)
 if(bg!='transparent')for(let j=0;j<w*h/65;j++)b(rand()*w,rand()*h,rand()*8,rand()*3,j%2?'#06081833':'#ffffff21')
 return {source:a}
}
function title(name,bg,fg){return paint(1024,192,bg,(b,t)=>{t(name,43,149,908,112,fg);b(10,12,990,6,fg);b(10,174,990,6,fg)})}
const inks={
 mars:title(ADVERTISING.lines.billboard,K,W),bannon:title('BANNON  UNIVERSE',Y,K),
 bb:title('BREAKBONES',R,W),hall:title('HALL OF MEAT',K,Y),med:title('+   EMERGENCY   +',W,R),
 face:paint(512,512,K,(b,t,p)=>{b(0,0,512,45,Y);b(0,467,512,45,Y);for(let i=-1;i<8;i++)for(let y of [0,467]){let x=i*80;p([[x,y],[x+34,y],[x+64,y+45],[x+30,y+45]],K)}
 for(let i=0;i<9;i++)b(20,66+i*46,472,5,'#314251');p([[256,64],[443,256],[256,448],[69,256]],Y);t('!',199,367,86,218,K)}),
 plus:paint(512,768,R,(b,t)=>{for(let x of [10,486])b(x,12,16,744,W);b(60,309,392,142,W);b(185,184,142,392,W);t('+ DIRECT HIT +',69,700,363,43,W);for(let i=0;i<10;i++)b(50+i*42,43,29,39,K)}),
 flag:paint(256,768,Y,(b,t,p,c)=>{c.translate(0,768);c.rotate(-Math.PI/2);t('BREAK',35,197,534,145,K);t('✚',602,194,118,124,R)}),
 deck:paint(1536,2048,'#364254',(b,t,p,c)=>{
 for(let i=0;i<12;i++)for(let j=0;j<16;j++){let x=i*128,y=j*128;b(x,y,127,127,rand()<.5?'#16213733':'#8dcdef0e');b(x,y,128,2,K);b(x,y,2,128,K);for(let u of [8,120])for(let v of [8,120])b(x+u,y+v,3,3,'#abb8c3')}
 b(0,0,1536,512,K);for(let j=0;j<4;j++){let y=j*115+43;p([[300,y+79],[768,y],[1236,y+79],[1236,y+114],[768,y+35],[300,y+114]],j%2?Y:T)}
 b(0,504,1536,16,R);b(0,0,1536,26,Y);t('LIFT  /  18 M',579,595,363,45,W)
 for(let s of [0,1]){c.save();if(s){c.translate(1536,0);c.scale(-1,1)}b(0,0,204,2048,K);b(208,0,8,2048,W);b(322,513,8,1535,T);b(560,638,5,1400,W);
 for(let i=0;i<25;i++){let y=i*86;p([[0,y+71],[199,y],[199,y+54],[0,y+125]],i<6?Y:R);b(333,y,20,6,W)}c.restore()}
 for(let x of [387,1107])for(let j=0;j<4;j++)t('0'+(j+1),x,1360-j*190,95,78,W)
 for(let i=0;i<26;i++)for(let j=0;j<2;j++)b(222+i*42,1400+j*42,42,42,(i+j)%2?W:K)
 t('BREAKBONES',350,1830,786,168,W)
 // Repeated curved tyre lines, heel scrapes, distinct from the paint beneath.
 for(let i=0;i<34;i++){let x=420+rand()*680,y=200+rand()*1750,d=rand()*300-150;c.beginPath();c.moveTo(x,y);c.quadraticCurveTo(x+d*.25,y-237,x+d,y-406);c.lineWidth=rand()*6+1;c.strokeStyle=i%3?'#080f1e36':'#c8e0ef23';c.stroke()}
 for(let j=0;j<14500;j++){let x=rand()*1536,y=rand()*2048;b(x,y,rand()*3,rand()*8,j%3?'#1623344a':'#bfe0ff33')}
 for(let i=0;i<12;i++)for(let j=4;j<16;j++)for(let u of [8,120])for(let v of [8,120]){let x=i*128+u,y=j*128+v;b(x-2,y-2,6,7,'#090f19');b(x-1,y-1,4,4,'#758490');b(x,y,2,2,K)}
 for(let x of [230,1186]){b(x,1030,120,293,K);for(let j=0;j<10;j++)b(x+7,1042+j*27,105,11,'#526370');t('13',x+7,1015,85,55,Y)}
 for(let i=0;i<300;i++)b(300+rand()*900,rand()*2048,2+rand()*14,rand()*360,'#10102312')
 }),
 fans:paint(1024,256,'transparent',(b,t,p,c)=>{
 for(let i=0;i<14;i++){
 let x=i*73+36,y=88+rand()*48,f=[R,W,K,T,Y,'#42647c','#aac4d8'][i%7];
 for(let s of [-1,1]){let z=y+(rand()<.45?-62:94);c.strokeStyle=f;c.lineWidth=17;c.beginPath();c.moveTo(x,y+42);c.lineTo(x+41*s,z);c.stroke();b(x+41*s-9,z-8,18,18,K)}
 b(x-28,y+25,56,106,f);b(x-23,y+114,46,52,K);b(x-19,y-14,38,38,i%2?'#b87e66':'#ecc29d');b(x-22,y-22,44,20,f);b(x-21,y,42,11,K);b(x-18,y,22,5,T);b(x-26,y+17,52,14,K);b(x-4,y-30,12,11,W)
 }
 })
}

export const textures={...inks,deck:{...inks.deck,surface:'tarmac',meters:2.2},meshFence:paint(256,256,'transparent',(b,t,p,c)=>{for(let d of [-1,1])for(let k=-8;k<=16;k++){c.strokeStyle='#304159';c.lineWidth=2.4;c.beginPath();c.moveTo(k*32,0);c.lineTo(k*32+d*256,256);c.stroke()}})
}
