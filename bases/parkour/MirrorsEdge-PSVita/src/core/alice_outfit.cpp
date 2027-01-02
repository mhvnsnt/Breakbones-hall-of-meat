#include "core/alice_outfit.h"

#include "core/objects.h"
#include "core/world.h"

namespace amr {

bool alice_archetype_is_london(int archetype_id) {
    return archetype_id == kAliceArchetypeLondon || archetype_id == kAliceArchetypeAsylum;
}

AliceOutfit alice_select_outfit(bool b_in_london, int archetype_id) {
    if (b_in_london || alice_archetype_is_london(archetype_id)) return AliceOutfit::London;
    return AliceOutfit::Wonderland;
}

AliceOutfit alice_outfit_for_world(World& world, Object* pawn, Object* game) {
    const bool in_london = pawn && world.get_bool(pawn, "bInLondon");
    const int archetype = game ? int(world.get_byte(game, "AliceArcheTypeID")) : -1;
    return alice_select_outfit(in_london, archetype);
}

const char* alice_outfit_name(AliceOutfit outfit) {
    return outfit == AliceOutfit::London ? "London" : "Wonderland";
}

}  // namespace amr
