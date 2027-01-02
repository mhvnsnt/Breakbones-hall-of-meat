# Breakbones competitive systems, Jan 1 2027

Signed Muse Fringe.

Owner order Jan 1 2027 19:39 to 19:40 CST, his words: as we make the game
we make these moments, upgrade the score so you can get a higher score,
make it a competitive thing, scoreboard, online and offline play,
competitive style, scoreboards for every mission, every mode, every arena,
every vehicle or thing you can get on, even every style or parkour,
achievements, ranking systems. Plus the overall umbrella: highest score
across all arenas and modes, entry displays arena, mode, mission, vehicle
and style, per arena, per mode and per mission rankings and an overall
ranking across all of it.

## What is wired repo side, proven

Code: `src/competitive/competitive.mjs`, gate
`src/competitive/test/competitive-gate.mjs`, PASS 38 checks Jan 1 2027.
It builds on the existing `src/game/meatScoring.ts` buckets, multiplier and
5 second keep falling combo. It does not replace it.

Score model, higher scores possible:
- Hospital bill is the headline: $1 of bill = 1 base point, uncapped.
- Broken bone 1,000, skull 2,000. Airtime 600 per second, fall height 200
  per meter, top speed 80 per m/s, rotation 300 each, bail time 400 per
  second, vehicle speed at crash 25 per m/s, object 500, pose 1,500,
  gesture 750.
- Style events use Tony Hawk repeat diminishing: 100 percent, 50, 25, 10.
  Spamming one pose stops paying, variety pays.
- Multiplier grows 0.25 per combo event, bone and pose, cap raised to 10
  from the meat card cap of 5. A $60,150 windshield run with 9 bones scores
  441,700 in the gate. A mega run scores 2,788,000. The ceiling is the
  physics and the bill, not an artificial cap.
- Missions run FlatOut style: 3 attempts, best counts. Mission stars
  Stuntman style: 1 to 5 stars at score thresholds.

Scoreboards, one entry lands on every board it belongs to:
- `overall` umbrella across all arenas and modes, plus `overall:alltime`,
  season, week and day boards.
- Per arena, per mode, per mission, per vehicle, per ride (skateboard,
  pogo, unicycle and everything you can get on), per style, per parkour
  move, plus arena plus mode, arena plus vehicle and mode plus vehicle
  combination boards.
- Every row displays rank, player, score, bill, arena, mode, mission,
  vehicle or ride, style, parkour, bone count, multiplier and time.
  Overall number 1 still shows where and how it was set.
- Offline local board works now, personal best per player per board,
  around me window, ties go to the earlier run.
- Online ready shape is the Nakama leaderboard record: leaderboard id,
  score, subscore carrying the bill, metadata carrying arena, mode,
  mission, vehicle, style, parkour, bones, multiplier and build.
  Server side validation bounds reject out of range scores before they
  post. Authoritative submission means the client alone cannot post a
  fake number once the server is up.

Ranking:
- Score tiers: First Bail, Broke Something, ER Regular, Sixty Grand Club
  at $60,150, Full Body Cast, Bankrupt, Out of Network, Hall of Meat
  Legend at 1,000,000.
- Head to head rating for Meat Duel and online versus, Glicko family.
  Even match win is plus 16 in the gate. Tiers Rookie to Hall of Meat
  Legend. Full Glicko-2 base vendored for the server build.

Achievements: 28 defined and evaluated in code, including Flew Out The
Windshield, Broke Every Bone, Hit By A Vehicle, Parkour Bail, Wall Run
Wipeout, Pogo Problems, One Wheel Down, Kickflip To Hospital, Sixty Grand
Club, Out Of Network at $250,000, Bankrupt at $1,000,000, Head First,
Keep Falling, No Seatbelt, Belted And Broken, Traffic Pileup, Jumped Off
Whatever, Story Mode Star, Overall Top 10, Highest Score Period, Every
Arena, Everything You Can Get On and Meat Duel Winner.

## Pre-done bases pulled, actual files

In `bases/competitive/`, manifest `bases/competitive/MANIFEST.json`:
- heroiclabs/nakama, Apache-2.0, head 50fa3bfe: server leaderboard core
  and rank cache source. Dynamic and seasonal leaderboards, tournaments
  that link into leagues, authoritative records.
  https://github.com/heroiclabs/nakama
- heroiclabs/nakama-js, Apache-2.0, head c7ae5c9f: JavaScript client
  leaderboard test, the client call shape Spawn web code mirrors.
- dcodeIO/FalseSkill, Apache-2.0, head 0fa4506d: literal Glicko-2 in
  TypeScript with its test. Glicko itself is public domain.
  https://github.com/dcodeIO/FalseSkill/
- googleforgames/open-match, Apache-2.0, head d781be1a: registry only,
  matchmaking for online versus later, not vendored this wave.
No retail files, no secrets, licenses preserved next to the code.

## Ranking systems research, what each game taught us

- Skate 3 Hall of Meat: the bail is a combo, 5 seconds to keep falling,
  every fall in the window adds to the same card. Community ReSkate
  scoring pays per bail second, fall meter, air second, top speed,
  rotation, hard hit, 1,000 per broken bone, 2,000 head, 2,000 car.
  Our model keeps those bones and adds the bill on top.
  https://thunderstore.io/c/reskate/p/FredrikHi/Skate3_Hall_of_Meat/v/2.3.0/
