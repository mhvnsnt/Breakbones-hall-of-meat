// The costume selection rule: the EAliceArcheType id from AliceGameInfo and
// the pawn's bInLondon flag (docs/SKELETAL.md, alice_outfit.h).
#include "core/alice_outfit.h"

#include "test.h"

using namespace amr;

TEST(alice_outfit_archetype_ids) {
    CHECK(alice_archetype_is_london(kAliceArchetypeLondon));
    CHECK(!alice_archetype_is_london(kAliceArchetypeWonderland));
    CHECK(!alice_archetype_is_london(kAliceArchetypeTransition));
    CHECK(alice_archetype_is_london(kAliceArchetypeAsylum));
    CHECK(!alice_archetype_is_london(kAliceArchetypeGiantMode));
    CHECK(alice_archetype_is_london(kChapter1CheckpointArchetype));
}

TEST(alice_outfit_select_rule) {
    // The checkpoint record stores AType_London: the Chapter1_L1 start is the
    // striped London dress even though SpawnDefaultPawnFor used Wonderland.
    CHECK(alice_select_outfit(false, kChapter1CheckpointArchetype) == AliceOutfit::London);
    CHECK(alice_select_outfit(false, kAliceArchetypeWonderland) == AliceOutfit::Wonderland);
    // bInLondon wins over an id that is not London, as SwitchToArchetype
    // leaves the flag true only for the London archetypes but the AnimTree
    // reads the flag alone.
    CHECK(alice_select_outfit(true, kAliceArchetypeWonderland) == AliceOutfit::London);
    CHECK(alice_select_outfit(false, -1) == AliceOutfit::Wonderland);
    CHECK(alice_select_outfit(false, 99) == AliceOutfit::Wonderland);
}

TEST(alice_outfit_names) {
    CHECK(std::string(alice_outfit_name(AliceOutfit::London)) == "London");
    CHECK(std::string(alice_outfit_name(AliceOutfit::Wonderland)) == "Wonderland");
}
