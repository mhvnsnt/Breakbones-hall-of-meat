#pragma once

#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/character_light.h"
#include "vita/alice_file.h"
#include "vita/skin_kernel.h"
#include "vita/skin_workers.h"

namespace amr {
class World;
namespace vita {

// Everybody has the light of a sunny roof, as before. level_light.flag on the console and ME_LEVEL_LIGHT on the host give the
// light of the levels: off until a picture with it has been compared with the PC.
extern bool rooftop_light;
// The light of her arms and of her legs. The PC has a light environment for each, which differ in the bounce only.
struct PlayerShade {
    bool lit = false;
    CharacterShade arms, legs;
    Vec3 at{};        // the pawn, and the time of the game: for the picture of the place below her (picture_below.h)
    double time = 0;
    // The material of the arms holds this colour between .001 and .95, the one of the legs does not.
    void below(const float c[3]) {
        for (int k = 0; k < 3; ++k) arms.second[k] = c[k] < .001f ? .001f : c[k] > .95f ? .95f : c[k], legs.second[k] = c[k];
    }
};
PlayerShade player_shade(World& world, Object* arms);

// Her forearms keep one shape when the hand turns, as before. arm_shapes_off.flag, ME_ARM_SHAPES_OFF.
extern bool arm_shapes_off;
Object* me_weapon_mesh(World& world, const Class* bot_template, bool local);
Object* me_weapon_mesh(World& world, const char* bot_template, bool local);
// The export identifies the file. The mesh path survives a change of level
// even when the new level supplies a different export of the same mesh.
inline constexpr const char* kMeWeaponPaths = "weapon-paths.list";
struct MeWeaponExport {
    std::string package;
    int index = -1;
    std::string path;  // empty in packs made before weapon-paths.list
    bool source(const Object* asset) const;
    bool is(const Object* asset) const;
    std::string file() const { return "weapon-" + package + "-" + std::to_string(index + 1) + ".vsk"; }
};
// Every weapon of a characters directory, sorted by file name, without the lighter levels.
std::vector<MeWeaponExport> me_cooked_weapons(const std::string& dir);
// Prefer the actual provider, then the lowest (package, export) for that mesh.
const MeWeaponExport* me_find_weapon(const std::vector<MeWeaponExport>& files, const Object* asset);
// Which files the cook gave a number of holders, and that number: at most so many guards hold it at the same time.
// Any guard can hold a weapon without a line.
inline constexpr const char* kMeWeaponList = "weapons.list";
std::map<std::string, int> me_weapon_holders(const std::string& dir);
// The bodies that the cook wrote for the men of a chapter: `body` and `head` are paths of meshes in lower case, `head` is
// "-" without one. `men` is how many one zone can make in all, the most of its zones, or 0 when that is not known.
// `shield` is the file of what they hold in the other hand, or "-".
struct MeCookedBody {
    std::string body, head, file, shield;
    int men = 0;
};
inline constexpr const char* kMeBodyList = "bodies.list";
std::vector<MeCookedBody> me_cooked_bodies(const std::string& dir);
void write_me_cooked_bodies(const std::string& dir, const std::vector<MeCookedBody>& bodies);
// The mesh alone, for a weapon whose level is not in memory yet.
bool load_me_weapon_file(const std::string& dir, const std::string& file, AliceMesh& mesh, std::string& error,
                         SkinLayout layout = SkinLayout::Split);
bool load_me_weapon_mesh(World& world, Object* asset, const std::string& dir, const std::string& file,
                         AliceMesh& mesh, std::string& error,
                         SkinLayout layout = SkinLayout::Split);

// A dropped weapon in the picture. Its row stays the same while it is chosen.
struct MeDroppedWeapon {
    Object *actor = nullptr, *component = nullptr;
    bool rests = false;
    float distance_sq = 0;
    uint64_t made = 0, still = 0;  // as in MeRigidBodies::Body
};

// A single attachment in the current camera view. The actor can switch or
// detach its mesh even while the owner's last skinned pose is retained.
struct MeWeaponPose {
    Mat4 placement;
    std::vector<BoneXform> pose;
    std::vector<Mat4> palette;
    std::vector<float> normals;
    SkinPalette bones;  // instead of the two above when the mesh has lines
    float red = 0;  // of the sign that she can take it, me_weapon_red
    // `holder` is the field of the pawn with the actor that has the mesh, `mesh` the field of that actor.
    Object* capture(World& world, Object* body, bool local, const Mat4& basis, bool refresh = true,
                    const char* holder = "Weapon", const char* mesh = "Mesh");
    // A weapon that nobody holds: the component of a TdPickup, where its body is. `moved` says if anything changed
    // since the last capture of the same weapon. One that lies still is not read again.
    Object* capture_dropped(World& world, const MeDroppedWeapon& weapon, bool* moved);
    void prepare(const AliceMesh& mesh);
    Object* component() const { return component_; }
private:
    Object* component_ = nullptr;
    Object* asset_ = nullptr;
    uint64_t made_ = 0, still_ = 0;
};

// Dropped weapons are not drawn, as before. dropped_weapons_off.flag on the console, ME_DROPPED_WEAPONS_OFF on the host.
extern bool dropped_weapons_off;

// The dropped weapons that the camera can see, the nearest first. Each one counts as seen, which is what an empty weapon
// waits for: it goes when nobody has seen it for a tenth of a second (TdPickup.FadeOut.Tick).
std::vector<MeDroppedWeapon> me_dropped_weapons(World& world);

// Capture the completed world tick on the game thread. The render owner
// consumes only the copied pose, never the tree or the actor pointers.
class MeCharacters {
public:
    bool load(World& world, const std::string& dir, std::string& error);
    bool capture(World& world);
    bool first_person_visible() const { return first_person_visible_; }
    size_t skinned_vertices() const { return skinned_vertices_; }
    // How red the weapon of a row of `visible` is.
    float draw_red(size_t row) const { return row && row < visible.size() && visible[row] ? weapons_[row - 1].red : 0.f; }
    // The light of the levels on the partner, on the weapon that the partner holds, and on the dropped one; null for the constant.
    const PlayerShade& player_light() const { return player_shade_; }
    const CharacterShade* draw_shade(size_t row) const { return row == 1 ? (player_shade_.lit ? &player_shade_.arms : nullptr) : row == 3 ? (dropped_lit_ ? &dropped_shade_ : nullptr) : lit_ && row < 3 ? &shade_ : nullptr; }
    bool skin(AliceDrawVertex* arms, AliceDrawVertex* legs, AliceDrawVertex* npc,
              AliceDrawVertex* held = nullptr, AliceDrawVertex* partner_held = nullptr, AliceDrawVertex* dropped = nullptr);
    // Whether the light of the dropped weapon must be read: another one than at the last call, or it came to rest.
    bool take_dropped_light();
    const std::string& weapon_warning() const { return weapon_warning_; }

