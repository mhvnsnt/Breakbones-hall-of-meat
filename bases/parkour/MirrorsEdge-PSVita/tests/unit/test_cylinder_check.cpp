#include "core/cylinder_check.h"
#include "test.h"

#include <cstring>

using namespace amr;

namespace {
// One cylinder around (100, -50, 30), and what the PC program answers (UCylinderComponent::LineCheck 0x00d33630 and
// PointCheck 0x00d33260, run by tools/pc_function_bench/sweep with the inverse root of the processor of the recordings).
struct Row {
    const char* what;
    float radius, half_height;
    Vec3 extent, start, end;
    bool hit;
    CylinderAnswer answer;
};
constexpr Vec3 kMiddle{100, -50, 30};
const Row kLines[] = {
    {"from the side", 30, 90, {30, 30, 90}, {20, -50, 30}, {120, -50, 30}, true,
     {0x1.978d4ep-3f, {0x1.3f3332p+5f, -50, 30}, {-1, 0, 0}}},
    {"past a corner of the square, clear of the circle", 30, 90, {30, 30, 90}, {150, 0, 30}, {150, -2, 30}, false, {}},
    {"across, off the middle", 30, 90, {30, 30, 90}, {20.5f, -20.25f, 40}, {180, -61.5f, 37}, true,
     {0x1.35b918p-3f, {0x1.64f8d2p+5f, -0x1.a7d026p+4f, 0x1.3c5ed4p+5f}, {-0x1.d733c2p-1f, 0x1.908fe4p-2f, 0}}},
    {"onto the top", 40, 80, {30, 30, 90}, {110, -40, 260}, {110, -40, 150}, true,
     {0x1.16c2cp-1f, {110, -40, 0x1.903852p+7f}, {0, 0, 1}}},
    {"from below", 40, 80, {30, 30, 90}, {110, -40, -260}, {112, -41, -100}, true,
     {0x1.7f7ceep-1f, {0x1.bdfdf4p+6f, -0x1.45fdf4p+5f, -0x1.1851ecp+7f}, {0, 0, -1}}},
    {"inside, further in, below the middle", 30, 90, {30, 30, 90}, {130, -30, 10}, {120, -35, 10}, true,
     {0, {130, -30, 10}, {0x1.aa028p-1f, 0x1.1c01acp-1f, -0.f}}},
    {"inside, on the way out", 30, 90, {30, 30, 90}, {130, -30, 10}, {140, -25, 10}, false, {}},
    {"a line", 22, 44, {0, 0, 0}, {60, -45, 41}, {140, -52, 20}, true,
     {0x1.d186ap-3f, {0x1.38bd08p+6f, -0x1.74baaep+5f, 0x1.21cff4p+5f}, {-0x1.f9d78ap-1f, 0x1.3cae5cp-3f, 0}}},
    {"a line in the plane of the top", 22, 44, {0, 0, 0}, {60, -45, 74}, {140, -52, 74}, true,
     {0x1.d186ap-3f, {0x1.38bd08p+6f, -0x1.74baaep+5f, 74}, {-0x1.f9d78ap-1f, 0x1.3cae5cp-3f, 0}}},
};
const Row kPlaces[] = {
    {"beside the middle", 30, 90, {30, 30, 90}, {130, -30, 10}, {}, true,
     {1, {0x1.2c276ap+6f, -0x1.0a9064p+6f, 40}, {0x1.7488e4p-1f, 0x1.f0b684p-2f, -0x1.f0b684p-2f}}},
    {"above", 30, 90, {30, 30, 90}, {105, -52, 190}, {}, true,
     {1, {105, -52, -60}, {0x1.ffb5d2p-6f, -0x1.995e42p-7f, 0x1.ffb5d2p-1f}}},
    {"in a corner of the square, clear of the circle", 30, 90, {30, 30, 90}, {150, 0, 30}, {}, false, {}},
    {"level with the top: they only touch", 30, 90, {30, 30, 90}, {100, -50, 210}, {}, false, {}},
};

void check(const Row& row, bool hit, const CylinderAnswer& got) {
    const bool same = hit == row.hit && (!hit || !std::memcmp(&got, &row.answer, sizeof got));
    if (!same) std::printf("  another answer: %s\n", row.what);
    CHECK(same);
}
}  // namespace

TEST(cylinder_answers_like_the_pc) {
    for (const auto& row : kLines) {
        CylinderAnswer got;
        const bool hit = cylinder_line_check({kMiddle, row.radius, row.half_height}, row.start, row.end, row.extent, &got);
        check(row, hit, got);
    }
    for (const auto& row : kPlaces) {
        CylinderAnswer got;
        const bool hit = cylinder_point_check({kMiddle, row.radius, row.half_height}, row.start, row.extent, &got);
        check(row, hit, got);
    }
}
