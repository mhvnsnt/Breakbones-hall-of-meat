// The native tick and move overrides of the PC executable (GOG 41238) that are missing here. The
// list comes from its virtual tables: every actor class that overrides AActor::Tick, TickSpecial,
// performPhysics or APawn::moveToward, less what this runtime implements. Remove a row with the
// commit that implements it.
#include "me_native_gaps.h"
#include "me_world.h"

#include "world.h"

#include <cstdio>
#include <iterator>
#include <string>

namespace amr {
namespace {
struct Gap {
    const char* cls;
    const char* function;
    unsigned address;
    const char* effect;
};

constexpr Gap kTicks[] = {
    {"TdAIManager", "Tick", 0x01248110, "grenades and the slower turns near a melee"},
    {"TdBotPawn", "TickSpecial", 0x01233B30, "the leg yaw and the root of a turn animation"},
    {"TdHUD", "TickSpecial", 0x012679D0, "the full-screen effects other than the fade and the death"},
    {"TdGhostManager", "Tick", 0x011BC890, "the recording of a time trial ghost"},
    {"PortalTeleporter", "TickSpecial", 0x00F9A9D0, "sight through the portal"},
    {"RB_Thruster", "Tick", 0x00EA0DF0, "the thrust on a rigid body"},
    {"RB_RadialForceActor", "TickSpecial", 0x00EA7360, "the force on cloth and on a dead figure"},
    {"RB_CylindricalForceActor", "TickSpecial", 0x00EA8250, "the force on cloth and on a dead figure"},
};
constexpr Gap kMoves[] = {
    {"Vehicle", "moveToward", 0x01025A40, "the steering of a vehicle"},
};

std::string name_of(const Class* cls) { return names().str(cls->name); }

void note(World& w, const Gap& gap, const std::string& seen) {
    char address[16];
    std::snprintf(address, sizeof address, "%08X", gap.address);
    w.note_native_gap(std::string(gap.cls) + "." + gap.function, "PC " + std::string(address) + ", " + gap.effect, seen);
}
}  // namespace

void me_note_tick_gaps(World& w, const Class* cls) {
    const auto seen = name_of(cls);
    for (auto* base = cls; base; base = base->super_class()) {
        const auto name = name_of(base);
        for (const auto& gap : kTicks)
            if (name == gap.cls) note(w, gap, seen);
    }
    // A vehicle starts as a rigid body and its script can choose another mode before the first tick.
    if (cls->cdo && !cls->cdo->is_a(w.pawn_class())) me_note_physics_gap(w, cls->cdo, w.get_byte(cls->cdo, "Physics"));
}

void me_note_move_gap(World& w, const Class* cls) {
    const auto seen = name_of(cls);
    for (auto* base = cls; base; base = base->super_class()) {
        const auto name = name_of(base);
        for (const auto& gap : kMoves)
            if (name == gap.cls) return note(w, gap, seen);
    }
    w.note_native_gap(seen + ".moveToward", "PC address unknown, moved in a straight line", seen);
}

void me_note_physics_gap(World& w, const Object* actor, int physics) {
    // A pawn has its own integrators, and Matinee drives PHYS_Interpolating.
    static constexpr struct { int mode; const char* name; unsigned address; } modes[] = {
        {2, "PHYS_Falling", 0x00EFE430}, {5, "PHYS_Rotating", 0x00EFABB0}, {6, "PHYS_Projectile", 0x00F01C50},
        {8, "PHYS_Spider", 0x00EFABB0}, {10, "PHYS_RigidBody", 0x00EA3E60}, {11, "PHYS_SoftBody", 0x00EFABB0},
    };
    if (physics == 10 && w.vm().me_state && w.vm().me_state->rigid_bodies.moves(w, actor)) return;
    if (!actor || (actor->is_a(w.pawn_class()) &&
                   !(physics == 10 && actor->is_a(w.linker().find_class("Engine.Vehicle"))))) return;
    for (const auto& mode : modes)
        if (mode.mode == physics) note(w, {name_of(actor->cls).c_str(), mode.name, mode.address, "its movement"},
                                       name_of(actor->cls));
}
}  // namespace amr
