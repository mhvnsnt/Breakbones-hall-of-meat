#pragma once

#include "core/level_collision.h"
#include "core/linker.h"
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

namespace amrtest {

// Ray cases accepted in the ALC3 design review. Coordinates, times and normals
// are IEEE-754 binary32 bits; actor and component IDs use the audit load order.
struct Alc3RayFixture {
    unsigned fuzz_index;
    bool cull_backfaces;
    uint32_t start[3], end[3];
    uint32_t time, location[3], normal[3];
    unsigned source;
    int triangle;
    unsigned actor, component;
};

inline constexpr Alc3RayFixture alc3_w1_rays[] = {
    {48760, false, {0xc80b9b9f, 0xc792fef6, 0xc80271ea}, {0xc80b8707, 0xc7930d0c, 0xc802a104},
     0x3efd3d6f, {0xc80b916f, 0xc79305ee, 0xc8028936}, {0x00000000, 0x00000000, 0xbf800000}, 3, 244547, 88643, 88660},
    {100792, false, {0xc80b8e4d, 0xc795e632, 0xc8027e5a}, {0xc80b8aa3, 0xc795fa5d, 0xc8029dda},
     0x3eb08207, {0xc80b8d0a, 0xc795ed26, 0xc8028936}, {0x00000000, 0x00000000, 0xbf800000}, 3, 244545, 88643, 88660},
    {296700, false, {0xc80b41de, 0xc7938b35, 0xc80285c7}, {0xc80b3b58, 0xc793aab3, 0xc802be2f},
     0x3d795584, {0xc80b4178, 0xc7938d20, 0xc8028936}, {0x00000000, 0x00000000, 0xbf800000}, 3, 244547, 88643, 88660},
    {311456, false, {0xc80edc3e, 0xc78baa49, 0xc80288da}, {0xc80ed94d, 0xc78ba559, 0xc80299bf},
     0x3b0036db, {0xc80edc3d, 0xc78baa47, 0xc80288e2}, {0xbf1b02c5, 0xbf4bbbfa, 0xb58b1feb}, 4, 551252, 88644, 88763},
    {359624, false, {0xc80db988, 0xc7a432ab, 0xc800f6b8}, {0xc80dbc4f, 0xc7a4207f, 0xc8010368},
     0x3e658467, {0xc80dba27, 0xc7a42e98, 0xc800f990}, {0x00000000, 0x00000000, 0xbf800000}, 4, 1321423, 93494, 93516},
    {363408, false, {0xc80b7933, 0xc79637da, 0xc8028148}, {0xc80b6a50, 0xc7961e78, 0xc802a6ca},
     0x3e587cfb, {0xc80b760d, 0xc796327c, 0xc8028936}, {0x00000000, 0x00000000, 0xbf800000}, 3, 244545, 88643, 88660},
    {417756, false, {0xc80992e2, 0xc79a9c1a, 0xc801ff2a}, {0xc80996f2, 0xc79aa550, 0xc8021cfb},
     0x3e41fcb5, {0xc80993a7, 0xc79a9dd9, 0xc80204d0}, {0x00000000, 0x00000000, 0xbf800000}, 3, 244499, 88643, 88656},
    {471984, false, {0xc80b3484, 0xc7948051, 0xc80287f4}, {0xc80b266a, 0xc7949e22, 0xc802a4b7},
     0x3d332080, {0xc80b33e6, 0xc794819f, 0xc8028936}, {0x00000000, 0x00000000, 0xbf800000}, 3, 244547, 88643, 88660},
    {558244, false, {0xc809a251, 0xc79a6481, 0xc8020454}, {0xc809ae80, 0xc79a51f8, 0xc80226c0},
     0x3c668d10, {0xc809a27d, 0xc79a643e, 0xc80204d0}, {0x00000000, 0x00000000, 0xbf800000}, 3, 244499, 88643, 88656},
    {726592, false, {0xc80abc96, 0xc78c1d1c, 0xc8039315}, {0xc80ac6b1, 0xc78c2f37, 0xc803bdfa},
     0x3d4b4a0f, {0xc80abd16, 0xc78c1e02, 0xc8039536}, {0x00000000, 0x00000000, 0xbf800000}, 4, 244535, 88643, 88654},
    {844372, false, {0xc8099554, 0xc79ab3ec, 0xc801d14c}, {0xc809923a, 0xc79ac4b6, 0xc8021420},
     0x3f455790, {0xc80992f0, 0xc79ac0dd, 0xc80204d0}, {0x00000000, 0x00000000, 0xbf800000}, 3, 244499, 88643, 88656},
    {950184, false, {0xc80d9519, 0xc7a43c97, 0xc800f6f6}, {0xc80d96ab, 0xc7a43fb7, 0xc8010c04},
     0x3dfd0e25, {0xc80d954b, 0xc7a43cfa, 0xc800f990}, {0x00000000, 0x00000000, 0xbf800000}, 4, 1321423, 93494, 93516},
    {960868, false, {0xc808fda7, 0xc7998eaa, 0xc80203b8}, {0xc8090313, 0xc79996b2, 0xc8022ff7},
     0x3cca80f4, {0xc808fdc9, 0xc7998edd, 0xc80204d0}, {0x00000000, 0x00000000, 0xbf800000}, 3, 244499, 88643, 88656},
};

inline constexpr Alc3RayFixture alc3_london_rays[] = {
    {31128, false, {0x47085699, 0x450fa45b, 0x47e49b20}, {0x47084719, 0x4511979e, 0x47e435f4},
     0x3e9577e9, {0x47085213, 0x4510361b, 0x47e47d97}, {0x00000000, 0x80000000, 0xbf800000}, 3, 110468, 86471, 86695},
    {64052, false, {0x470c3e1a, 0x4500e049, 0x47e2fdd0}, {0x470c26bc, 0x4500c64f, 0x47e2aaf7},
     0x3e037767, {0x470c3b1a, 0x4500dcf3, 0x47e2f32d}, {0xbf800000, 0x00000000, 0x00000000}, 2, 129702, 89341, 0},
    {92596, true, {0x4714ebdd, 0xc4392c55, 0x47e43e02}, {0x471529c8, 0xc4376bef, 0x47e3de32},
     0x3e8cf67c, {0x4714fce9, 0xc438b0e1, 0x47e423a1}, {0x00000000, 0x00000000, 0x3f7fffff}, 3, 445352, 93389, 93629},
    {152612, false, {0x470800a0, 0x44b47c31, 0x47e46d8e}, {0x47082587, 0x44b8e520, 0x47e457ca},
     0x3f75e5cf, {0x47082412, 0x44b8b893, 0x47e458a6}, {0x3e01abc9, 0x3f7df06a, 0x00000000}, 2, 1041, 85588, 0},
};

template <size_t N>
void check_alc3_rays(const amr::LevelCollisionWorld& world, const Alc3RayFixture (&fixtures)[N]) {
    const auto as_float = [](uint32_t bits) {
        float value;
        std::memcpy(&value, &bits, sizeof value);
        return value;
    };
    const auto as_vec = [&](const uint32_t (&bits)[3]) {
        return amr::Vec3{as_float(bits[0]), as_float(bits[1]), as_float(bits[2])};
    };
    const auto same_vec = [&](amr::Vec3 actual, const uint32_t (&bits)[3]) {
        const auto expected = as_vec(bits);
        return std::memcmp(&actual, &expected, sizeof actual) == 0;
    };
    for (const auto& fixture : fixtures) {
        const auto hit = world.trace(as_vec(fixture.start), as_vec(fixture.end), {}, nullptr,
                                     -2.f, fixture.cull_backfaces);
        const float time = as_float(fixture.time);
        if (!hit.hit || std::memcmp(&hit.time, &time, sizeof time) ||
            !same_vec(hit.location, fixture.location) || !same_vec(hit.normal, fixture.normal) ||
            unsigned(hit.source) != fixture.source || hit.triangle != fixture.triangle ||
            (hit.actor ? hit.actor->id : 0) != fixture.actor ||
            (hit.component ? hit.component->id : 0) != fixture.component)
            throw std::runtime_error("ALC3 ray fixture changed at fuzz index " +
                                     std::to_string(fixture.fuzz_index));
    }
}

} // namespace amrtest
