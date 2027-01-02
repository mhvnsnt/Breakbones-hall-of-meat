#include "core/me_nav_octree.h"
#include "test.h"

#include <string>

using namespace amr;

namespace {
NavOctree::Entry point(int name, Vec3 at, float half = 1.f) {
    return {{{at.x - half, at.y - half, at.z - half}, {at.x + half, at.y + half, at.z + half}},
            reinterpret_cast<Object*>(uintptr_t(name) * 16), nullptr};
}

std::string order(const NavOctree& tree, Vec3 lo, Vec3 hi) {
    std::string out;
    tree.visit({lo, hi}, [&](const NavOctree::Entry& e) {
        out += (out.empty() ? "" : " ") + std::to_string(reinterpret_cast<uintptr_t>(e.node) / 16);
    });
    return out;
}
constexpr Vec3 all_lo{-9000.f, -9000.f, -9000.f}, all_hi{9000.f, 9000.f, 9000.f};
}  // namespace

// PC 00EC3340: an undivided cell answers in the order of entry.
TEST(me_nav_octree_keeps_the_order_of_entry_until_ten) {
    NavOctree tree;
    for (int i = 1; i <= 10; ++i) tree.insert(point(i, {i % 2 ? 100.f : -100.f, 100.f, 100.f}));
    CHECK(order(tree, all_lo, all_hi) == "1 2 3 4 5 6 7 8 9 10");
    CHECK(order(tree, {99.f, 99.f, 99.f}, {99.f, 99.f, 99.f}) == "1 3 5 7 9");
}

// PC 00EC40A0: the eleventh divides the cell. What crosses a middle plane
// stays above and comes first, then the eight parts from the last to the first.
TEST(me_nav_octree_divides_at_the_eleventh) {
    NavOctree tree;
    const float s[] = {-1.f, 1.f};
    int name = 1;
    for (float x : s) for (float y : s) for (float z : s) tree.insert(point(name++, {x * 5000.f, y * 5000.f, z * 5000.f}));
    tree.insert(point(9, {0.f, 5000.f, 5000.f}));
    tree.insert(point(10, {5000.f, 5000.f, 0.5f}));
    CHECK(order(tree, all_lo, all_hi) == "1 2 3 4 5 6 7 8 9 10");
    tree.insert(point(11, {5000.f, 5000.f, 6000.f}));
    CHECK(order(tree, all_lo, all_hi) == "9 10 8 11 7 6 5 4 3 2 1");
    // A box that ends on the plane belongs to the low side, one that begins
    // there still crosses it.
    tree.insert(point(12, {-1.f, 5000.f, 5000.f}));
    tree.insert(point(13, {1.f, 5000.f, 5000.f}));
    CHECK(order(tree, all_lo, all_hi) == "9 10 13 8 11 7 6 5 4 12 3 2 1");
}

// PC 00EC1F10: what leaves does not change the order of the rest.
TEST(me_nav_octree_forgets_a_level) {
    NavOctree tree;
    for (int i = 1; i <= 12; ++i) {
        const auto e = point(i, {100.f * i, 100.f, 100.f});
        tree.insert(e);
        tree.note(e.node);
    }
    auto path = point(3, {500.f, 100.f, 100.f}, 200.f);
    path.path = path.node;
    tree.insert(path);
    CHECK_EQ(tree.size(), size_t(13));
    tree.remove({point(3, {}).node, point(4, {}).node});
    CHECK_EQ(tree.size(), size_t(10));
    CHECK(!tree.holds(point(3, {}).node) && tree.holds(point(5, {}).node));
    CHECK(order(tree, all_lo, all_hi).find("3 ") == std::string::npos);
}
