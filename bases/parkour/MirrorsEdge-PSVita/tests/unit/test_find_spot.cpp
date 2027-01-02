#include "core/find_spot.h"
#include "core/movement.h"
#include "test.h"

#include <algorithm>
#include <vector>

using namespace amr;

namespace {
struct Block { Vec3 lo, hi; };

// Blocks without rounding tricks, so that the places can be worked out by hand.
class Room : public CollisionWorld {
    CollisionStats stats_;

public:
    std::vector<Block> blocks;
    bool complex_lines = false, all_lines_past_end = true;
    mutable bool complex_places = true;

    explicit Room(std::vector<Block> b) : blocks(std::move(b)) {}
    const CollisionStats& stats() const override { return stats_; }
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override { return false; }
    bool point_check(const Vec3& at, const Vec3& e, SweepHit*, bool complex, const CollisionActorFilter*) const override {
        complex_places &= complex;
        for (const auto& b : blocks)
            if (at.x + e.x > b.lo.x && at.x - e.x < b.hi.x && at.y + e.y > b.lo.y && at.y - e.y < b.hi.y && at.z + e.z > b.lo.z && at.z - e.z < b.hi.z)
                return true;
        return false;
    }
    bool line_trace(const Vec3& from, const Vec3& to, const Vec3& e, SweepHit* hit, const Object*, float, bool, SweepContact,
                    const LineTraceQuery* query) override {
        complex_lines |= query->complex;
        all_lines_past_end &= query->past_end;
        const float start[] = {from.x, from.y, from.z}, way[] = {to.x - from.x, to.y - from.y, to.z - from.z}, size[] = {e.x, e.y, e.z};
        float best = 2.f;
        for (const auto& b : blocks) {
            const float lo[] = {b.lo.x, b.lo.y, b.lo.z}, hi[] = {b.hi.x, b.hi.y, b.hi.z};
            float in = 0.f, out = 1.f;
            int axis = 0;
            bool meets = true;
            for (int a = 0; a < 3 && meets; ++a) {
                const float low = lo[a] - size[a], high = hi[a] + size[a];
                if (way[a] == 0.f) { meets = start[a] > low && start[a] < high; continue; }
                float t = (low - start[a]) / way[a], u = (high - start[a]) / way[a];
                if (t > u) std::swap(t, u);
                if (t > in) in = t, axis = a;
                out = std::min(out, u);
            }
            if (!meets || !(in < out) || in >= best) continue;
            best = in;
            hit->time = in;
            hit->location = {from.x + way[0] * in, from.y + way[1] * in, from.z + way[2] * in};
            const float side = way[axis] < 0 ? 1.f : -1.f;
            hit->normal = {axis == 0 ? side : 0.f, axis == 1 ? side : 0.f, axis == 2 ? side : 0.f};
        }
        return best < 2.f;
    }
};
constexpr Vec3 kBody{30, 30, 90};
constexpr float kFar = 1000;
const Block kWall{{20, -kFar, -kFar}, {kFar, kFar, kFar}}, kOtherWall{{-kFar, 20, -kFar}, {kFar, kFar, kFar}};
}  // namespace

// UWorld::FindSpot, GOG 0x00c14ea0 and 0x00c14a90.
TEST(find_spot_moves_a_body_as_the_pc) {
    const struct { const char* what; std::vector<Block> blocks; Vec3 from; bool found; Vec3 to; } rows[] = {
        {"free already", {{{-kFar, -kFar, -200}, {kFar, kFar, -91}}}, {0, 0, 0}, true, {0, 0, 0}},
        {"feet in the floor: up to a slice and a unit above it", {{{-kFar, -kFar, -100}, {kFar, kFar, 0}}}, {5, 6, 50}, true, {5, 6, 92}},
        {"head in the ceiling: down by its height, then up until it touches", {{{-kFar, -kFar, 100}, {kFar, kFar, 200}}}, {5, 6, 50}, true, {5, 6, 10}},
        {"the same with a floor far below", {{{-kFar, -kFar, 100}, {kFar, kFar, 200}}, {{-kFar, -kFar, -200}, {kFar, kFar, -100}}}, {5, 6, 50}, true, {5, 6, 10}},
        // Two free quarters lead 36.3 away, and the way back ends at the wall.
        {"in a wall", {kWall}, {0, 0, 0}, true, {-10, 0, 0}},
        {"in a corner: one free quarter counts twice", {kWall, kOtherWall}, {0, 0, 0}, true, {-10, -10, 0}},
        {"nothing free", {{{-kFar, -kFar, -kFar}, {kFar, kFar, kFar}}}, {0, 0, 0}, false, {0, 0, 0}},
        {"the middle itself is in the wall: the place it looked at stays", {{{-1, -kFar, -kFar}, {kFar, kFar, kFar}}}, {0, 0, 0}, false, {-36.3f, 0, 0}},
    };
    for (const auto& row : rows) {
        Room room(row.blocks);
        Vec3 at = row.from;
        const bool found = find_spot(room, kBody, false, nullptr, false, &at);
        if (found != row.found || std::fabs(at.x - row.to.x) + std::fabs(at.y - row.to.y) + std::fabs(at.z - row.to.z) > 1e-3f)
            std::printf("  %s: %d at %g %g %g\n", row.what, found, at.x, at.y, at.z);
        CHECK_EQ(found, row.found);
        CHECK_NEAR(at.x, row.to.x, 1e-3f);
        CHECK_NEAR(at.y, row.to.y, 1e-3f);
        CHECK_NEAR(at.z, row.to.z, 1e-3f);
    }
    // A point does not look around.
    Room room({kWall});
    Vec3 at{30, 0, 0};
    CHECK(!find_spot(room, {0, 0, 0}, false, nullptr, true, &at));
    CHECK_EQ(at.x, 30.f);
}

TEST(find_spot_asks_for_triangles_in_its_places_only) {
    Room room({kWall});
    Vec3 at{0, 0, 0};
    CHECK(find_spot(room, kBody, true, nullptr, true, &at));
    CHECK(room.complex_places);
    CHECK(!room.complex_lines);
    CHECK(room.all_lines_past_end);
}
