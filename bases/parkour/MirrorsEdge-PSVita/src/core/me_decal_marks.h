#pragma once

#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "object_set.h"
#include "vm.h"  // Vec3, Rot3

namespace amr {

class World;
struct PcMatrix;
struct Object;

// No marks of bullets, as before: ME_NO_BULLET_MARKS=1, no_bullet_marks.flag. The scripts then keep their decals without an end.
inline bool no_bullet_marks = std::getenv("ME_NO_BULLET_MARKS") != nullptr;
// How many marks at once: ME_BULLET_MARKS=30, or bullet_marks.txt with the number. Below 0 the number of the game,
// ADecalManager::MaxActiveDecals, 100 in its ini. A new mark takes the place of the oldest.
inline int bullet_mark_limit = std::getenv("ME_BULLET_MARKS") ? std::atoi(std::getenv("ME_BULLET_MARKS")) : -1;

// Where a decal lies: UDecalComponent, GOG 0x00fc4ef0. The normal points out of the wall.
struct DecalFrame {
    Vec3 location, normal, tangent, binormal;
    float width = 0, height = 0, near_plane = 0, far_plane = 0;
};
DecalFrame me_decal_frame(const Vec3& location, const Rot3& orientation, float degrees, float width, float height,
                          float near_plane, float far_plane, bool mirrored = false);
// 0x00db33f0: some corner of the face lies on the inner side of each of the six planes.
bool me_decal_meets(const DecalFrame& frame, const Vec3 corner[3]);
// 0x00db73c0, 0x01041070: the face looks towards the decal. `normal` points out of the surface.
bool me_decal_faces(const DecalFrame& frame, const Vec3& normal, float backface_angle, bool both_sides);

struct DecalCorner {
    Vec3 at;
    float u, v;
};
// The PC draws the whole face and its picture ends at the four sides. Here the face ends there: three corners a triangle.
void me_decal_cut(const DecalFrame& frame, const Vec3 corner[3], std::vector<DecalCorner>& out);

// A decal that a script put on a wall.
struct DecalMark {
    Object* component = nullptr;
    Object* receiver = nullptr;  // null for the BSP of a level
    int32_t picture = -1;        // in DecalMarks::pictures
    uint32_t order = 0;          // UDecalComponent::SortOrder: a later mark lies over an earlier one
    int moving_slot = -1;
    // Dense storage swaps on erase. Keep the original draw order even for overlapping marks and overflow.
    int newer = -1, older = -1;
    bool shown = true;
    std::vector<DecalCorner> corners;
};

class DecalMarks {
public:
    explicit DecalMarks(World& world) : world_(world) {}
    // The picture of each material, by path. A mark of another material gets no picture and is not drawn.
    std::unordered_map<std::string, int32_t> pictures;

    void attached(Object* component);
    void detached(const Object* component);
    void remove(const ObjectSet& removed);
    // ADecalManager::TickSpecial 0x00fc3940.
    void tick(Object* manager, float dt);

    const std::vector<DecalMark>& marks() const { return marks_; }
    const DecalMark* newest() const { return newest_ < 0 ? nullptr : &marks_[newest_]; }
    const DecalMark* older(const DecalMark& mark) const { return mark.older < 0 ? nullptr : &marks_[mark.older]; }
    // Changes when a mark comes, goes, moves or hides.
    uint32_t revision() const { return revision_; }
    size_t without_picture() const { return without_picture_; }

private:
    friend struct DecalMarksTest;
    struct Entry { const Object* key = nullptr; int index = -1; };
    std::vector<Entry> by_component_;
    size_t slot(const Object* key) const;
    void insert(DecalMark mark);
    void erase(int index);
    int newest_ = -1;

    struct Placement {
        Vec3 location, scale3, pivot, translation, relative_scale3;
        Rot3 rotation, relative_turn;
        float scale, relative_scale;
        uint32_t absolute;
        PcMatrix matrix() const;
    };
    struct MovingMark {
        int index;
        std::array<float, 16> inv_birth;
        bool invertible;
        std::array<float, 16> place;
        std::vector<DecalCorner> born;
    };
    struct ReceiverWatch {
        int count = 0, moving = 0;
        bool shown = true, dirty = false, live = false, changed = false;
        Placement last{};
        std::array<float, 16> place{};
    };
    std::unordered_map<Object*, ReceiverWatch> receivers_;
    std::vector<MovingMark> moving_;
    uint64_t cached_gen_ = 0;
    const Property* active_ = nullptr;
    int decal_off_ = 0, life_off_ = 0, stride_ = 0;
    bool lies(const Object* component) const;
    void follow();
    World& world_;
    std::vector<DecalMark> marks_;
    uint32_t revision_ = 0, order_ = 0;
    const Object* limited_ = nullptr;  // the manager that has bullet_mark_limit
    size_t without_picture_ = 0;
};

}  // namespace amr
