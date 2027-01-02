# Savi direction: open world, missions, retail menus — Muse Fringe

Owner Jan 1 22:22 CST. Pack: openWorld.mjs (gate PASS 32) + doc
BREAKBONES-OPEN-WORLD-JAN1.md. Build in this order, publish update,
proof film, zero deletions, keep #13/shop/story/boards working.

1. Bannon City districts: 9 areas in DISTRICTS with own surfaces/
   look/services from existing venue/course/city pieces. Free roam
   spawn Trauma Row. District name small corner card on entry.
2. Mission markers: 21 MISSION_MARKERS in world, beam + icon +
   prompt, minimap blip (markerBlip), go-to-marker start, abandon
   back to free roam, RPG reward on complete. Story chapters unlock
   districts per unlockChapter.
3. Side activities 27 repeatable spot/bail/photo per district.
4. World map menu + fast travel visited-only (fastTravel rules).
5. Menus rebuilt to MENU_LAYOUTS, validateMenuLayout must pass:
   preview big (rider/outfit set/deck/vehicle/map), rail panel,
   backdrop see-through, stat bars, short labels. Kill opaque
   full-screen panels and text-dump lists in studio/team/rise.
   Shop avatar preview dress() behavior keep.
6. Travel route line on minimap from routeDistricts path.
Proof film: boot, free roam, blip to marker, mission start, travel
to another district, spot activity, map fast travel, customization
preview menu, shop/garage preview. No burned labels.
