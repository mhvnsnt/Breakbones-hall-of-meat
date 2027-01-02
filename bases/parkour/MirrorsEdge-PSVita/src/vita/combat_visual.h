#pragma once

#include "vita/npc_cull.h"
#include "vita/npc_file.h"
#include <array>
#include <unordered_map>

namespace amr {
class World;
namespace vita {

constexpr size_t kCombatPawnSlots = 16;
constexpr size_t kCombatWeaponSlot = kCombatPawnSlots;
constexpr size_t kCombatSlotCount = kCombatPawnSlots + 1;

struct CombatDraw {
    // Non-owning witnesses for the game thread/host probe only. Skin workers
    // consume the copied matrix and pose, never an Object or an AnimTree.
    const Object* actor = nullptr;
    const Object* asset = nullptr;
    int mesh = -1;
    Name socket{};
    Mat4 world{};
    std::vector<BoneXform> pose;
};

struct CombatFrame {
    std::array<CombatDraw, kCombatSlotCount> slots;
    size_t bound_pawns = 0; // visible state, before frustum and capacity
    size_t culled_pawns = 0;
};

class CombatVisuals {
public:
    void add(const NpcEntry& entry, int mesh, const AliceMesh& geometry);
    bool empty() const { return paths_.empty(); }
    size_t slot_capacity(size_t slot) const {
        return slot == kCombatWeaponSlot ? max_weapon_ : max_pawn_;
    }
    // Snapshot after simulation. Compact surviving/present pawns into the
    // fixed rows anew each frame: no actor pointers to invalidate on unload.
    void capture(World& world, Object* alice, const Frustum* frustum, CombatFrame& out,
                 bool show_held_weapon = true) const;

private:
    struct PathName { Name plain, split; };
    struct Template {
        std::vector<PathName> path; // leaf first
        NpcEntry::Kind kind;
        int mesh;
        NpcSphere bounds;
        Mat4 mesh_basis;
        size_t bone_count;
    };
    const Template* find(const Object* asset, NpcEntry::Kind kind) const;
    std::unordered_multimap<uint32_t, Template> paths_;
    size_t max_pawn_ = 0;
    size_t max_weapon_ = 0;
};

// Same mesh world matrix as the existing Alice body draw.
Mat4 combat_alice_body_matrix(World& world, Object* alice);
Object* combat_mesh_component(World& world, Object* actor);

} // namespace vita
} // namespace amr
