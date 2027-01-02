#include "core/octree_order.h"
#include "test.h"

using namespace amr;

namespace {
OctreeThing thing(Vec3 at, uint64_t order, bool moves = false, float size = 10) {
    return {{at.x - size, at.y - size, at.z - size}, {at.x + size, at.y + size, at.z + size}, order, moves};
}
// The line runs from -5000 to 5000 along x, 50 beside the middle planes of the octree.
size_t first(const std::vector<OctreeThing>& things, bool crowded, bool back = false) {
    const Vec3 a{-5000, 50, 50}, b{5000, 50, 50};
    return first_in_octree(things, back ? b : a, back ? a : b, {30, 30, 90},
                           [&](const Vec3&, const Vec3&, size_t enough) { return crowded ? enough : things.size(); });
}
}  // namespace

// UWorld::MultiLineCheck stops at the first thing with the flag 0x200. GOG 0x0102cb20, 0x0102e360, 0x00ec1470.
TEST(octree_gives_the_first_thing_and_not_the_nearest) {
    const auto near = thing({-1000, 50, 50}, 7), far = thing({1000, 50, 50}, 9);
    // Few things share the root, and the oldest is at its head.
    CHECK_EQ(first({near, far}, false), 0u);
    CHECK_EQ(first({far, thing({-1000, 50, 50}, 11)}, false), 0u);
    // In a full octree the cells of +x come first, wherever the line starts.
    CHECK_EQ(first({near, far}, true), 1u);
    CHECK_EQ(first({near, far}, true, true), 1u);
    // Two things that no cell of 256 parts: the older one again.
    CHECK_EQ(first({thing({30, 50, 50}, 5), thing({200, 50, 50}, 4)}, true), 1u);
    CHECK_EQ(first({thing({30, 50, 50}, 5), thing({300, 50, 50}, 6)}, true), 1u);
    // A thing that moves lies in one cell. Across the middle it stays in the root, which is looked at before the eighths.
    CHECK_EQ(first({thing({0, 50, 50}, 20, true), far}, true), 0u);
    CHECK_EQ(first({thing({0, 50, 50}, 20, false), far}, true), 1u);
}
