import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const schema={tier:'u8',kind:'u8',digit:'u8'},local=true,shader=material({}, {},0)
export function mesh(m,l,t){build(m,g=>{let {tier:a,kind:k,digit:i}=t.trauma,skin='#bd7556',dark='#532937',bone='#ffe0aa',cloth='#27304a';let ball=(c,x,y,z,r)=>g.color(c).sphere([x,y,z],r,12),line=(c,p,q,r)=>g.color(c).cylinder(p,q,r,r*.73,9)
if(k===4){ball(cloth,0,0,0,[.075,.19,.08]);ball('#f83e22',0,.16,0,[.076,.034,.082]);return}
if(k===3){let x=(i-2)*.021,h=.06+(.025-Math.abs(i-2)*.009);line(skin,[x,0,0],[x,-h*.6,0],.012);line(skin,[x,-h*.6,0],[x+(a>=4?.035:0),-h,.018],.01);if(a)ball(dark,x,-h*.6,0,.013);return}
if(k===5){for(let j=-2;j<=2;j++)line(j%2?'#ddaa77':cloth,[j*.012,0,0],[j*.011+.02,.06-j*j*.006,.008],.006);return}
if(a===7){ball(dark,0,0,0,[.072,.033,.079]);return}
let r=k===1?.118:.069
for(let side of [-1,1]){g.save().rotate(0,side<0?Math.PI:0,0);ball('#724052',0,0,r*.92,[.048,.039,.016]);ball(dark,.012,.005,r,[.032,.021,.012]);if(a>=3)ball('#ac5952',-.021,.023,r,[.035,.021,.02]);if(a>=2){for(let j=-1;j<2;j++){let y=j*.013;line('#441929',[-.032,y-.018,r+.012],[.035,y+.018,r+.014],.006);line('#d55842',[-.031,y-.012,r+.012],[.034,y+.023,r+.014],.003)}}if(k===1&&a>=4){g.color('#ad654c').torus([0,0,r+.01],[0,0,1],.034,.01,14);ball('#432e39',0,0,r+.014,[.029,.028,.005])}else if(a>=5){line(bone,[0,0,r],[.046,.073,r+.074],.018);line(bone,[.02,.05,r+.04],[.012,.08,r+.063],.009)}g.restore()}})}
