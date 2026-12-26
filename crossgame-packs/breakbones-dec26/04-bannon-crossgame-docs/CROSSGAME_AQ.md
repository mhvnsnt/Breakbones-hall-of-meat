# Cross-game moves lane AQ — Urban Reign / WWE All Stars / Wrestling Empire

54 selectable/previewer slots (UR 19, All Stars 20, Empire 15). Clips 0/54 held — extraction routes in registry, honest.

## Systems labelled vs 2K26

- **ur_region_targeting** [Urban Reign] PARTIAL: direction modifies strike/grapple to head/upper/lower; regional damage bonus. 2K26 has limb targeting, not this 3-region guess system (https://www.gamespot.com/reviews/urban-reign-review/1900-6133344/)
- **ur_dodge_deflect_guess** [Urban Reign] CUSTOM_LAYER: no block; timed dodge neutralizes, direction+dodge deflects, grapple reversal = guess head/upper/lower (https://en.wikipedia.org/wiki/Urban_Reign)
- **ur_air_grapple_juggle** [Urban Reign] PARTIAL: 3-hit launcher -> juggle -> air grapple/special/reposition choice (https://culturedvultures.com/awesome-forgotten-noughties-games-urban-reign/)
- **ur_spa** [Urban Reign] CUSTOM_LAYER: Special Arts neutral/strong/combo/status, buffered, only countered by SPA (https://giantbomb.com/wiki/Games/Urban_Reign)
- **ur_mod_editor** [Urban Reign Redux mod] EXTRACTION_ROUTE: community editor move viewer loads every move from own ISO, timeline hitbox frames, swap strings/throws/specials (https://github.com/Jasonafex/urban-reign-redux)
- **as_classes** [WWE All Stars] CUSTOM_LAYER: Acrobat/Brawler/Big Man/Grappler classes change moves available (https://www.gamespot.com/articles/wwe-all-stars-character-classes-revealed/1100-6298355/)
- **as_chain_grapple** [WWE All Stars] PARTIAL: Grapplers chain grapples, pin from positions; every grapple reversible (https://wweallstar.fandom.com/wiki/Tutorial:_How_to_Play)
- **as_reversal_of_reversal** [WWE All Stars] PARTIAL: counter any move incl signature/finisher, reversals of reversals; signature reversal costs energy (https://www.gamesradar.com/wwe-all-stars-hands-on-preview/)
- **as_juggle** [WWE All Stars] CUSTOM_LAYER: charged strikes/big-man stomp launch into juggling combos, over-the-top arcade physics (https://www.trueachievements.com/n3004/wwe-all-stars-character-classes)
- **we_any_to_any** [Wrestling Empire] CUSTOM_LAYER: unique animation system allows any move to transition into any other at any moment (https://www.nintendo.com/us/store/products/wrestling-empire-switch/)
- **we_final_destinations** [Wrestling Empire] PARTIAL: hold command before move ends to transition into hold/pin; press nothing for natural end (https://manuals.plus/mdickie/wrestling-empire-v1-2-6-manual)
- **we_probabilistic_reversal** [Wrestling Empire] CUSTOM_LAYER: reversals by skill/size/struggle direction; holding grapple raises parry; grapple on ground rises into move (https://manuals.plus/mdickie/wrestling-empire-v1-2-6-manual)
- **we_adrenaline** [Wrestling Empire] PARTIAL: adrenaline rush 10% stronger, triggered move becomes finisher or stronger version (http://mdickie.com/guides/wempire.pdf)
- **we_move_authoring** [MDickie older wrestling games] EXTRACTION_ROUTE: documented move authoring: source animation frames, attacker/defender anim pair, reversal process, timing/sound - model for BANNON variation builder (https://mdickie.com/code_wm2008_moves.htm)

## Slots

- AQ_UR_01 Regional Strike Head (Urban Reign) [strike] — directional region targeting head/upper/lower
- AQ_UR_02 Regional Strike Upper Body (Urban Reign) [strike] — directional region targeting
- AQ_UR_03 Regional Strike Lower Body (Urban Reign) [strike] — directional region targeting
- AQ_UR_04 Regional Grapple Head (Urban Reign) [grapple] — high grapple, guess-region reversal
- AQ_UR_05 Regional Grapple Lower (Urban Reign) [grapple] — low grapple, guess-region reversal
- AQ_UR_06 Air Grapple Powerbomb (Urban Reign) [grapple] — juggle then air grapple; dash = running variant
- AQ_UR_07 Running Powerbomb (Urban Reign) [grapple] — dash modifier mid-grapple
- AQ_UR_08 Stunner (Urban Reign) [grapple] — wrestling move in Brad Hawk set
- AQ_UR_09 Leg Whip (Urban Reign) [grapple] — wrestling move in set
- AQ_UR_10 Wall-Run Dropkick (Urban Reign) [dive] — run up wall vault attack
- AQ_UR_11 Double Grapple Two Opponents (Urban Reign) [grapple] — multi-opponent grapple
- AQ_UR_12 Ground Pounce Punches (Urban Reign) [ground] — pounce downed opponent
- AQ_UR_13 SPA Neutral Burst (Urban Reign) [special] — breakout burst, uncounterable except SPA
- AQ_UR_14 SPA Strong (Urban Reign) [special] — charged one-hit special art
- AQ_UR_15 SPA Combo (Urban Reign) [special] — long combo special art
- AQ_UR_16 SPA Status Effect (Urban Reign) [special] — buff: power/invuln/auto-deflect
- AQ_UR_17 Dodge Deflect Counter (Urban Reign) [reversal] — timed dodge + direction = deflect/reverse
- AQ_UR_18 Recounter Chain (Urban Reign) [reversal] — counter and recounter animations per character
- AQ_UR_19 Weapon Throw Deflect (Urban Reign) [weapon] — dodge/deflect thrown weapon
- AQ_AS_01 Chain Grapple x5 (WWE All Stars) [grapple] — Grappler class chains grapples up to five smashes
- AQ_AS_02 Charged Unblockable Strike (WWE All Stars) [strike] — Brawler charged strike leads to grapple/juggle
- AQ_AS_03 Juggle Launch Combo (WWE All Stars) [strike] — launch opponent for juggling combination
- AQ_AS_04 Big Man Ground Stomp Launch (WWE All Stars) [ground] — stomp downed opponent into air follow-up
- AQ_AS_05 Acrobat Rope Springboard (WWE All Stars) [springboard] — Acrobat spring off ropes, pinpoint aerial
- AQ_AS_06 Turnbuckle Backflip Setup (WWE All Stars) [dive] — backflip off opponent chest onto turnbuckle
- AQ_AS_07 Grappler Pin From Grapple (WWE All Stars) [pin] — pin from several grapple positions
- AQ_AS_08 Signature Front Grapple (WWE All Stars) [signature] — quick/strong strike+grapple, energy bar
- AQ_AS_09 Signature Turnbuckle (WWE All Stars) [signature] — context signature off turnbuckle
- AQ_AS_10 Signature Running (WWE All Stars) [signature] — context signature while running
- AQ_AS_11 Signature Grounded (WWE All Stars) [signature] — context signature vs downed opponent
- AQ_AS_12 Finisher Taunt Activation (WWE All Stars) [finisher] — taunt then finisher; hit during taunt cancels
- AQ_AS_13 Reversal Of Reversal (WWE All Stars) [reversal] — almost every move reversible incl signatures/finishers
- AQ_AS_14 Scoop Slam Toss (WWE All Stars) [signature] — Andre signature
- AQ_AS_15 Lifting Head Butt Finisher (WWE All Stars) [finisher] — Andre finisher
- AQ_AS_16 Spike Piledriver (WWE All Stars) [signature] — Bret Hart signature
- AQ_AS_17 450 Splash (WWE All Stars) [dive] — Bret Hart top-turnbuckle signature
- AQ_AS_18 Cobra Clutch Backbreaker (WWE All Stars) [signature] — Big Show signature
- AQ_AS_19 Show Stopper (WWE All Stars) [signature] — Big Show signature
- AQ_AS_20 Falling Powerbomb (WWE All Stars) [signature] — Kane signature
- AQ_WE_01 Any-To-Any Transition (Wrestling Empire) [system] — unique animation system any move into any other at any moment
- AQ_WE_02 Final Destination Hold (Wrestling Empire) [grapple] — hold command before impact to transition into hold
- AQ_WE_03 Final Destination Pin (Wrestling Empire) [pin] — hold command before impact to transition into pin
- AQ_WE_04 Grapple Parry Hold (Wrestling Empire) [reversal] — holding grapple during incoming attack raises parry/counter chance
- AQ_WE_05 Rising Grapple Counter (Wrestling Empire) [reversal] — grapple on ground to rise instantly into a move
- AQ_WE_06 Adrenaline Stronger Version (Wrestling Empire) [special] — full adrenaline: finisher or stronger version of existing move
- AQ_WE_07 Focus Switch Front Back (Wrestling Empire) [grapple] — switch position front to back in grapple
- AQ_WE_08 Corner Lift Override (Wrestling Empire) [corner] — hold toward in corner grapple lifts to top turnbuckle
- AQ_WE_09 Corner Drag Out Override (Wrestling Empire) [corner] — hold away drags opponent out of corner
- AQ_WE_10 Agility Springboard (Wrestling Empire) [springboard] — attack/grapple near ropes, agility-gated
- AQ_WE_11 Attack Aim High Low (Wrestling Empire) [strike] — attack with direction aims high, without aims low
- AQ_WE_12 Skill Size Struggle Reversal (Wrestling Empire) [reversal] — transitions by skill, size difference, struggle direction
- AQ_WE_13 Freestyle Multi-Man Spot (Wrestling Empire) [system] — many wrestlers, freestyle animation anything can happen
- AQ_WE_14 Premature Finisher Attempt (Wrestling Empire) [finisher] — taunt in grapple attempts finisher early, high failure
- AQ_WE_15 Whip Release Grapple (Wrestling Empire) [grapple] — grapple again with direction whips opponent off

— Muse Cape (lane AQ)
