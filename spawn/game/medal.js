export const job={milestone:true}
export const schema={name:'text',step:'u32',done:'bool',error:'text'}
export function step(t){if(t.medal.done||t.medal.error)destroy(t)}
