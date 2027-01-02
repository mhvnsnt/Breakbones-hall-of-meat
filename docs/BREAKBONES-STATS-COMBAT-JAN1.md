# Breakbones stats + combat — Jan 1 2027 — Muse Fringe

Owner Jan 1 20:19 CST: stat systems built around game canon, pull Skyrim
stat trees way, trees about sports/vehicles/things, add combat GTA style
and wrestling, skateboard hit people, kick while on scooter/bikes/
motorcycles GTA 6 style, hit people opening car door, kick out door if no
car door, all that type of stuff.

## Skyrim way, Breakbones canon
Research: Skyrim 18 skills level by USE (start 15, cap 100), skill-ups
raise character level, 1 perk point per level, perks need skill level +
prerequisite perk, Legendary resets 100 to 15 and refunds perks.
Sources: UESP Skyrim Skills/Perks, tamrielsaga skill hub.
No Skyrim code/assets used; system shape only, trees are ours.

8 trees, 40 perks, code src/stats-combat/statsCombat.mjs gate PASS 34:
- Skate: Push Power, Pop, Board Control, Hall of Meat, Thirteen (100)
- Parkour: Soft Landing, Wall Runner, Cat Grab, Rooftop, Mirror's Edge
- Vehicles: Driver, Drift, Seatbelt Sense, Stunt Driver, Grand Theft
- Body: Bone Density, Pain Tolerance, Get Up, Iron Ribs, Unbreakable
- Medical: First Aid, Bill Reader, Insurance (debt only, score bill
  unchanged, no pay-to-win), Surgeon, Frequent Patient
- Combat: Hands, Board Weapon, Grappler, Vehicle Fighter, Bruce Lee
- Style: Fresh, Pose, Crowd Favorite, Icon, Legend Look
- Garage: Wrench, Paint, Tuner, Collector, Full Garage
Level up choice Body/Stamina/Style +10. Trainers later: #13 trains
Skate/Combat, hospital trains Medical, garage trains Garage, 5 sessions
per character level, cap 90, last 10 by use (Skyrim rule kept).
Standing-stone equivalent: sponsor banners +20% tree XP, one active.

## Combat moves (10, frame data in code)
Punch, Flying Judo Kick (Bruce Lee achievement on civilian/person/player,
never wall), Skateboard Swing (board in hand), Grapple Throw (wrestling,
paired), Scooter Kick, Bike Kick, Motorcycle Kick (side kick while riding,
GTA 6 style, too fast over 80 km/h becomes crash not clean kick),
Car Door Hit (open door swung into somebody), Kick Door Out (door missing
or open, kick out through it), Door Slam (paired).
Hits price receiver injury into hospital bill, receiver state stagger/
knockdown/thrown ragdoll, combat XP by use. Heat/respect consequences in
story/free roam: hitting civilians raises heat, rivals respect it.

## Paired gate, snowball method
Paired moves (grapple throw, flying judo kick, door slam) are ONE unit,
attacker+receiver locked same start frame. Before showing: hand target
median 30mm/worst 60mm, penetration 0 frames over 10mm, facing dot 0.98+,
foot slide 10mm, end sync 20mm/3deg, hitbox overlay film. Unchecked box
named plain, not done. Code pairedGatePass() enforces numbers.

## Bases pulled actual files, license-clean
bases/stats-combat/ (manifest appended):
- Preptics/SkillTreeOSS MIT head 3d57c74f: LICENCE, lib/autoLayout.ts,
  lib/builder-utils.ts. DAG prerequisite tree + layout reference for perk
  constellation UI.
- ItipatS/HoloArena MIT head 79731236: LICENSE, Combat/Hitbox.cs,
  Hurtbox.cs, FighterAttackModule.cs, AttackData_SO.cs. Hitbox/hurtbox,
  attack data, combo reference.
Registry only: Skyrim/UESP design reference, GTA/WWE/Tekken combat
reference, no retail code/assets. OpenMW GPL study only, not vendored.

## Gaps plain
Spawn wiring via Savi pack, animations for new moves not built yet (paired
gate decides), perk UI constellation not built, trainers/sponsors design
only, online combat anti-cheat bounds later. Score fairness: perks change
ability, never buy rank; Insurance cuts debt not score bill.
— Muse Fringe
