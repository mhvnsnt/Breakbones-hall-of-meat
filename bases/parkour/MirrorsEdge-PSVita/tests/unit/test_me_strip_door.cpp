#include "test.h"
#include "../../tools/me_strip_door.h"

namespace {
using namespace amr;
using me::strip::Cloth;

// A flat ribbon in the plane x = 0: its left edge at y, its upper edge at `top`.
void ribbon(Cloth& c, float y, float width, float height, float top = 300, bool pin_top = true) {
    constexpr int rows = 6;
    const auto first = uint32_t(c.at.size());
    for (int r = 0; r < rows; ++r) for (int side = 0; side < 2; ++side) {
        c.at.push_back({0, y + side * width, top - height * r / (rows - 1)});
        c.pinned.push_back(r == (pin_top ? 0 : rows - 1));
    }
    for (uint32_t r = 0; r + 1 < rows; ++r)
        for (uint32_t k : {0u, 1u, 2u, 1u, 3u, 2u}) c.indices.push_back(first + 2 * r + k);
}
Cloth cloth(std::initializer_list<float> at, float width = 31, float height = 360, bool pin_top = true) {
    Cloth c;
    for (float y : at) ribbon(c, y, width, height, 300, pin_top);
    return c;
}
using Doors = std::vector<std::vector<size_t>>;
}  // namespace

TEST(me_strip_door_joins_the_cloths_of_one_door) {
    // Four strips in one mesh, then two meshes of one strip, and a second door further on.
    const std::vector<Cloth> cloths{cloth({0, 32, 64, 96}), cloth({500, 532, 564, 596}), cloth({130}), cloth({164})};
    CHECK_EQ(me::strip::ribbons(cloths[0]).size(), 4u);
    CHECK(me::strip::doors(cloths) == (Doors{{0, 2, 3}, {1}}));
}

TEST(me_strip_door_leaves_other_cloth_out) {
    CHECK(me::strip::doors({}).empty());
    // One flag, or many that hang apart. Two strips are no door either.
    CHECK(me::strip::doors({cloth({0})}).empty());
    CHECK(me::strip::doors({cloth({0}), cloth({200}), cloth({400}), cloth({600})}).empty());
    CHECK(me::strip::doors({cloth({0, 32})}).empty());
    // A sheet, three sheets side by side, and strips that something holds from below.
    CHECK(me::strip::doors({cloth({0}, 360)}).empty());
    CHECK(me::strip::doors({cloth({0, 120, 240}, 120)}).empty());
    CHECK(me::strip::doors({cloth({0, 32, 64, 96}, 32, 360, false)}).empty());
    // A cloth with one part that is no ribbon.
    auto mixed = cloth({0, 32, 64, 96});
    ribbon(mixed, 130, 300, 360);
    CHECK(me::strip::ribbons(mixed).empty());
    CHECK(me::strip::doors({mixed}).empty());
    // A strip that hangs higher is not beside the others.
    auto high = cloth({0, 32});
    ribbon(high, 64, 32, 360, 900);
    CHECK(me::strip::doors({high}).empty());
}

TEST(me_strip_door_finds_pieces_through_doubled_vertices) {
    // The same strip, with its own three vertices for each triangle.
    const auto shared = cloth({0, 32, 64});
    Cloth split;
    for (const auto i : shared.indices) {
        split.indices.push_back(uint32_t(split.at.size()));
        split.at.push_back(shared.at[i]);
        split.pinned.push_back(shared.pinned[i]);
    }
    CHECK_EQ(me::strip::ribbons(split).size(), 3u);
    CHECK(me::strip::doors({split}) == (Doors{{0}}));
}
