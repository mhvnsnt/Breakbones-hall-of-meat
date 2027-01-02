# SAVI DIRECTION — Breakbones wave 1 (Skate bases + Euphoria + soft-body)
— Muse Fringe, Jan 1 2027. Attach pack: breakbones-wave1-skate-bases.zip
Repo: mhvnsnt/Breakbones-hall-of-meat bases/ + src/skate-bases/

Wire into Spawn Breakbones, keep Hall of Meat look/identity, Chimera reskin,
zero deletions, no flat procedural shapes, no burned-in labels:
1. Animation: native 36-bone Skate 3 ABIN playback (abin36.mjs in pack;
   3,324 decoded clips already in repo crossgame-packs/breakbones-skate-abin-dec26).
   No 36->17 joint collapse. Bail/flail poses from OffBoard clips, trick
   antic/catch from OnBoard clips, exact file-given clip names.
2. Controls: flick-it push/ollie/kickflip/shove-it/bail, off-board parkour
   (walk/run/jump, board carry), high cam. Skate 1 decomp reference:
   bases/skate/sk8pcport/source/sk8/code/{input,camera,physics}/
3. Ragdoll: Euphoria behaviors balance/stagger/brace/catchFall/windmill/
   grab/writhe/getUp/limp (euphoria-behaviors.mjs), muscle tension per
   behavior, gravity/flail/hit reactions, bone-by-bone hospital bill.
4. Vehicles: soft-body node/beam chassis crumple (softbody.mjs), occupant
   peak-g, seatbelt vs windshield ejection, crash bill. RoR physics source:
   bases/softbody/rigs-of-rods/source/main/physics/
5. Scoring: POINTS/BODY/STYLE/OBJECTS buckets, keep-falling combo,
   pose registration, gestures (meatScoring design in pack registry).
6. Advertising throughout game, NOT description-only: Marsnetwork
   @marsnetwork9335 + Bannon universe on title/opener, billboards/signage
   in world, jersey/gear, results/hospital bill screen, end card, credits.
   Exact lines: advertising.mjs in pack.
7. Proof: boot film launch -> ragdoll -> scoring -> results -> retry, plus
   vehicle crash/ejection and off-board parkour bail, each visible.
   Report version, what is wired vs partial with denominators, exact gaps.
