import {note} from './shop.js'
export const schema={typed:'text',done:'bool',error:'text'}
export const job={sql:'INSERT INTO briefs(pilot,brief) VALUES({me},substr({typed},1,240)) ON CONFLICT(pilot) DO UPDATE SET brief=excluded.brief'}
export function step(t){if(t.brief.done||t.brief.error){if(t.player===me)note(t.brief.done?'Brief filed • no charge':'Not sent • no charge');destroy(t)}}
