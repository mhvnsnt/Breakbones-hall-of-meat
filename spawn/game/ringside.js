// Dec 26 supplied arena_module ropeLineM; arena-parameters rope_segment.
// Adapted into flush safety strips on the stadium walls, not imported models.
export const half=2.516,diameter=.0325
// beats.json held heights/radius, arena_physics.py rope capsule response
export const levels=[.4531,.9031,1.3531],radius=.099
export function strip(y,z){return Math.abs(z+23+13*Math.round((-z-23)/13))<=half&&z< -19&&z> -91&&levels.some(h=>Math.abs(h-y)<radius)}
export const rebound=[0,.3984]
// Strong Corner Whip Reaction guide: max measured pelvis height. Use as
// brace release height (a Breakbones choice), NOT as motion frames.
export const releaseHeight=1.254
