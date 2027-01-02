import {districtAt,DISTRICT_GRID,venueCollision} from './partials.js'
export const X=i=>48*(i%3),Z=i=>48*Math.floor(i/3),cell=p=>DISTRICT_GRID.flat().indexOf(districtAt(p.x-48,p.z-48,48))
export function road(x,z){let i=cell({x,z}),a=X(i),b=Z(i);return (x>=-7.6&&x<=103.6&&z>=-10&&z<=103&& (Math.abs(x-a)<7.55||Math.abs(z-b)<5))||Math.abs(x)<7.55&&z<204}
export function surface(p){let i=cell(p),x=X(i),z=Z(i);return venueCollision(p,{min:{x:x-7,y:17,z:z-12},max:{x:x+7,y:22,z:z+12},surface:['deck','grit','glass','clay','rubber','steel','stone','ice','dust'][i]})}
