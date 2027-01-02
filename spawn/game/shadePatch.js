export const schema='bool',local=true,vertexCount=6
export const shader=`fn fragment(c:VertexOutput)->vec4f{let q=(c.uv-.5)*2.;return vec4f(.005,.007,.02,.61*pow(max(0.,1.-dot(q,q)),2.));}`
export const pipeline={blend:true,depthWriteEnabled:false}
export function step(t){let g=t.host;if(!g?.gear||g.flight||g.at.z< -16||g.at.y>20.1){destroy(t);return}let z=g.at.z,m=g.gear.kind;t.at=[1,g.at.x,18.012+.30*Math.max(0,-10-z),z];t.rotation=[z< -10?-1.27934:-1.570796,0,0];t.size=m===3?[2.65,4.9,1]:m===2?[.85,2.44,1]:[.93,1.68,1]}
