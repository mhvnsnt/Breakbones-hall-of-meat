export const schema={nick:'text',items:'text',done:'bool',error:'text'}
export const job={sql:`INSERT INTO league(pilot,board,nick,bill,details) SELECT {me},value->>0,{nick},value->>1,value->>2 FROM json_each({items}) WHERE {me} IS NOT NULL AND value->>1 BETWEEN 1 AND 5000000 ON CONFLICT(pilot,board) DO UPDATE SET bill=excluded.bill,nick=excluded.nick,details=excluded.details WHERE excluded.bill>league.bill`}
export function step(t){if(t.postBill.done||t.postBill.error)destroy(t)}
