// The character light: the baked-irradiance probe grid, its file, the sampler
// and the wrap-Lambert vertex light (docs/NPC.md).
#include "test.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include <unistd.h>

#include "vita/npc_light.h"

using namespace amr;
using namespace amr::vita;

namespace {

LightProbeGrid make_grid() {
    const float bmin[3] = {0, 0, 0};
    const float bmax[3] = {600, 400, 300};
    LightProbeGrid grid;
    grid.reset(bmin, bmax, 96.0f);
    return grid;
}

// A box that is bright on +X and dark on -X, uniform along Y and Z.
void fill_gradient(LightProbeGrid* grid) {
    for (int x = 0; x <= 600; x += 8)
        for (int y = 0; y <= 400; y += 40)
            for (int z = 0; z <= 300; z += 40) {
                const float t = float(x) / 600.0f;
                const float p[3] = {float(x), float(y), float(z)};
                const float rgb[3] = {0.2f + 0.8f * t, 0.2f + 0.4f * t, 0.2f + 0.1f * t};
                grid->add(p, rgb);
            }
    grid->finalize();
}

std::string temp_path(const char* name) {
    // Unique per process: concurrent runs of the suite must not clobber each
    // other's probe files (a torn file fails the round trip below).
    return std::string("/tmp/amr-bs-test-") + std::to_string(::getpid()) + "-" + name +
           ".probes";
}

}  // namespace

TEST(npc_light_grid_cells_and_samples) {
    LightProbeGrid grid = make_grid();
    CHECK_EQ(grid.dims[0] * grid.dims[1] * grid.dims[2], int(grid.count.size()));
    const float p[3] = {100, 100, 100};
    const float rgb[3] = {0.5f, 0.25f, 0.125f};
    grid.add(p, rgb);
    grid.add(p, rgb);
    CHECK_EQ(int(grid.samples), 2);
    CHECK_EQ(int(grid.occupied()), 1);
    grid.finalize();
    float out[3] = {0, 0, 0};
    CHECK(grid.sample(p, out));
    CHECK_NEAR(out[0], 0.5, 1e-5);
    CHECK_NEAR(out[1], 0.25, 1e-5);
    CHECK_NEAR(out[2], 0.125, 1e-5);
}

TEST(npc_light_dense_cells_average_every_sample_before_serialization) {
    LightProbeGrid grid = make_grid();
    const float p[3] = {48, 48, 48};
    const float dim[3] = {0.25f, 0.125f, 0.0f};
    const float bright[3] = {1.25f, 0.375f, 0.25f};
    // Both an 8-bit and a 16-bit saturating denominator fail this case.
    // Truncating the input would also miss the second half of the samples.
    for (int i = 0; i < 131072; ++i) grid.add(p, i < 65536 ? dim : bright);
    grid.finalize();
    const std::string path = temp_path("dense");
    std::string error;
    CHECK(grid.save(path, &error));
    LightProbeGrid loaded;
    CHECK(loaded.load(path, &error));
    std::remove(path.c_str());
    for (const LightProbeGrid* g : {&grid, &loaded}) {
        CHECK_EQ(g->samples, 131072u);
        CHECK_EQ(g->occupied(), size_t(1));
        float out[3]{};
        CHECK(g->sample(p, out));
        for (int k = 0; k < 3; ++k)
            CHECK_NEAR(out[k], (dim[k] + bright[k]) * 0.5f, 1e-6);
    }
}

TEST(npc_light_grid_rejects_outside_points) {
    LightProbeGrid grid = make_grid();
    CHECK(grid.empty());
    float out[3] = {0, 0, 0};
    CHECK(!grid.sample(out, out));  // empty grid
    const float inside[3] = {10, 10, 10};
    const float rgb[3] = {1, 1, 1};
    grid.add(inside, rgb);
    grid.finalize();
    const float outside[3] = {-500, 10, 10};
    grid.add(outside, rgb);
    CHECK_EQ(int(grid.samples), 1);  // the outside point is dropped
    CHECK(grid.sample(inside, out));
    CHECK_NEAR(out[0], 1.0, 1e-5);
}