- Tony Hawk: base score times combo count, spin adds multiplier, repeat
  trick value drops 100, 50, 25, 10 percent. Trick Attack is pure highest
  total in the time. We took diminishing and multiplier growth.
  https://archive.org/stream/kirklands-manual-labor-nintendo-game-boy-advance-usa-4k-version/Tony%20Hawk%27s%20Pro%20Skater%203%20%28USA%29_djvu.txt
- SSX: multiplier builds to 20x, banking the combo before a wreck is the
  skill. Our keep falling window is the same decision: push or bank.
  https://gamefaqs.gamespot.com/boards/615810-ssx/62336210
- Stuntman Ignition: 1 to 5 stars per scene, string stunts inside about
  3 seconds to grow the multiplier, stars unlock the career. Our story
  missions use star thresholds the same way.
  https://giantbomb.com/wiki/Games/Stuntman_Ignition
- FlatOut: driver ejection mini games, long jump, high jump, darts,
  bowling, 3 attempts, best result counts, bronze silver gold tiers,
  hotseat head to head. Our mission attempts and duel turns follow it.
  https://www.gamespot.com/reviews/flatout-review/1900-6129380/
- PAIN PS3: launch the ragdoll, points for pain and destruction,
  multiplier for poses, serious injuries and objects hit, Ooch nudge
  keeps the chain alive, Paindemonium highest single launch, local and
  online multiplayer. Closest ancestor for score equals injury.
  https://www.pushsquare.com/reviews/2010/11/pain_psn
- Turbo Dismount: injury to the rider worth far more than vehicle
  damage, head impacts pay extra, per course records, global
  leaderboards, scores into the millions. Our bill over vehicle weighting
  matches it.
  https://oyunclubnet.com/turbo-dismount/
- Nakama tournaments and seasons give the online structure: weekly and
  seasonal boards reset, alltime never does, leagues chain tournaments.

## Is there exactly a game built like Breakbones yet

Honest answer: no exact one found. Pieces exist in other games, the full
combination does not. Checked Jan 1 2027:

- Skate 3 Hall of Meat has the bail combo, bone card and injury score,
  inside a skateboarding game. No vehicles you drive, no windshield
  ejection, no parkour free roam story, bill is not the headline score
  across every mode.
- PAIN has launch, injury points, multiplier chaining and multiplayer,
  in fixed destructible stages. No skate, no driving, no free roam,
  no hospital bill per bone, no story RPG.
- Turbo Dismount has vehicle crash injury scoring and leaderboards, as a
  launch and watch course game. You do not walk, skate, parkour or drive
  free roam, and there is no per bone hospital bill.
- FlatOut has windshield ejection and ragdoll mini games inside a racing
  game. Injury is not scored as a bill, no skate or parkour, no free
  roam on foot.
- Happy Wheels has ragdoll injury on rides in 2D obstacle courses, goal
  is reaching the finish, injury is survival not score. No bill, no 3D
  free roam, no competitive boards per arena and vehicle.
  https://www.playfiddlebops.com/happy-wheels/
- BeamNG.drive has soft body vehicle destruction. Base game has no
  injury score or hospital bill. Mods add dummy injury, one mod adds a
  hospital bill and permadeath in career, another a score minigame, but
  they are mods on a driving simulator, no skate, parkour, story RPG or
  umbrella scoreboard.
  https://www.beamng.com/resources/aftermath-hospitalization-and-fatality-permadeath.39799/
- Stuntman has career stunts, stars and score, driving only, injury is
  failure not the score.
  https://www.gamespot.com/articles/hands-onstuntman/1100-2847964/
- People Playground has deep ragdoll injury simulation, deliberately no
  score, no missions, no scoreboard.
  https://sandboxplayground.io/people-playground
- GTA has free roam, vehicles, parkour-ish movement, Euphoria ragdoll
  and a hospital fee on death, capped at $5,000 in GTA V, charged as a
  penalty. Injury is never the score and there is no Hall of Meat board.
  https://thegta.wiki/wiki/hospitals/

What is unique in Breakbones is the combination as one game: ragdoll
injury priced bone by bone into a hospital bill that IS the score, skate
bailing, driving and windshield ejection, getting hit by vehicles,
on foot parkour, free roam jump off whatever, story missions and RPG
stats, and competitive scoreboards over every slice of it plus one
overall umbrella where the highest score period shows its arena, mode,
mission, vehicle and style. Each ingredient has a proven ancestor above.
No shipped game found puts them together. That is the lane, and the
honest limit: this is a search of known games and mods Jan 1 2027, not a
legal novelty opinion.

## Waves

1. This wave: score model, boards, achievements, ranking, online shape,
   proven repo side, Savi pack to wire into the Spawn game.
2. Spawn wiring: results card submits to offline board, boards screen
   with overall first and filters per arena, mode, mission, vehicle,
   style and parkour, achievement popups, tier on profile.
3. Online: Nakama server or Spawn native if it surfaces one, authoritative
   submission, weekly and seasonal boards, Meat Duel turns online,
   Glicko rating, anti-cheat bounds from validateOnlineRecord.
4. Moments: replay clip attached to top entries, ghost of the overall
   number 1 run, daily challenge seed board.

Gaps named plain: online server not stood up this wave, Spawn game does
not show boards yet until Savi wires the pack, achievement icons not
drawn, no anti-cheat beyond bounds validation until server authoritative
physics checks exist.

Signed Muse Fringe.