    AliceMesh upper;
    std::vector<AliceMesh> parts, npcs;
    // GXM rows are the partner and, when cooked, the local weapon, that of
    // the partner and a dropped one. Two components can share geometry but not pose or visibility.
    std::vector<int> instance_meshes;
    std::vector<uint8_t> visible;

private:
    std::array<MeWeaponPose, 3> weapons_;
    std::array<Object*, 3> weapon_mesh_{};
    std::string weapon_warning_;
    bool load_weapons(World& world, const std::string& dir);
    void capture_weapon(World& world, size_t index, Object* body, const Mat4& placement);
    void capture_dropped(World& world);
    // The vertices of the dropped weapon in each slot of the ring. At rest they are made once for each.
    struct DroppedSlot { AliceDrawVertex* dst = nullptr; uint64_t serial = 0; };
    std::array<DroppedSlot, 2> dropped_slots_;
    uint64_t dropped_serial_ = 0, dropped_made_ = 0, lit_made_ = 0;
    size_t dropped_next_ = 0;
    bool dropped_rests_ = false, lit_rests_ = false;
    size_t skinned_vertices_ = 0;
    bool lit_ = false, dropped_lit_ = false;
    CharacterShade shade_, dropped_shade_;
    PlayerShade player_shade_;
    AliceAnim stand_;
    bool first_person_visible_ = false;
    bool npc_component_pose_ = false;
    std::vector<BoneXform> next_pose_;
    std::vector<BoneXform> pose_, npc_pose_, npc_composed_;
    Mat4 placement_, npc_placement_;
    float npc_time_ = 0;
    uint32_t npc_clip_ = 0, stage_clip_ = 0;
    std::vector<Mat4> palette_, npc_palette_;
    std::vector<float> normals_, npc_normals_;
    std::unique_ptr<SkinWorkers> workers_;
    // A distant pose can outlive a ring slot. Stage it once and copy the
    // owned fields into older slots. A near pose writes directly to GXM.
    struct NpcSlot { AliceDrawVertex* dst = nullptr; uint64_t serial = 0, use = 0; };
    std::vector<AliceDrawVertex> npc_stage_;
    bool stage_direct_ = false;
    Mat4 stage_placement_;
    float stage_time_ = 0;
    uint64_t stage_serial_ = 0, use_clock_ = 0;
    NpcSlot npc_slots_[2];
    uint64_t revision_ = ~uint64_t(0);
    Object* celeste_ = nullptr;
    void bind_celeste(World& world);
};

}  // namespace vita
}  // namespace amr
