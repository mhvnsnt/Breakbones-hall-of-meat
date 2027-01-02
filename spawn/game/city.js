for(let i=0;i<4;i++)for(let j=0;j<9;j++)for(let s of [-1,1]){
 let h=14+i*8+((i*23+j*37+(s+1)*17)%39)
 spawn({tower:{n:(j+i+(s+1))%3},at:[1,s*(32+i*24+Math.sin(j*31)*4),h/2,20-j*22-i*4],size:[14+3*Math.sin(j*17),h,15+2*Math.sin(i+j)],color:[.77,.058,235+12*j%50]})
}
export function step(){}
