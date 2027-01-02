# Chapter 2 London Docks

The scope is the story map `Chapter2_L1_P` (`C2_L_Docks`) through the
cooked request for chapter 15 (`Chapter2_W1_P`, `C2_L_Tundra`). The
world owner can follow chapter travel after tearing down the old world.
A chapter arrival admits matching ChapterPointLoaded events in the
persistent sequence and its direct children. Ordinary LevelLoaded
dispatch does not admit those events.

The test fixtures load the owner's cooked game packages. The graph
fixture checks connector order, properties, config entries and brush
coverage. The contracts fixture drives chapter admission, the live
London archetype switch and each blocking-wait physics restoration.
The route fixture drives actual trigger overlaps from checked placements,
allows the three Matinees to complete naturally, and checks checkpoints,
stream unload and travel. It is not a continuous input tape. The
handoff fixture starts in the W2 capstone and follows its cooked
LoadChapter(13) into the Docks opening.

For a direct host probe:

```sh
amr_world /path/to/packages --coalesced /path/to/Coalesced_INT.bin \
  --level Chapter2_L1_P --start playerstart --chapter-arrival 13 \
  --ticks 1250 --kismet-trace
```

Set `AMR_CH2_DOCKS_VECTORS` at CMake configure time to enable the
private-data CTests. Set `AMR_CH2_PACKAGES`, `AMR_CH2_COALESCED` and
`AMR_CH2_NATIVE_RETENTION` for the Chapter 2 fixtures. The W2 handoff
also uses the W2 fixture's package, coalesced and retention settings.
For released-mode handoff, install the Docks NRM1 image next to the
destination packages under `native-retention/Chapter2_L1_P.nrm`.
The native retention cooker accepts `Chapter2_L1_P` as an explicit
target. Generate sidecars against the same source packages, config
and core revision used to run the test.

The registered dock streams are `Dock_01` and `Dock_01_S`. There is
no `Dock_01_NPC` package or registration in this retail map. The exit
touch tests the offset convex brush, not the actor origin. The
`Cin212Ended` and `Cin212Done` names remain independent.

This is host gameplay and Kismet qualification. The existing Matinee
presentation limits still apply to director cuts, weighted skeletal
blending and other unimplemented tracks.
