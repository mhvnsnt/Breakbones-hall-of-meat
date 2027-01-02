# Breakbones story mode — Jan 1 2027
Owner Jan 1 20:17 CST: story mode follows the custom character,
Skate type of way + WWE 2K MyRISE type of way. Spawn Rider #13 is
main character/default. Signed Muse Fringe.

## Lead
Protagonist is the player's custom character (20 slots, creator doc).
No custom picked: Spawn Rider #13 leads, slot 0 locked never deleted.
In a custom's story #13 is mentor chapters 1-4, rival chapters 5-7,
ally or beaten rival in endings. Bill/results/boards show custom name.

## Chapters (7, 21 missions, 7 choices)
1 First Bill: meet #13, first bail, first bill becomes career debt.
  Choice pay down or ride in debt.
2 Spots and Sponsors: Skate career spots, filming lines, sponsor
  offers. Choice local shop / big brand / independent.
3 Garage: own vs steal vehicles, Grand Theft Auto beat, windshield
  test. Choice buy yours / jack theirs.
4 Rooftops: parkour free roam, wall-run, Bruce Lee flying kick beat.
  Choice crew / solo.
5 Thirteen Turns: rivalry ignites, head-to-head board, MyRISE-style
  promo/interview choices. Choice respect / heat.
6 Moon Exhibition: moon, zero-g, Big Bill attempt. Choice safe
  score / full send.
7 Hall of Meat Final: overall umbrella board final vs #13, settle
  the bill. Choice champion / legend or bust.
Free roam between chapters: missions, spots, garage, shop, boards
stay open; chapter missions are markers in the same world, GTA-style.

## Career bill/debt + RPG
Every hospital bill adds career debt; 10% of scored bill is garage
cash (live rule) used to pay debt, buy vehicles/clothing. Stats on
custom: boneStrength, painTolerance, style, vehicleSkill, parkour.
Sponsors/shop/boards pay career cash; money never buys score/rank.

## Rivalries + endings (5)
Respect/heat meters drive #13 rivalry. Endings: Hall of Meat Legend
(champion, debt cleared, respect), Respect Earned (#13 ally), Heel
Champion (#13 beaten), Big Bill (debt $1M+, hospital owns you),
Still Riding (free roam continues). New Game+ keeps custom/stats.

## Wired proven
src/story/story.mjs + gate src/story/test/story-gate.mjs PASS 48
checks: 7 chapters/21 missions/7 choices/5 endings, custom lead vs
#13 default, bill-to-debt + 10% cash, pay debt, mission/choice
gating chapter advance, respect/heat rivalry, ending resolution.
Gaps plain: cutscenes/voice/promo scenes, sponsor contracts, New
Game+ UI not built; Spawn wiring via Savi pack, proof film create
custom, chapter 1 with #13 mentor, choice, bill debt shown.
— Muse Fringe
