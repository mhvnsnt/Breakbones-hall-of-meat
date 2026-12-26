import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const schema={n:'u8'}
let a=new OffscreenCanvas(512,1024),p=a.getContext('2d')
p.fillStyle='#243245';p.fillRect(0,0,512,1024)
for(let j=0;j<20;j++)for(let i=0;i<10;i++){
 let x=i*51,y=j*51,k=Math.sin(617*i+113*j)
 p.fillStyle=k>.89?'#ffcd83':j%5===0?'#394964':'#72889c';p.fillRect(x,y,46,38)
 p.fillStyle='#ffffff33';p.fillRect(x,y,46,7);p.fillStyle='#23314799';p.fillRect(x+19,y,2,38)
}
export const textures={pane:{source:a}},shader=material({},textures,0)
export function mesh(m,l,t){build(m,g=>{
 let n=t.tower.n
 g.color(null).texture('pane').box([-.49,-.5,-.49],[.49,.5,.49]);g.texture(null)
 g.color('#defaff').box([-.5,.499,-.5],[.5,.51,.5]);g.color('#374157').box([-.32,.51,-.32],[.23,.56,.18]);
 if(n===1){g.box([-.003,.51,-.003],[.003,.76,.003]);g.emissive('#ff4e29',3).box([-.01,.76,-.01],[.01,.768,.01])}
 if(n===2)for(let j=-2;j<=2;j++)g.color('#96afbd').box([j*.23,-.5,.48],[j*.23+.025,.51,.51])
})}
