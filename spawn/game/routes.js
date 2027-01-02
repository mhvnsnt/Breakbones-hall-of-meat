import {props} from './field.js'
export const names=['TRAUMA ROW','SWITCHBACK','ICU EXPRESS','PINBALL','THE GAUNTLET','BLIND SIDE','SPLIT DECISION','LAST CALL']
// Each line: three cross centres, then four posts. Distances measured from roof.
const lines=[[-5,45,0,57,5,69,-5,55,5,55,-2.8,79,2.8,79],[5,44,-3,56,3,68,-3,41,2,52,-2,71,3,78],[0,39,0,55,0,71,-2,47,2,47,-2,63,2,63],[-3,43,3,54,-3,68,2,44,-2,51,1,61,3,73],[3,44,0,58,-3,70,-1,41,-2,49,2,65,1,75],[-4,44,-2,57,-1,72,1,44,2,56,-2,65,3,76],[4,45,-4,56,4,68,0,42,0,53,0,64,0,75],[0,48,3,59,-2,77,-3,43,3,43,-2,56,1,68]]
export const courses=lines.map(a=>Array.from({length:7},(_,j)=>[a[j*2],-a[j*2+1],...(j<3?[2,.2,3,'Cross']:[1,1.6,1,'Bumper'])]))
export const obstacles=[...courses[0],...props]
export function route(i){obstacles.splice(0,7,...courses[i])}
