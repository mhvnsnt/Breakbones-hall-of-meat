# Breakbones vehicles, ownership, reference achievements, Jan 1 2027

Signed Muse Fringe. Owner orders Jan 1 2027 19:48 to 19:50 CST.

Owner words: achievement "Grand Theft Auto" first time steal or jack a
car that is not yours, own vehicles in the game like Grand Theft Auto,
different little references. "Bruce Lee" flying judo kick pose, hit a
civilian, person, or player. Wheelchair vehicle option, bail using
wheelchair is "Happy Wheels". Muse can come up achievements too. Owner
approved: FlatOut windshield ejection at speed, Mirror's Edge wall run
bail, Hall of Meat first bone card, Moon Landing first moon bail, Crash
Test Dummy test wall. More suggestions welcome as work goes, owner will
give more names.

## Owner three, exact, first in list

1. Grand Theft Auto: steal a car that is not yours for the first time.
   Fact: firstSteal from takeVehicle, or stolenVehicle with career
   stolenCount 1. Owned car never counts as a steal.
2. Bruce Lee: pose flying-judo-kick, hitTarget civilian, person, or
   player. Hitting a wall does not count, gate proven.
3. Happy Wheels: ride or vehicle wheelchair, bailed. Riding without a
   bail does not count, gate proven.

## Owner approved Jan 1 19:50 CST

- FlatOut: windshield ejection at vehicle speed 25 m/s or more.
- Mirror's Edge: bail out of a wall run.
- Hall of Meat: first bone card, first broken bone.
- Moon Landing: first bail on the moon (arena, gravity, or mode moon).
- Crash Test Dummy: hit the test wall.

Marked ownerVerdict APPROVED in code.

Owner approved second set Jan 1 19:50 CST: Tony Hawk land skate trick
combo, BeamNG soft body crash crumple 0.4 strain or more, Wipeout full
wipeout state, Zero Gravity bail in zero gravity, Traffic get hit in
traffic, Big Bill exact first $100,000 hospital bill.

## Muse suggested, owner verdict pending

Two Wheels No Brakes (wheelchair score), Title In My Name (first owned
vehicle), Full Garage (own 5), Stunt Double (5 stars on 3 missions),
Yard Sale, Full Send, Frequent Flyer, Bone Collector, Insurance
Nightmare, Meat Wagon (hit by ambulance), Frequent Patient. Marked
suggested muse-suggested, ownerVerdict pending. Owner can rename, cut,
or approve any. Suggestions keep coming as work goes, always marked
pending until owner says approved.

## Vehicles and ownership, wired in competitive.mjs

VEHICLES catalog 9: Sedan $8,000, Pickup Truck $12,000, Sports Car
$45,000, Motorcycle $9,000, Bicycle $600, Wheelchair $1,200,
Skateboard $150, Pogo Stick $200, Unicycle $350. Cars and bikes
stealable, rides borrowable. Prices are design values for Savi wiring,
owner can change.

Garage: career.garage owned ids, buyVehicle checks ownable, already
owned, money. takeVehicle: owned means just get in, not owned and
stealable means a steal and stolenCount goes up, first steal flags the
Grand Theft Auto fact. Wheelchair is a real vehicle option in the list,
ownable, garage slot 1, boards by vehicle wheelchair, achievement
Happy Wheels on bail.

Design next waves: garage screen, vehicle select from owned garage,
steal animation and wanted/heat if owner wants it, sell and repair,
customization, per vehicle scoreboards already in competitive boards.

## Reference risk, plain

Names are references only. No logos, art, music, fonts, or likeness
from Grand Theft Auto, Bruce Lee, Happy Wheels, FlatOut, Mirror's Edge,
or Skate Hall of Meat. Achievement names that name a game or a real
person carry trademark and right of publicity risk if the game is sold
with them prominent in marketing. Safer ship route if needed: keep
names in game as parody reference, keep them out of store page
headlines and ads, rename on owner call. This is a plain risk note, not
legal advice. Owner named these, owner decides.

## Gate

node src/competitive/test/competitive-gate.mjs PASS 67 checks.
53 achievements defined. Owner three exact first, approved five marked
APPROVED, suggested set marked pending, wheelchair in vehicle list,
steal, buy, owned not a steal, all gate proven.

## Savi wiring

Updated pack crossgame-packs/breakbones-competitive-jan1: competitive
code, gate, this doc, direction. Wire vehicle select including
wheelchair, garage and ownership, steal first time popup Grand Theft
Auto, flying judo kick pose with person hit popup Bruce Lee,
wheelchair bail popup Happy Wheels, approved five popups, suggested
set shown as pending in profile until owner verdict. Proof film:
steal a car popup, wheelchair bail popup, flying judo kick hit popup.
No burned in labels.
