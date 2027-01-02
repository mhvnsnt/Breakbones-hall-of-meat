const mistData=new Float32Array(4)
export const buffers={mistData}
on('frame',()=>{for(let o of having('walk'))if(o.player===me&&mistData[0]!==Math.fround(o.mist||0)){mistData[0]=o.mist||0;gpu.writeBuffer(mistData)}})
export const shader=`var<uniform> mistData:vec4f;
fn post(c:vec3f,uv:vec2f)->vec3f{if(mistData.x<=0.){return c;}return mix(c,vec3f(.34,.42,.59),1.-exp(-mistData.x*min(depth(uv),150.)));}`
