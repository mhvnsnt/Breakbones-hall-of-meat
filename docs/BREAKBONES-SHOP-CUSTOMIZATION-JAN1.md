# Breakbones Shop and Customization Economy (Jan 1, 2027)
Owner words Jan 1 20:08 CST: he is an artist, draws designs, players buy with real money.
Shirts, pants, decals on clothing/boards/cars/items, trading cards, paint jobs, clothing,
skins, hairstyles, deep customization. Free stuff keeps them playing, paid stuff they want
to buy. Specific custom commission for spoins if they spend it. Signed Muse Fringe.

## Money math exact
Players buy spoins real money: 500 spoins $6.99, 1,050 $12.99. Creator keeps half of spend.
| Tier | Spoins | Player pays | Owner keeps |
|---|---|---|---|
| Free | 0 | $0 | $0 |
| Common (deck, shirt, pants, decal) | 25 | $0.35 | $0.17 |
| Jersey (Savi offer) | 40 | $0.56 | $0.28 |
| Rare (paint job, card pack) | 50 | $0.70 | $0.35 |
| Epic (owner skin) | 100 | $1.40 | $0.70 |
| Legendary | 250 | $3.50 | $1.75 |
| Custom commission | 500 | $6.99 | $3.50 |
Small per sale, volume game. 100 deck sales = $17.50 kept. Cosmetics also keep players
playing, which feeds Creator Fund daily pool and scoreboard chasing.

## Free vs paid split (owner rule)
FREE, deep and generous, to stay playing: 6 hairstyles, skin tones, plain shirt/tank,
jeans/shorts, starter deck, factory paint, 13 jersey (existing, saved, never deleted).
More free drops every wave so free players never feel locked out of looking like themselves.
PAID, want-buy: owner-drawn art only. Decks, jerseys, paint jobs, shirt/pants designs,
decal packs, owner hairstyles/skins, trading card packs, commissions. If it is not
something a player would point at and say "I want that", it goes free or does not ship.

## Customization slots
hairstyle, hairColor, skin, face, shirt, pants, shoes, jersey, deck, wheels, paintJob,
decal, tradingCard, emote, trail. Deep customization free at base in every slot over waves.

## Decal system
One decal design applies to many surfaces: shirt, pants, jersey, deck, car door/hood/roof,
helmet, wheelchair, pogo, unicycle. Buy once, place on any owned surface, scale/rotate.
Owner art intake: drawing scanned/photo, cleaned alpha (clean alpha law, no square crops),
saved in repo characters/clothing registry with hash, never deleted.

## Trading cards
Sets: Hall of Meat Legends, Big Bill Moments. Pack 5 cards, 50 spoins.
Rarity: common 60%, rare 25%, epic 10%, legendary 5%. Cards show character/moment,
arena, mode, bill. Collecting only, no score effect. Duplicate trade later wave.

## Custom commission workflow
1. Player requests in game, text description only, no personal data collected.
2. Owner accepts or declines, can decline any, no reason needed.
3. 500 spoins held. Declined = full refund.
4. Owner draws it, design added in game for that player (decal/shirt/deck/car).
5. Spoins released on delivery. Owner keeps $3.50 of $6.99.
Commission slots limited per week so owner art time is respected; price can rise with demand.

## Anti pay-to-win, score fairness
Every shop item scoreEffect = 0, gate enforced in code. Hospital bill, scoreboards,
achievements, rankings are skill/creativity only. Money buys look, never rank.
No paid bone strength, no paid score multiplier, no paid vehicle speed. Ever.

## Code
src/shop/shop.mjs catalog 32 items (16 free, 16 paid), price table, decal surfaces,
card sets, commission flow. Gate src/shop/test/shop-gate.mjs PASS 12 checks.
