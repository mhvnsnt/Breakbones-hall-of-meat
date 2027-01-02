import {CATALOG,priceTable,validateCatalog,usd,keepUsd,DECAL_SURFACES,CARD_SETS,COMMISSION} from "../shop.mjs";
let n=0; const ok=(c,m)=>{if(!c)throw new Error(m);n++;};
const v=validateCatalog(); ok(v.ok,"catalog "+v.errs); ok(v.free>=10,"free deep"); ok(v.paid>=10,"paid set");
ok(CATALOG.every(i=>i.scoreEffect===0),"anti pay-to-win: cosmetic only");
ok(usd(500)===6.99,"500 spoins $6.99"); ok(Math.abs(keepUsd(25)-0.175)<0.01,"deck keep ~17c");
ok(Math.abs(keepUsd(50)-0.35)<0.01,"paint keep ~35c"); ok(Math.abs(keepUsd(500)-3.5)<0.05,"commission keep ~$3.50");
ok(DECAL_SURFACES.includes("carDoor")&&DECAL_SURFACES.includes("deck")&&DECAL_SURFACES.includes("shirt"),"decal surfaces");
for(const s of CARD_SETS){const sum=Object.values(s.rarities).reduce((a,b)=>a+b,0);ok(Math.abs(sum-1)<1e-9,"rarity sums 1");}
ok(COMMISSION.refundIfDeclined&&COMMISSION.ownerCanDeclineAny,"commission safe");
console.log("PASS",n,"checks",JSON.stringify({free:v.free,paid:v.paid,total:v.total,prices:priceTable()}));
