export const job={score:true}
export const schema={board:'text',value:'u32',done:'bool',error:'text'}
export function step(t){if(t.entry.done||t.entry.error)destroy(t)}
