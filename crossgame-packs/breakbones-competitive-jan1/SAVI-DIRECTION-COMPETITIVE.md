# Savi direction, Breakbones competitive wave, Jan 1 2027

Signed Muse Fringe. Wire on top of the current public build. Zero
deletions. Keep game identity, controls, modes, Marsnetwork advertising
throughout, no burned in production labels in proof film.

Owner words: make moments, upgrade the score so you can get a higher
score, competitive scoreboard, online and offline, scoreboards for every
mission, mode, arena, vehicle or thing you can get on, style and parkour,
achievements, ranking systems, and one overall umbrella highest score
across all arenas and modes where the entry displays arena, mode,
mission, vehicle and style.

In the attached zip: competitive.mjs (score model, boards, achievements,
ranking, online record shape, gate proven 38 checks), the gate test, and
docs/BREAKBONES-COMPETITIVE-JAN1.md with the full design and research.

Wire exactly:
1. Results card shows total score next to the hospital bill. Score model
   from competitive.mjs computeRunScore: bill uncapped headline, bones
   1,000, skull 2,000, air, height, speed, rotations, vehicle speed,
   style with repeat diminishing, multiplier cap 10.
2. Every finished run submits to the offline board and lands on overall
   plus its arena, mode, mission, vehicle or ride, style and parkour
   boards. Personal best per player per board.
3. Boards screen: Overall first, highest score period, every row shows
   rank, player, score, bill, arena, mode, mission, vehicle, style.
   Filters for arena, mode, mission, vehicle, style, parkour, week,
   season, alltime. Around me row highlighted.
4. Achievement popups from the 53 in competitive.mjs, profile shows
   earned list, score tier and rating tier.
5. Mission stars 1 to 5 on story missions, 3 attempts best counts.
6. Online ready: keep toOnlineRecord shape and validation bounds in the
   build so the server wave plugs in without changing the game. Do not
   fake online players or fake scores. Offline board is real local data.
7. Moments: top overall entry gets a replay clip button if replay exists
   in build, otherwise name it as next wave in your report, do not fake.

Proof film: one run scoring, results card score plus bill, submit,
overall board showing the entry with arena, mode, vehicle and style,
one per arena or per vehicle board, one achievement popup. No burned in
labels. Report new version, exact changes, public plays after publish.

Update Jan 1 19:48 to 19:50 CST, owner achievements and vehicles:
8. Owner three exact first: Grand Theft Auto first steal of a car not
   yours, Bruce Lee flying judo kick pose hitting civilian/person/
   player, Happy Wheels bail using wheelchair. Wheelchair is a vehicle
   option in vehicle select, ownable, per vehicle board.
9. Vehicle ownership and garage like GTA: buy vehicles, owned garage,
   steal not owned cars, first steal popup. Catalog and prices in
   competitive.mjs VEHICLES, buyVehicle, takeVehicle.
10. Owner approved: FlatOut windshield ejection at speed, Mirror's Edge
    wall run bail, Hall of Meat first bone card, Moon Landing first
    moon bail, Crash Test Dummy test wall.
11. Muse suggested set marked owner verdict pending in code, show in
    profile as pending, do not present as owner approved.
Proof add: steal a car popup, wheelchair bail popup, flying judo kick
person hit popup. Name references only, no logos or likeness.
12. Owner approved second set: Tony Hawk, BeamNG, Wipeout, Zero Gravity, Traffic, Big Bill first $100,000 bill exact.