TEST(npc_light_grid_round_trip) {
    LightProbeGrid grid = make_grid();
    fill_gradient(&grid);
    const std::string path = temp_path("roundtrip");
    std::string err;
    CHECK(grid.save(path, &err));
    LightProbeGrid loaded;
    CHECK(loaded.load(path, &err));
    CHECK_EQ(loaded.dims[0], grid.dims[0]);
    CHECK_EQ(loaded.dims[1], grid.dims[1]);
    CHECK_EQ(loaded.dims[2], grid.dims[2]);
    CHECK_EQ(loaded.samples, grid.samples);
    CHECK_EQ(loaded.occupied(), grid.occupied());
    CHECK_NEAR(loaded.cell, grid.cell, 1e-5);
    CHECK(loaded.rgb.size() == grid.rgb.size());
    // Bound the index: a short (torn or foreign) rgb table must not be read
    // past its end even after the size check above has already failed.
    const size_t rgb_n = std::min(loaded.rgb.size(), grid.rgb.size());
    for (size_t i = 0; i < rgb_n; ++i)
        if (std::fabs(grid.rgb[i]) > 1e-6f) {
            CHECK_NEAR(loaded.rgb[i], grid.rgb[i], 1e-6);
            break;
        }
    float a[3] = {0, 0, 0}, b[3] = {0, 0, 0};
    const float p[3] = {300, 200, 150};
    CHECK(grid.sample(p, a));
    CHECK(loaded.load(path, &err));
    CHECK(loaded.sample(p, b));
    for (int k = 0; k < 3; ++k) CHECK_NEAR(a[k], b[k], 1e-6);
    std::remove(path.c_str());
}

TEST(npc_light_grid_rejects_bad_files) {
    LightProbeGrid grid;
    std::string err;
    CHECK(!grid.load(temp_path("missing"), &err));
    CHECK(err.find("cannot read") != std::string::npos);
    const std::string path = temp_path("junk");
    if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fwrite("not a probe file at all, but long enough to pass the size check",
                    1, 60, f);
        std::fclose(f);
    }
    CHECK(!grid.load(path, &err));
    std::remove(path.c_str());
}

TEST(npc_light_character_light_points_at_the_bright_side) {
    LightProbeGrid grid = make_grid();
    fill_gradient(&grid);
    const float center[3] = {300, 200, 150};
    const float extent[3] = {30, 30, 60};
    const CharacterLight light = character_light_from_grid(grid, center, extent);
    CHECK(light.ambient[0] > light.ambient[2]);
    CHECK(light.direction[0] > 0.9f);  // +X is the bright side
    CHECK(light.strength > 0.0f);
    CHECK(light.strength <= 0.55f);
}

TEST(npc_light_empty_grid_stays_unlit) {
    const LightProbeGrid empty;
    const float center[3] = {0, 0, 0};
    const float extent[3] = {1, 1, 1};
    const CharacterLight light = character_light_from_grid(empty, center, extent);
    CHECK_NEAR(light.ambient[0], 1.0, 1e-6);
    CHECK_NEAR(light.ambient[1], 1.0, 1e-6);
    CHECK_NEAR(light.strength, 0.0, 1e-6);
    CHECK_NEAR(light.direction[2], 1.0, 1e-6);
}

TEST(npc_light_normals_from_skinned_triangles) {
    // One triangle in the XY plane, wound either way: the centroid vote must
    // still point its normal away from the mesh centre.
    std::vector<AliceDrawVertex> verts(3);
    verts[0].x = 0; verts[0].y = 0; verts[0].z = 0;
    verts[1].x = 100; verts[1].y = 0; verts[1].z = 0;
    verts[2].x = 0; verts[2].y = 100; verts[2].z = 0;
    const uint16_t indices[3] = {0, 2, 1};
    AliceSection section;
    section.first_index = 0;
    section.index_count = 3;
    std::vector<float> normals(9, 0.0f);
    character_world_normals(verts.data(), verts.size(), indices, {section}, normals.data());
    for (int i = 0; i < 3; ++i) {
        const float len = std::sqrt(normals[size_t(i) * 3] * normals[size_t(i) * 3] +
                                    normals[size_t(i) * 3 + 1] * normals[size_t(i) * 3 + 1] +
                                    normals[size_t(i) * 3 + 2] * normals[size_t(i) * 3 + 2]);
        CHECK_NEAR(len, 1.0, 1e-5);
    }
    CHECK_EQ(pack_normal_byte(0.0f), uint8_t(128));
    CHECK_EQ(pack_normal_byte(1.0f), uint8_t(255));
    CHECK_EQ(pack_normal_byte(-1.0f), uint8_t(0));
}

