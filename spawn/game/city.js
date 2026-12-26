for(let i=0;i<4;i++)for(let j=0;j<9;j++)for(let s of [-1,1]){
 let h=14+i*8+((i*23+j*37+(s+1)*17)%39)
 spawn({tower:{n:j%3},at:[1,s*(32+i*24+Math.sin(j*31)*4),h/2,20-j*22-i*4],size:[16,h,17],color:[.77,.058,235+12*j%50]})
}
for(let s of [-1,1])for(let i=0;i<6;i++)spawn({stadium:{kind:1},at:[1,0,0,-23-i*13],rotation:[0,s<0?Math.PI:0,0],passable:true})
for(let i=0;i<3;i++)spawn({stadium:{kind:2},at:[1,(i-1)*5,0,-45-i*12]})
for(let s of [-1,1])for(let i=0;i<2;i++)spawn({stadium:{kind:3},at:[1,s*(i?2.8:5),0,i?-79:-55]})
export function step(){}
