// Breakbones shop/customization economy. Owner artist designs, spoins, keep half. Muse Fringe Jan 1 2027.
// Pricing basis: 500 spoins = $6.99 (Spawn bundle), creator keeps half of spend.
export const SPOIN_USD = 6.99/500; // $0.01398 per spoin gross
export const KEEP = 0.5;
export const usd = s => +(s*SPOIN_USD).toFixed(2);
export const keepUsd = s => +(s*SPOIN_USD*KEEP).toFixed(3);

// Slots: deep customization. Every slot has free base set; paid = owner art / rare.
export const SLOTS = ["hairstyle","hairColor","skin","face","shirt","pants","shoes","jersey","deck","wheels","paintJob","decal","tradingCard","emote","trail"];
export const DECAL_SURFACES = ["shirt","pants","jersey","deck","carDoor","carHood","carRoof","helmet","wheelchair","pogo","unicycle"];
export const TIERS = { free:{price:0}, common:{price:25}, rare:{price:50}, epic:{price:100}, legendary:{price:250}, commission:{price:500} };

// Catalog: free keeps them playing, paid is want-buy owner art. Cosmetic only, zero score effect.
const item=(id,name,slot,tier,extra={})=>({id,name,slot,tier,priceSpoins:TIERS[tier].price,scoreEffect:0,...extra});
export const CATALOG = [
 // FREE base customization (deep, generous)
 item("hair-01","Buzz Cut","hairstyle","free"),item("hair-02","Dreads","hairstyle","free"),item("hair-03","Mohawk","hairstyle","free"),
 item("hair-04","Long Hair","hairstyle","free"),item("hair-05","Afro","hairstyle","free"),item("hair-06","Bald","hairstyle","free"),
 item("skin-01","Skin Tone 1","skin","free"),item("skin-02","Skin Tone 2","skin","free"),item("skin-03","Skin Tone 3","skin","free"),
 item("shirt-01","Plain Tee","shirt","free"),item("shirt-02","Tank Top","shirt","free"),item("pants-01","Jeans","pants","free"),
 item("pants-02","Shorts","pants","free"),item("deck-01","Starter Deck","deck","free"),item("paint-01","Factory Paint","paintJob","free"),
 item("jersey-13","13 Jersey","jersey","free",{note:"existing character jersey, saved, never deleted"}),
 // PAID owner-art tiers (decks 25 / jerseys 40 / paint 50 set by Savi offer, owner approved)
 item("deck-art-01","Owner Art Deck 1","deck","common"),item("deck-art-02","Owner Art Deck 2","deck","common"),item("deck-art-03","Owner Art Deck 3","deck","common"),
 {id:"jersey-art-01",name:"Owner Art Jersey 1",slot:"jersey",tier:"rare",priceSpoins:40,scoreEffect:0},
 {id:"jersey-art-02",name:"Owner Art Jersey 2",slot:"jersey",tier:"rare",priceSpoins:40,scoreEffect:0},
 {id:"jersey-art-03",name:"Owner Art Jersey 3",slot:"jersey",tier:"rare",priceSpoins:40,scoreEffect:0},
 item("paint-art-01","Owner Paint Job 1","paintJob","rare"),item("paint-art-02","Owner Paint Job 2","paintJob","rare"),item("paint-art-03","Owner Paint Job 3","paintJob","rare"),
 item("shirt-art-01","Owner Shirt Design","shirt","common"),item("pants-art-01","Owner Pants Design","pants","common"),
 item("decal-art-01","Owner Decal Pack","decal","common",{surfaces:DECAL_SURFACES}),
 item("hair-art-01","Owner Hairstyle","hairstyle","rare"),item("skin-art-01","Owner Skin","skin","epic"),
 item("card-pack-01","Trading Card Pack (5)","tradingCard","rare"),
 item("commission-01","Custom Commission (owner draws it)","decal","commission",{custom:true}),
];
export const CARD_SETS = [
 {set:"Hall of Meat Legends",rarities:{common:0.60,rare:0.25,epic:0.10,legendary:0.05},cardsPerPack:5,priceSpoins:50},
 {set:"Big Bill Moments",rarities:{common:0.60,rare:0.25,epic:0.10,legendary:0.05},cardsPerPack:5,priceSpoins:50},
];
// Commission workflow: request -> owner accepts -> spoins held -> art delivered in game -> release. No personal data.
export const COMMISSION = {priceSpoins:500,steps:["request in game (text only, no personal data)","owner accepts or declines","spoins held by Spawn","owner draws design","design added to game for that player","spoins released"],refundIfDeclined:true,ownerCanDeclineAny:true};
export function priceTable(){return Object.entries(TIERS).map(([tier,t])=>({tier,spoins:t.price,usd:usd(t.price),keepUsd:keepUsd(t.price)}));}
export function validateCatalog(c=CATALOG){
 const errs=[];
 for(const i of c){ if(!SLOTS.includes(i.slot))errs.push(i.id+" bad slot");
   if(i.scoreEffect!==0)errs.push(i.id+" pay-to-win");
   if(i.tier==="free"&&i.priceSpoins!==0)errs.push(i.id+" free priced"); }
 const free=c.filter(i=>i.tier==="free").length, paid=c.length-free;
 if(free<10)errs.push("free set too thin");
 return {ok:errs.length===0,errs,free,paid,total:c.length};
}
