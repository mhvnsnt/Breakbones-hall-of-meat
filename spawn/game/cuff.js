import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const schema={side:'i8',bar:'bool'},local=true,shader=material({}, {},0)
export function mesh(m,l,t){build(m,g=>{let {side:i,bar}=t.cuff,d=bar?.21:.39,h=bar?.29:.45
let a=[-.026*i,h,d],b=[.045*i,.004,d+.05],c=[0,.058,.048];g.color('#17172a').tube([a,b,c],[.079,.062,.049],12);g.sphere(b,.065,12);g.color('#fa5020').sphere([0,.05,.083],[.056,.051,.042],12);g.color('#282138').sphere([0,.052,.01],[.061,.034,.062],14)
for(let j=-1.5;j<2;j++){let x=j*.026;g.color('#ff7030').tube([[x,.061,.02],[x,.052,-.039],[x,.021,-.059],[x,-.024,-.056],[x,-.048,-.026]],.014,10);g.color('#fff0cb').sphere([x,.053,-.037],.014,10)}g.color('#ff7030').tube([[-i*.052,.045,.05],[-i*.048,0,.06],[-i*.032,-.046,.035],[0,-.052,.01]],.019,10)})}
