#include "temp_dir.h"
#include "test.h"

#include <cstdio>
#include <random>

#include "../../tools/scene_lod_cook.h"
#include "vita/lamp_light.h"

namespace {
using namespace amr;
using namespace amr::vita;
using Kind = me::PlacedLight::Kind;

struct Dice {
    std::mt19937 rng{7};
    float operator()(float lo, float hi) { return lo + (hi - lo) * float(rng() >> 8) / float(1 << 24); }
    Vec3 way() {
        for (;;) {
            const Vec3 v{(*this)(-1, 1), (*this)(-1, 1), (*this)(-1, 1)};
            const float n = std::sqrt(me::dot3(v, v));
            if (n > .1f && n < 1) return {v.x / n, v.y / n, v.z / n};
        }
    }
    me::PlacedLight lamp(bool spot) {
        me::PlacedLight l;
        l.kind = spot ? Kind::Spot : Kind::Point;
        l.origin = {(*this)(-500, 500), (*this)(-500, 500), (*this)(-500, 500)};
        l.direction = way();
        l.radius = (*this)(100, 3000);
        const float falls[] = {1, 2, 4, 8};
        l.falloff = falls[rng() % 4];
        const float outer = (*this)(5, 80);
        l.outer = std::cos(outer * 3.14159265f / 180);
        l.inner = std::cos((*this)(0, outer) * 3.14159265f / 180);
        for (auto& c : l.color) c = (*this)(0, 10);
        l.channels = 1;
        return l;
    }
};
}

// The program against the light of the cook, which has the formula of the PC.
TEST(me_lamp_program_gives_the_light_of_the_pc) {
    Dice dice;
    float worst = 0;
    int lit = 0;
    for (int i = 0; i < 40000; ++i) {
        const auto l = dice.lamp(i & 1);
        const auto n = dice.way(), other = dice.way();
        const Vec3 at{l.origin.x + dice(-1, 1) * l.radius, l.origin.y + dice(-1, 1) * l.radius, l.origin.z + dice(-1, 1) * l.radius};
        // Two steps on the surface whose product points along the normal, of any size and angle.
        const float a[3] = {n.y * other.z - n.z * other.y, n.z * other.x - n.x * other.z, n.x * other.y - n.y * other.x};
        const float b[3] = {n.y * a[2] - n.z * a[1], n.z * a[0] - n.x * a[2], n.x * a[1] - n.y * a[0]};
        const float p = dice(.1f, 9), q = dice(.1f, 9), lean = dice(-3, 3);
        float across[3], down[3], got[3];
        const bool turned = i & 2;
        for (int k = 0; k < 3; ++k) { across[k] = a[k] * p; down[k] = (b[k] * q + a[k] * lean) * (turned ? -1 : 1); }
        const float point[3] = {at.x, at.y, at.z};
        LampTerms(l, turned).shade(point, across, down, got);
        Vec3 from;
        const auto light = me::arriving(l, at, from);
        const float facing = std::max(0.f, me::dot3(n, from));
        lit += light[0] * facing > 0;
        for (size_t k = 0; k < 3; ++k) worst = std::max(worst, std::abs(got[k] - light[k] * facing));
    }
    std::printf("    %d of 40000 points lit, worst difference %.6f of 10\n", lit, worst);
    CHECK(lit > 5000);
    CHECK(worst < .004f);
}

// A draw that gets no lamp loses nothing that shows, and a stronger lamp is never left out for a weak one.
TEST(me_lamp_of_a_draw_is_the_strongest_that_reaches_it) {
    Dice dice;
    int none = 0, some = 0, wrong = 0;
    for (int i = 0; i < 4000; ++i) {
        std::vector<me::PlacedLight> lamps;
        for (int k = 0; k < 3; ++k) lamps.push_back(dice.lamp(k & 1));
        SceneBounds box;
        for (int k = 0; k < 3; ++k) { box.lo[k] = dice(-2500, 2500); box.hi[k] = box.lo[k] + dice(1, 600); }
        const int got = lamp_of(lamps, box, 1);
        (got < 0 ? none : some)++;
        const float most = got < 0 ? kLampLeast : lamp_most(lamps[size_t(got)], box);
        for (int s = 0; s < 60; ++s) {
            const Vec3 at{dice(box.lo[0], box.hi[0]), dice(box.lo[1], box.hi[1]), dice(box.lo[2], box.hi[2])};
            for (const auto& l : lamps) {
                Vec3 from;
                const auto light = me::arriving(l, at, from);
                wrong += std::max({light[0], light[1], light[2]}) > most * 1.0001f;
            }
        }
        CHECK_EQ(lamp_of(lamps, box, 2), -1);  // no lighting channel in common
    }
    std::printf("    %d draws with a lamp, %d without, %d points wrong\n", some, none, wrong);
    CHECK(none > 100 && some > 100);
    CHECK_EQ(wrong, 0);
}

// Meshes of one material share a group, but not those that other lamps light.
TEST(me_lighting_channels_of_a_mesh_reach_its_group) {
    SceneData scene;
    scene.materials.resize(1);
    const uint32_t window = 1u << 10, wall = 6;
    for (int i = 0; i < 4; ++i) {
        SceneDraw d;
        d.first_vertex = uint32_t(scene.vertices.size());
        d.first_index = uint32_t(scene.indices.size());
        d.vertex_count = d.index_count = 3;
        d.material_index = 0;
        if (i == 1) d.flags |= scene_channel_flags(4 | window);
        if (i == 2) d.flags |= scene_channel_flags(0);
        for (int k = 0; k < 3; ++k) {
            SceneVertex v{};
            v.x = float(10 * i + (k == 1));
            v.y = float(k == 2);
            scene.vertices.push_back(v);
            scene.indices.push_back(uint32_t(k));
        }
        scene.draws.push_back(d);
    }
    CHECK_EQ(scene_draw_channels(scene.draws[0], wall), wall);
    CHECK_EQ(scene_draw_channels(scene.draws[1], wall), 4 | window);
    CHECK_EQ(scene_draw_channels(scene.draws[2], wall), 0u);

    SceneLods lods;
    lods.levels = {"Level"};
    cook_scene_lods(scene, std::vector<uint32_t>(4, 0), 1000, lods);
    CHECK_EQ(lods.groups.size(), 3u);
    for (const auto& c : lods.clusters)
        CHECK_EQ(scene_draw_channels(scene.draws[c.draw], wall), scene_draw_channels(scene.draws[lods.groups[c.group]], wall));

    amrtest::TempDir dir("amr-lamp-XXXXXX");
    const std::string source = dir.path + "/source", side = source + ".vsl";
    std::FILE* f = std::fopen(source.c_str(), "wb");
    CHECK(f);
    if (!f) return;
    std::fputs("scene", f);
    std::fclose(f);
    std::string error;
    SceneLods loaded;
    CHECK(write_scene_lods(side, source, lods, &error));
    CHECK(load_scene_lods(side, source, scene, &loaded, &error));
    scene.draws[3].flags |= scene_channel_flags(window);  // one group, two lights
    CHECK(!load_scene_lods(side, source, scene, &loaded, &error));

    me::PlacedLight lamp;
    lamp.radius = 100;
    lamp.falloff = 2;
    lamp.color[0] = lamp.color[1] = lamp.color[2] = 1;
    lamp.channels = window;
    const auto box = scene_draw_bounds(scene, scene.draws[1]);
    CHECK_EQ(lamp_of({lamp}, box, scene_draw_channels(scene.draws[1], wall)), 0);
    CHECK_EQ(lamp_of({lamp}, box, scene_draw_channels(scene.draws[0], wall)), -1);
}
