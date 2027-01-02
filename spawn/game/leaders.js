export const schema={idx:'u8',rows:'text',done:'bool',error:'text'}
export const job={sql:'SELECT nick,bill,details FROM league WHERE board={idx} ORDER BY bill DESC,pilot LIMIT 5'}
export function step(t){if(t.leaders.done||t.leaders.error){if(t.player?.name)for(let p of having('walk','player'))if(p.player===t.player&&p.walk.queryId===t.leaders.idx)p.walk.response=t.leaders.error?'error':t.leaders.rows||'[]';destroy(t)}}