TEST(npc_light_vertex_light_matches_the_shader) {
    CharacterLight light;
    light.ambient[0] = 0.4f;
    light.ambient[1] = 0.3f;
    light.ambient[2] = 0.2f;
    light.direction[0] = 1.0f;
    light.direction[1] = 0.0f;
    light.direction[2] = 0.0f;
    light.strength = 0.5f;
    // +X normal: ndl = 1 -> k = 1.5. -X normal: ndl = 0 -> k = 0.5.
    const float normals[6] = {1, 0, 0, -1, 0, 0};
    float out[6] = {0, 0, 0, 0, 0, 0};
    character_vertex_light(normals, 2, light, out);
    CHECK_NEAR(out[0], 0.6, 1e-6);
    CHECK_NEAR(out[3], 0.2, 1e-6);
    CHECK_NEAR(out[1], 0.45, 1e-6);
    CHECK_NEAR(out[4], 0.15, 1e-6);
    const float special[] = {0, 0, std::numeric_limits<float>::quiet_NaN(),
                             1, std::numeric_limits<float>::infinity(), 0};
    character_vertex_light(special, 2, light, out);
    CHECK_EQ(out[0], light.ambient[0]);
    CHECK_EQ(out[3], .5f * light.ambient[0]);
    character_vertex_light(nullptr, 2, light, out);
    CHECK_EQ(out[3], light.ambient[0]);
}

TEST(npc_light_scalar_bytes_scale_and_in_place) {
    constexpr size_t count = 122880;
    CharacterLight light{{0x1p-149f, .73f, .29f}, {-.75f, .25f, .5f}, .55f};
    std::vector<float> normals(3*count), expected(3*count), out(3*count);
    size_t errors = 0;
    for (size_t i = 0; i < count; ++i) {
        float* n = normals.data() + 3*i;
        n[0] = i % 11 ? float(int(i % 511) - 255) / 128.f : 0.f;
        n[1] = i % 11 ? -0x1p-149f : 0.f;
        n[2] = i % 11 ? float(int(i % 233) - 116) / 97.f : 0.f;
        const float d = n[0]*light.direction[0] + n[1]*light.direction[1] + n[2]*light.direction[2];
        const float h = d*.5f + .5f;
        const float ndl = h < 0.f ? 0.f : h > 1.f ? 1.f : h;
        const float k = 1.f + light.strength*(ndl*2.f - 1.f);
        CharacterShade s;
        const MeSecondLight surface{i % 2 ? .5f : .75f, i % 3 ? 0.f : .75f, .25f, .5f};
        for (int c = 0; c < 3; ++c) {
            expected[3*i+c] = light.ambient[c]*k;
            s.ambient[c] = float((i+c) % 101) / 83.f;
            s.lamp[c] = light.ambient[c];
            s.second[c] = float(c+1)*.125f;
        }
        const auto shade = vertex_shade(s, surface);
        const float grey = .3f*s.second[0] + .59f*s.second[1] + .11f*s.second[2];
        float ground[3]{}, sky[3]{}, scale = 1.f;
        for (int c = 0; c < 3; ++c) {
            if (surface.share > 0) {
                ground[c] = s.second[c] + surface.down*(grey-s.second[c]);
                sky[c] = surface.share*(s.second[c] + surface.up*(grey-s.second[c]));
            }
            const float extra = surface.edge > .5f ? ground[c]+sky[c] :
                                (ground[c] > sky[c] ? ground[c] : sky[c]);
            const float peak = s.ambient[c]+s.lamp[c]+extra;
            if (peak > scale) scale = peak;
        }
        errors += scale != shade.scale;
        for (int c = 0; c < 3; ++c)
            errors += shade.ambient[c] != s.ambient[c]/scale || shade.lamp[c] != s.lamp[c]/scale ||
                      shade.ground[c] != ground[c]/scale || shade.sky[c] != sky[c]/scale;
    }
    character_vertex_light(normals.data(), count, light, out.data());
    character_vertex_light(normals.data(), count, light, normals.data());
    for (float v : out) errors += !std::isfinite(v);
    CHECK_EQ(errors, 0u);
    CHECK(std::memcmp(out.data(), expected.data(), out.size()*sizeof(float)) == 0);
    CHECK(std::memcmp(normals.data(), expected.data(), out.size()*sizeof(float)) == 0);
}
