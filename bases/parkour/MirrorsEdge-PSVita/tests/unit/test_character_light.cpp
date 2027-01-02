// The light of people: the numbers of its sphere, the light of today through the new program, and the lamps of a real
// level that are switched, faded, coloured, widened and moved. docs/engine/rule-character-light.md
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "core/character_light.h"
#include "core/instance.h"
#include "core/me_campaign.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/package.h"
#include "core/particle_source.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"
#include "vita/npc_light.h"

using namespace amr;
using namespace amr::vita;

namespace {
Vec3 unit(float x, float y, float z) {
    const float l = std::sqrt(x*x + y*y + z*z);
    return {x/l, y/l, z/l};
}
float dot(const Vec3& a, const Vec3& b) { return a.x*b.x + a.y*b.y + a.z*b.z; }

// The smooth form of a cosine, by hand: I/4 + I/2 c + 5/32 I (3 c^2 - 1).
float soft(float c) { return .25f + .5f*c + 5.f/32*(3*c*c - 1); }

const Vec3 kSides[] = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {0, -1, 0}, unit(1, 1, 1), unit(-1, 2, .5f), unit(.2f, -.7f, -1)};

float linear_of(uint8_t code) {
    return float(std::pow(code/255., 2.2));  // 0x0115e240
}

struct Level {
    MeRuntime rt;
    std::unique_ptr<World> world;
    MeNativeState state;
    Level(const std::vector<std::string>& maps, const std::string& data, const std::string& plain) {
        std::string why;
        auto wanted = campaign::chapter_packages(campaign::chapter_for_map("Escape_p")->zones.front());
        wanted.resize(8);  // the scripts and the start-up package
        wanted.insert(wanted.end(), maps.begin(), maps.end());
        for (const auto& name : wanted) {
            auto p = Package::load_file(plain + "/" + name + ".upk", Package::Mode::kStream, &why);
            if (!p) p = Package::load_file(data + "/plain/" + name + ".upk", Package::Mode::kStream, &why);
            if (!p) throw std::runtime_error(name + ": " + why);
            rt.linker.add_package(std::move(p));
        }
        rt.linker.link();
        if (!load_pc_config(data + "/game", "INT", &rt.config, &why)) throw std::runtime_error(why);
        instantiate_all(rt.linker, &rt.instances, [&] { rt.applied = apply_config(rt.linker, rt.config, rt.config); });
        (void)take_native_export_errors();  // a map alone misses the meshes and sounds of its neighbours
        rt.vm = std::make_unique<Vm>(rt.linker);
        rt.vm->register_core_natives();
        world = std::make_unique<World>(rt.linker, *rt.vm);
        rt.vm->world = world.get();
        rt.vm->me_state = &state;
        if (!world->adopt_levels(maps, &why)) throw std::runtime_error(why);
    }
};

template <class T> void write(Object* o, const char* name, const T& value) {
    const auto* p = apt::find_property(o->cls, name);
    CHECK(p != nullptr);
    std::memcpy(o->props + p->offset, &value, sizeof value);
}

float away(const LightSphere& a, const LightSphere& b) {
    float most = 0;
    for (int k = 0; k < 3; ++k) for (int i = 0; i < 9; ++i) most = std::max(most, std::abs(a.c[k][i] - b.c[k][i]));
    return most;
}
}  // namespace

// GOG 0x00ff3eb6 checks the squared length of the first band before taking a lamp out of the sum.
TEST(character_light_even_sky_has_no_main_lamp_or_shadow) {
    const float grey[3] = {.5f, .5f, .5f};
    LightSphere sky;
    sky.sky(grey, grey);
    LightSphere rest;
    const auto lamp = sky.main_lamp(&rest);
    for (float c : lamp.color) CHECK_EQ(c, 0.f);
    CHECK_EQ(away(rest, sky), 0.f);
    CHECK(!shadow_shade(sky).any);
    const auto shade = character_shade(sky);
    for (int k = 0; k < 3; ++k) {
        CHECK_NEAR(shade.ambient[k], grey[k], 1e-6f);
        CHECK_EQ(shade.lamp[k], 0.f);
    }
    for (auto& channel : sky.c) channel[3] = .003f;
    CHECK(!shadow_shade(sky).any);
    for (float c : character_shade(sky).lamp) CHECK_EQ(c, 0.f);
    for (auto& channel : sky.c) channel[3] = .0032f;
    CHECK(shadow_shade(sky).any);
}

TEST(character_light_sphere_has_the_numbers_of_the_pc) {
    const Vec3 from = unit(.3f, -.5f, .8f);
    const float color[3] = {2, 1, .5f};
    LightSphere s;
    s.lamp(from, color);
    for (const auto& n : kSides) {
        float out[3];
        s.value(n, out);
        for (int k = 0; k < 3; ++k) CHECK_NEAR(out[k], color[k]*soft(dot(n, from)), 1e-5f);
    }
    // Apart and together again: one lamp leaves nothing.
    LightSphere rest;
    const auto lamp = s.main_lamp(&rest);
    CHECK_NEAR(dot(lamp.towards, from), 1.f, 1e-5f);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(lamp.color[k], color[k], 1e-4f);
    CHECK(away(rest, {}) < 1e-4f);
    const auto shade = character_shade(s);
    for (int k = 0; k < 3; ++k) {
        CHECK_NEAR(shade.lamp[k], color[k], 1e-4f);
        CHECK_NEAR(shade.ambient[k], 0.f, 1e-4f);
    }
    // The sky: its colour from above, the lower one from below, half of each from the side.
    const float up[3] = {.8f, .9f, 1}, down[3] = {.1f, .2f, .3f};
    LightSphere sky;
    sky.sky(up, down);
    float out[3];
    sky.value({0, 0, 1}, out);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(out[k], up[k], 1e-5f);
    sky.value({0, 0, -1}, out);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(out[k], down[k], 1e-5f);
    sky.value({1, 0, 0}, out);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(out[k], (up[k] + down[k])/2, 1e-5f);
    // The bounce of a grey lamp: a fifth of it from the other side.
    const float grey[3] = {1, 1, 1};
    LightSphere b;
    b.lamp({0, 0, 1}, grey);
    b.bounce(.2f);
    b.value({0, 0, -1}, out);
    const float wanted = soft(-1) + .2f*(.25f + .5f - 5.f/32*2);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(out[k], wanted, 1e-5f);
    // The glow of a mesh is the same on every side, and the bounce adds nothing to it.
    const float glow[3] = {.35f, .33f, .5f};
    const auto lit = character_shade(b, 0, glow), dark = character_shade({}, .2f, glow);
    for (int k = 0; k < 3; ++k) {
        CHECK_NEAR(dark.ambient[k] + dark.lamp[k]/4, glow[k], 1e-5f);
        float with[3], without[3];
        LightSphere g = b;
        g.glow(glow);
        g.value({0, 1, 0}, with);
        b.value({0, 1, 0}, without);
        CHECK_NEAR(with[k] - without[k], glow[k], 1e-5f);
        CHECK(lit.ambient[k] > character_shade(b).ambient[k]);
    }
}

// The switch: the program of the characters shows the constant light as it did, for every side of a body.
TEST(character_light_of_today_is_the_same_in_the_new_program) {
    std::mt19937 random(7);
    std::uniform_real_distribution<float> any(-1, 1), some(0, 1);
    for (int i = 0; i < 2000; ++i) {
        CharacterLight light;
        const Vec3 d = unit(any(random), any(random), any(random) + 1.01f);
        light.direction[0] = d.x, light.direction[1] = d.y, light.direction[2] = d.z;
        light.strength = some(random);
        for (float& c : light.ambient) c = 1.5f*some(random);
        const Vec3 n = unit(any(random), any(random), any(random) + 1.01f);
        const auto v = vertex_shade(character_shade(light));
        CHECK(v.scale >= 1);
        // As tex_char_v.cg did: half-Lambert, one gain for the three colours.
        const float ndl = std::clamp(dot(n, d)*.5f + .5f, 0.f, 1.f), k = 1 + light.strength*(ndl*2 - 1);
        const float x = std::max(dot(n, {v.direction[0], v.direction[1], v.direction[2]}), v.direction[3]);
        for (int c = 0; c < 3; ++c) {
            const float now = v.ambient[c] + v.lamp[c]*x;
            CHECK(now >= -1e-6f && now <= 1 + 1e-6f);  // a varying of the program ends there
            CHECK_NEAR(now*v.scale, light.ambient[c]*k, 2e-6f);
        }
    }
}

// 0x00f62690. A map can give a spot an outer angle below its inner one.
TEST(character_light_spot_opens_to_its_inner_angle) {
    const auto angles = [](float inner, float outer, double in, double out) {
        const auto c = spot_cone(inner, outer);
        CHECK(std::abs(std::acos(double(c.inner)) - in) < 2e-4);
        CHECK(std::abs(std::acos(double(c.outer)) - out) < 2e-4);
        CHECK(c.scale > 0 && std::abs(double(c.scale)*(double(c.inner) - double(c.outer)) - 1) < 1e-3);
    };
    const double degree = 3.14159265358979/180;
    angles(20, 44, 20*degree, 44*degree);
    angles(40, 20, 40*degree, 40*degree + .001);
    angles(0, 0, 0, .001);
    angles(-5, 30, 0, 30*degree);
    angles(120, 150, 89*degree, 89*degree + .001);
}

TEST(character_light_volumes_include_and_exclude_pawn_bounds) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/Scraper_Heli_Lgts.upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with Scraper_Heli_Lgts");
        return;
    }
    struct LevelLight { bool before = rooftop_light; LevelLight() { rooftop_light = false; } ~LevelLight() { rooftop_light = before; } } on;
    Level level({"Scraper_Heli_Lgts"}, data, plain);
    auto& w = *level.world;
    auto& lights = level.state.character_lights;
    auto* pawn = w.new_subobject(w.linker().find_class("Engine.Pawn"), w.world_info());
    auto* mesh = w.new_subobject(w.linker().find_class("Engine.SkeletalMeshComponent"), pawn);
    const auto extent = apt::property(mesh, "Bounds").field("BoxExtent");
    const Vec3 half{20, 10, 40};
    std::memcpy(const_cast<uint8_t*>(extent.data), &half, sizeof half);
    auto settings = lights.settings(w, mesh);
    settings.channels = ~0u;
    settings.environment = true;
    std::vector<Object*> spots;
    for (auto* a : w.actors()) if (apt::is_a(a, "Light")) {
        auto* c = w.get_object(a, "LightComponent");
        w.set_bool(c, "bEnabled", false);
        if (!w.get_bool(c, "bUseVolumes")) continue;
        w.set_vec(a, "Location", {-8000, 8000, 75000});
        w.set_rot(a, "Rotation", {});
        w.set_float(c, "Radius", 5000);
        w.set_bool(c, "CastShadows", false);
        spots.push_back(c);
    }
    if (spots.size() != 2) throw std::runtime_error("expected two spots");
    // Both have the same box. Move the second box from the exclusion list into the inclusion list.
    auto& pkg = *spots[1]->package;
    const size_t index = size_t(spots[1]->export_index);
    std::vector<uint8_t> bytes;
    CHECK(pkg.read_native_export(index, bytes));
    if (bytes.size() < 240) throw std::runtime_error("missing volume");
    std::rotate(bytes.end()-240, bytes.end()-236, bytes.end());
    CHECK(pkg.retain_native_tail(index, std::move(bytes), 0));
    CHECK(pkg.retained_native_export_bytes(size_t(spots[0]->export_index)) > 0);
    pkg.release_bytes();
    const auto lit = [&](float x) {
        const Vec3 at{x, 8000, 75000};
        w.set_vec(pawn, "Location", at);
        return away(lights.sum(w, pawn, at, settings, false), {}) > 0;
    };
    for (auto* c : spots) {
        const bool include = c == spots[1];
        w.set_bool(c, "bEnabled", true);
        CHECK_EQ(lit(-7000), include);
        CHECK_EQ(lit(-6100), include);  // the centre is outside, the box crosses the plane
        CHECK_EQ(lit(-6000), !include);
        w.set_bool(c, "bEnabled", false);
    }
}

TEST(character_light_follows_the_lamps_of_a_level) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::vector<std::string> maps{"Subway_Train_Spt", "Boat_Deck_Spt", "Escape_Off_Lgts"};
    for (const auto& name : maps) if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
        return;
    }
    Level level(maps, data, plain);
    auto& w = *level.world;
    auto& lights = level.state.character_lights;
    CharacterLights::Settings all;
    all.channels = ~0u;
    all.environment = true;
    (void)lights.sum(w, nullptr, {}, all, false);  // makes the list
    CHECK(!lights.lights().empty());
    const auto now = [&](const Vec3& at) {
        auto s = lights.sum(w, nullptr, at, all, false);
        s.add(lights.sum(w, nullptr, at, all, true));
        return s;
    };
    for (const auto& l : lights.lights()) w.set_bool(l.component, "bEnabled", false);
    int moved = 0, faded = 0;
    using Kind = CharacterLights::Light::Kind;
    const auto rows = lights.lights();
    int spots = 0, narrow = 0;
    for (const auto& l : rows) if (l.kind == Kind::Spot) {
        const float inner = w.get_float(l.component, "InnerConeAngle"), outer = w.get_float(l.component, "OuterConeAngle");
        const auto want = spot_cone(inner, outer);
        CHECK(l.cone.inner == want.inner && l.cone.outer == want.outer && l.cone.scale == want.scale);
        ++spots;
        narrow += outer < inner;
    }
    std::printf("    %d spots, %d with the outer angle below the inner one\n", spots, narrow);
    CHECK(spots > 0);
    for (const auto& l : rows) {
        if (!l.channels || !l.changes || (l.kind != Kind::Point && l.kind != Kind::Spot)) continue;
        const auto expect = [&](Vec3 lamp, float brightness, const uint8_t rgb[3], float radius) {
            const Vec3 way = l.kind == Kind::Spot ? l.direction : Vec3{0, 0, -1};
            const Vec3 at{lamp.x + way.x*radius/2, lamp.y + way.y*radius/2, lamp.z + way.z*radius/2};
            LightSphere want;
            const float falloff = w.get_float(l.component, "FalloffExponent");
            const float color[3] = {linear_of(rgb[0])*brightness, linear_of(rgb[1])*brightness, linear_of(rgb[2])*brightness};
            want.lamp({-way.x, -way.y, -way.z}, color, std::pow(.75f, falloff));
            const float most = std::max({color[0], color[1], color[2]});
            const float wrong = away(now(at), want);
            if (wrong > 2e-3f*most) std::printf("    %s: %f of %f\n", l.actor->path().c_str(), double(wrong), double(most));
            CHECK(wrong <= 2e-3f*most);
        };
        Vec3 at = w.get_vec(l.actor, "Location");
        uint8_t rgb[3] = {200, 100, 50};
        const auto color = [&] { const uint8_t bgra[4] = {rgb[2], rgb[1], rgb[0], 255}; write(l.component, "LightColor", bgra); };
        color();
        write(l.component, "Brightness", 2.f);
        write(l.component, "Radius", 1000.f);
        CHECK(away(now(at), {}) == 0);  // still switched off
        w.set_bool(l.component, "bEnabled", true);
        expect(at, 2, rgb, 1000);
        write(l.component, "Brightness", .5f);
        expect(at, .5f, rgb, 1000);
        rgb[0] = 20, rgb[2] = 250;
        color();
        expect(at, .5f, rgb, 1000);
        write(l.component, "Radius", 300.f);
        expect(at, .5f, rgb, 300);
        ++faded;
        if (l.dynamic) {
            at = {at.x + 700, at.y - 300, at.z + 50};
            w.set_vec(l.actor, "Location", at);
            expect(at, .5f, rgb, 300);
            ++moved;
        }
        w.set_bool(l.component, "bEnabled", false);
    }
    std::printf("    %zu lamps, %d faded, %d moved\n", rows.size(), faded, moved);
    CHECK(faded > 0);
    CHECK(moved > 0);
}

// The table of places and radii that skips far lamps leaves out none that is near, in the order of the list.
TEST(character_light_leaves_out_no_near_lamp) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::vector<std::string> maps{"Subway_Train_Spt", "Boat_Deck_Spt", "Escape_Off_Lgts"};
    for (const auto& name : maps) if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
        return;
    }
    Level level(maps, data, plain);
    auto& w = *level.world;
    auto& lights = level.state.character_lights;
    CharacterLights::Settings all;
    all.channels = ~0u;
    all.environment = true;
    // None of these levels has a lamp that stands and that a scene may change: every tenth becomes one.
    int n = 0;
    for (auto* o : level.rt.linker.objects())
        if (o && o->props && o->cls && apt::is_a(o, "PointLight") && w.get_bool(o, "bStatic") && n++ % 10 == 0) {
            w.set_bool(o, "bStatic", false);
            w.set_bool(o, "bNoDelete", true);
            w.set_bool(o, "bMovable", false);
        }
    (void)lights.sum(w, nullptr, {}, all, false);
    using Kind = CharacterLights::Light::Kind;
    size_t places = 0, near = 0, wrong = 0;
    const auto compare = [&] {
        const auto rows = lights.lights();
        for (const auto& centre : rows) {
            if (centre.kind != Kind::Point) continue;
            for (const float share : {0.f, .5f, .9999f, 1.0001f}) {
                const Vec3 at{centre.at.x + centre.radius*share, centre.at.y, centre.at.z};
                std::vector<const Object*> want, got;
                for (const auto& l : lights.lights()) {
                    if (l.kind != Kind::Point || l.dynamic || !l.channels || !w.get_bool(l.component, "bEnabled") ||
                        w.get_float(l.component, "Brightness") <= 0) continue;
                    const Vec3 d{l.at.x-at.x, l.at.y-at.y, l.at.z-at.z};
                    const float radius = w.get_float(l.component, "Radius");
                    if (dot(d, d) < radius*radius) want.push_back(l.component);
                }
                std::vector<CharacterLights::Part> parts;
                (void)lights.sum(w, nullptr, at, all, false, &parts);
                for (const auto& p : parts) if (p.light->kind == Kind::Point) got.push_back(p.light->component);
                ++places, near += want.size(), wrong += got != want;
            }
        }
    };
    compare();
    // A lamp that a scene may change grows after the table was made, and another one goes away.
    const auto rows = lights.lights();
    int grown = 0;
    for (const auto& l : rows) if (l.kind == Kind::Point && l.changes && !l.dynamic) write(l.component, "Radius", 5000.f), ++grown;
    CHECK(grown > 5);
    for (const auto& l : rows) if (l.kind == Kind::Point && !l.changes) { lights.actor_unlisted(l.actor); break; }
    CHECK_EQ(lights.lights().size() + 1, rows.size());
    compare();
    std::printf("    %zu lamps, %zu places, %zu near lamps\n", rows.size(), places, near);
    CHECK_EQ(wrong, size_t(0));
    CHECK(near > places);
}

// Twelve people at once: no tick asks for more rays than its share, and in the end each has the light of the whole sum.
TEST(character_light_spreads_its_rays_over_the_ticks) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string map = "Escape_Off_Lgts";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + map + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", map.c_str());
        return;
    }
    Level level({map}, data, plain);
    auto& w = *level.world;
    auto& lights = level.state.character_lights;
    Object* mesh = nullptr;
    for (auto* o : level.rt.linker.objects())
        if (!mesh && o && o->props && o->cls && apt::is_a(o, "MeshComponent") && !w.get_object(o, "LightEnvironment")) mesh = o;
    CHECK(mesh != nullptr);
    write(mesh, "LightingChannels", ~0u);
    const auto settings = CharacterLights::settings(w, mesh);
    CharacterLights::Settings shadowed = settings;
    (void)lights.sum(w, nullptr, {}, shadowed, false);
    std::vector<const Object*> people;
    std::vector<Vec3> places;
    for (const auto& l : lights.lights()) {
        if (people.size() == 12) break;
        if (!l.shadows || !(l.plain & settings.channels) || l.kind == CharacterLights::Light::Kind::Directional) continue;
        people.push_back(l.actor);
        const Vec3 at = w.get_vec(l.actor, "Location");
        places.push_back({at.x + 20, at.y, at.z - 60});
    }
    CHECK(people.size() >= 4);
    uint64_t most = 0, before = lights.counts.rays;
    double t = 1;
    for (int i = 0; i < 600; ++i, t += 1/60.) {
        lights.tick(w, t);
        for (size_t p = 0; p < people.size(); ++p) (void)lights.sample(w, people[p], mesh, places[p], t, false);
        most = std::max(most, lights.counts.rays - before);
        before = lights.counts.rays;
    }
    CHECK(most > 0);
    CHECK(most <= 2);  // one for the lamps that stand, one for those that ride
    // They come into the picture: the light is ready.
    lights.tick(w, t);
    for (size_t p = 0; p < people.size(); ++p) {
        const auto got = lights.sample(w, people[p], mesh, places[p], t).direct;
        auto want = lights.sum(w, people[p], places[p], settings, false);
        want.add(lights.sum(w, people[p], places[p], settings, true));
        CHECK(away(got, want) < 1e-5f);
        CHECK(away(want, {}) > 0);
    }
    std::printf("    %zu people, at most %llu rays in a tick\n", people.size(), (unsigned long long)most);
    // Out of the picture he goes to the place of another. When he comes back he has the light of there, without a fade.
    for (int i = 0; i < 600; ++i, t += 1/60.) {
        lights.tick(w, t);
        for (size_t p = 0; p < people.size(); ++p) (void)lights.sample(w, people[p], mesh, places[p ? p : 1], t, p != 0);
    }
    // Just after a sum that nobody saw: later the wait is over, and any fade would end at once.
    // The others are not asked any more; after 30 ticks the sums that they had begun are done.
    auto unseen = lights.counts.sums;
    for (int i = 0; i < 600 && (i <= 30 || lights.counts.sums == unseen); ++i, t += 1/60.) {
        if (i == 30) unseen = lights.counts.sums;
        lights.tick(w, t);
        (void)lights.sample(w, people[0], mesh, places[1], t, false);
    }
    CHECK(lights.counts.sums > unseen);
    lights.tick(w, t);
    auto there = lights.sum(w, people[0], places[1], settings, false);
    there.add(lights.sum(w, people[0], places[1], settings, true));
    CHECK(away(there, lights.sum(w, people[0], places[0], settings, false)) > 1e-3f);  // another light than before
    CHECK(away(lights.sample(w, people[0], mesh, places[1], t).direct, there) < 1e-5f);
    // Somebody new in the picture has his whole light at once; who has gone is forgotten.
    const Object* stranger = mesh;
    const auto first = lights.sample(w, stranger, mesh, places[0], t).direct;
    auto whole = lights.sum(w, stranger, places[0], settings, false);
    whole.add(lights.sum(w, stranger, places[0], settings, true));
    CHECK(away(first, whole) < 1e-5f);
    lights.actor_unlisted(stranger);
    // A lamp that goes takes its light along.
    const auto* lamp = people[0];
    const size_t count = lights.lights().size();
    lights.actor_unlisted(lamp);
    CHECK(lights.lights().size() == count - 1);
    for (int i = 0; i < 240; ++i, t += 1/60.) {
        lights.tick(w, t);
        (void)lights.sample(w, people[1], mesh, places[0], t);
    }
    auto want = lights.sum(w, people[1], places[0], settings, false);
    want.add(lights.sum(w, people[1], places[0], settings, true));
    CHECK(away(lights.sample(w, people[1], mesh, places[0], t).direct, want) < 1e-5f);
}

namespace {
// One ball in empty space, and the pieces of the rays that were asked.
struct Ball final : CollisionWorld {
    Vec3 at{};
    float radius = 0;
    std::vector<std::pair<Vec3, Vec3>> asked;
    CollisionStats none{};
    bool ray_blocked(const Vec3& a, const Vec3& b, const LineTraceQuery*, const Object*, RayPurpose, const Object*) override {
        asked.push_back({a, b});
        const Vec3 d{b.x-a.x, b.y-a.y, b.z-a.z}, m{at.x-a.x, at.y-a.y, at.z-a.z};
        const float t = std::clamp(dot(m, d)/std::max(1e-6f, dot(d, d)), 0.f, 1.f);
        const Vec3 off{m.x-d.x*t, m.y-d.y*t, m.z-d.z*t};
        return dot(off, off) < radius*radius;
    }
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override { return false; }
    bool line_trace(const Vec3&, const Vec3&, const Vec3&, SweepHit*, const Object*, float, bool, SweepContact, const LineTraceQuery*) override { return false; }
    const CollisionStats& stats() const override { return none; }
};
struct InTheWorld {
    CollisionWorld* before = collision_world();
    explicit InTheWorld(CollisionWorld* w) { set_collision_world(w); }
    ~InTheWorld() { set_collision_world(before); }
};
}  // namespace

// The floor under a body is one of the rays of a tick. Somebody who runs asks in every tick, and the lamps still get their turn.
TEST(character_light_floor_takes_its_turn) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string map = "Escape_Off_Lgts";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + map + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", map.c_str());
        return;
    }
    // A slope through z = 40 at x = 0, and nothing in the way of the lamps.
    struct Slope final : CollisionWorld {
        Vec3 n{.6f, 0, .8f};
        const float d = 32;
        uint64_t lamps = 0, floors = 0;
        Vec3 from{}, to{};
        CollisionStats none{};
        bool ray_blocked(const Vec3&, const Vec3&, const LineTraceQuery*, const Object*, RayPurpose, const Object*) override { ++lamps; return false; }
        bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override { return false; }
        bool line_trace(const Vec3& a, const Vec3& b, const Vec3&, SweepHit* hit, const Object*, float, bool, SweepContact, const LineTraceQuery*) override {
            ++floors, from = a, to = b;
            const float ha = dot(n, a) - d, hb = dot(n, b) - d;
            if (ha < 0 || hb > 0) return false;
            hit->time = ha/(ha - hb), hit->normal = n;
            return true;
        }
        const CollisionStats& stats() const override { return none; }
    } slope;
    Level level({map}, data, plain);
    auto& w = *level.world;
    auto& lights = level.state.character_lights;
    Object* mesh = nullptr;
    for (auto* o : level.rt.linker.objects())
        if (!mesh && o && o->props && o->cls && apt::is_a(o, "MeshComponent") && !w.get_object(o, "LightEnvironment")) mesh = o;
    CHECK(mesh != nullptr);
    if (!mesh) return;
    write(mesh, "LightingChannels", ~0u);
    const auto settings = CharacterLights::settings(w, mesh);
    // A component that is gone or half made has the settings of nobody.
    Object empty;
    for (Object* none : {static_cast<Object*>(nullptr), &empty}) {
        const auto s = CharacterLights::settings(w, none);
        CHECK(!s.environment && !(s.radius > 0));
    }
    (void)lights.sum(w, nullptr, {}, settings, false);
    std::vector<const Object*> people;
    std::vector<Vec3> places;
    for (const auto& l : lights.lights()) {
        if (people.size() == 4) break;
        if (!l.shadows || l.dynamic || !(l.plain & settings.channels) || l.kind == CharacterLights::Light::Kind::Directional) continue;
        people.push_back(l.actor);
        const Vec3 at = w.get_vec(l.actor, "Location");
        places.push_back({at.x + 20, at.y, at.z - 60});
    }
    CHECK_EQ(people.size(), size_t(4));
    if (people.size() != 4) return;
    InTheWorld here(&slope);
    double t = 1;
    const auto tick = [&](bool ask) {
        for (size_t p = 0; p < 4; ++p) (void)lights.sample(w, people[p], mesh, places[p], t);
        if (ask) lights.ask_floor(people[1], {10, 5, 100}, 200);
        t += 1/60.;
        const uint64_t lamps = slope.lamps, floors = slope.floors;
        lights.tick(w, t);
        return std::pair{slope.lamps - lamps, slope.floors - floors};
    };
    (void)tick(false);
    CHECK_EQ(slope.floors, uint64_t(0));
    CHECK(!lights.known(people[1])->floor.found);
    const auto sums = lights.counts.sums;
    uint64_t lamps = 0, floors = 0, most = 0;
    for (int i = 0; i < 600; ++i) {
        const auto [a, b] = tick(true);
        lamps += a, floors += b, most = std::max(most, a + b);
    }
    std::printf("    %llu rays to lamps, %llu to the floor, %llu sums\n", (unsigned long long)lamps, (unsigned long long)floors,
                (unsigned long long)(lights.counts.sums - sums));
    CHECK_EQ(most, uint64_t(1));
    CHECK_EQ(floors, uint64_t(200));
    CHECK(lamps > 10 && lights.counts.sums - sums > 60);
    // 100 above the origin and 10 to the side: the slope is at z = (32 - .6*10)/.8 = 32.5 there.
    CHECK_NEAR(slope.to.z, -100.f, 1e-4f);
    const auto& floor = lights.known(people[1])->floor;
    CHECK(floor.found && floor.when > t - .06);
    const float plane[4] = {.6f, 0, .8f, 32};
    for (int k = 0; k < 4; ++k) CHECK_NEAR(floor.plane[k], plane[k], 1e-3f);
    CHECK(!lights.known(people[0])->floor.found);
    // A wish holds for one tick only. A floor out of reach, one that is a wall, and somebody who has gone: none.
    for (int i = 0; i < 4; ++i) (void)tick(false);
    CHECK_EQ(tick(false).second, uint64_t(0));
    lights.ask_floor(people[1], {10, 5, 100}, 50);
    lights.tick(w, t), lights.tick(w, t);
    CHECK(!lights.known(people[1])->floor.found);
    lights.tick(w, t);
    slope.n = {.9f, 0, .43589f};
    lights.ask_floor(people[1], {10, 5, 100}, 200);
    const uint64_t steep = slope.floors;
    lights.tick(w, t), lights.tick(w, t);
    CHECK_EQ(slope.floors, steep + 1);
    CHECK(!lights.known(people[1])->floor.found);
    lights.tick(w, t);
    lights.ask_floor(people[1], {10, 5, 100}, 200);
    lights.actor_unlisted(people[1]);
    const uint64_t before = slope.floors;
    lights.tick(w, t);
    CHECK_EQ(slope.floors, before);
    // The same when he goes between the two halves.
    lights.ask_floor(people[2], {10, 5, 100}, 200);
    lights.tick(w, t);
    CHECK_EQ(slope.floors, before + 1);
    lights.actor_unlisted(people[2]);
    lights.tick(w, t);
    CHECK(!lights.known(people[2]));
}

// 0x00ff5b40: far from the eye the next sum comes later, up to ten times, and the light still arrives when it is due.
TEST(character_light_far_away_waits_longer) {
    // Bounds of 100: nothing changes up to 200, then in proportion, from 2000 on ten times. A small one counts as 50.
    for (const auto& [distance, radius, want] : {std::array<float, 3>{0, 100, 1}, {200, 100, 1}, {500, 100, 2.5f}, {2000, 100, 10}, {9000, 100, 10},
                                                 {500, 20, 5}, {9000, 0, 1}})
        CHECK_NEAR(CharacterLights::slower(distance, radius), want, 1e-5f);
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string map = "Escape_Off_Lgts";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + map + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", map.c_str());
        return;
    }
    Level level({map}, data, plain);
    auto& w = *level.world;
    auto& lights = level.state.character_lights;
    Object* mesh = nullptr;
    for (auto* o : level.rt.linker.objects())
        if (!mesh && o && o->props && o->cls && apt::is_a(o, "MeshComponent") && !w.get_object(o, "LightEnvironment")) mesh = o;
    CHECK(mesh != nullptr);
    if (!mesh) return;
    write(mesh, "LightingChannels", ~0u);
    auto settings = CharacterLights::settings(w, mesh);
    CHECK_EQ(settings.radius, 0.f);
    (void)lights.sum(w, mesh, {}, settings, false);
    Object* lamp = nullptr;
    Vec3 at{};
    for (const auto& l : lights.lights())
        if (!lamp && l.kind == CharacterLights::Light::Kind::Point && !l.dynamic && !l.shadows && (l.plain & settings.channels) &&
            w.get_float(l.component, "Brightness") > 0 && w.get_bool(l.component, "bEnabled")) lamp = l.component, at = {l.at.x + 30, l.at.y, l.at.z};
    CHECK(lamp != nullptr);
    if (!lamp) return;
    const auto* bounds = apt::find_property(mesh->cls, "Bounds");
    const auto* radius = prop_struct_type(bounds)->find_prop(names().make("SphereRadius"));
    const float hundred = 100;
    std::memcpy(mesh->props + bounds->offset + radius->offset, &hundred, 4);
    settings = CharacterLights::settings(w, mesh);
    CHECK_EQ(settings.radius, 100.f);
    // Sums in a minute, and the light on its way: at 60 pictures a second, from a place 5 m and from one 25 m away.
    double t = 1;
    const auto sums = [&](float distance, bool visible) {
        const Object* who = lamp;
        const auto before = lights.counts.sums;
        for (int i = 0; i < 3600; ++i, t += 1/60.) {
            lights.look_from({at.x + distance, at.y, at.z});
            lights.tick(w, t);
            lights.look_from({at.x + distance, at.y, at.z});
            (void)lights.sample(w, who, mesh, at, t, visible);
        }
        return double(lights.counts.sums - before);
    };
    const double near = sums(100, true), middle = sums(500, true), far = sums(5000, true), out = sums(100, false), far_out = sums(5000, false);
    std::printf("    sums in a minute: %.0f near, %.0f at 5 m, %.0f far, %.0f and %.0f out of the picture\n", near, middle, far, out, far_out);
    CHECK(near > 180 && near < 215);
    CHECK(middle > 74 && middle < 86);
    CHECK(far > 18 && far < 23);
    CHECK(out > 13 && out < 18);
    CHECK(far_out >= 1 && far_out <= 3);
    // He walks up to the eye: the long wait ends at once.
    (void)sums(5000, true);
    const auto before = lights.counts.sums;
    for (int i = 0; i < 30; ++i, t += 1/60.) {
        lights.tick(w, t);
        lights.look_from({at.x + 100, at.y, at.z});
        (void)lights.sample(w, lamp, mesh, at, t, true);
    }
    CHECK(lights.counts.sums > before);
    // The lamp goes out: the light falls in a straight line, and is down before the sum after that one.
    write(lamp, "Brightness", 0.f);
    const auto goal = lights.sum(w, lamp, at, settings, false);
    std::vector<float> left;
    uint64_t seen = lights.counts.sums;
    int step = -1;
    for (int i = 0; i < 600; ++i, t += 1/60.) {
        lights.tick(w, t);
        lights.look_from({at.x + 500, at.y, at.z});
        const auto got = lights.sample(w, lamp, mesh, at, t, true).direct;
        if (step < 0 && lights.counts.sums != seen) step = 0, seen = lights.counts.sums;
        if (step >= 0 && lights.counts.sums == seen) left.push_back(away(got, goal));
        if (step >= 0 && lights.counts.sums != seen) break;
    }
    CHECK(left.size() > 30);
    if (left.size() <= 30) return;
    // The share of a tick is dt/(what is left after it): even steps, a shorter last one, and there a tick before it is due.
    const float down = 1e-4f*left.front();
    CHECK(left.front() > .01f && left.back() < down && left[left.size()-2] < down);
    for (size_t i = 0; left[i+1] > down; ++i) CHECK_NEAR(left[i]-left[i+1], left[1]-left[2], .02f*(left[1]-left[2]));
}

// Measured on the PC on the roofs of the Edge: the sum that a DynamicLightEnvironment keeps at +0x1fc, for a guard and
// for the arms of the player, each at the point of its own sum. The sun, the sky, one lamp of the level and the bounce.
TEST(character_light_on_the_roof_is_that_of_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::vector<std::string> maps{"Edge_Ext_Lgts", "Edge_Pt2"};
    for (const auto& map : maps)
        if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + map + ".upk")) {
            amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", map.c_str());
            return;
        }
    struct Row { const char* name; Vec3 at; float bounce; float sum[3][9]; };
    const Row rows[] = {
        {"guard", {-9110.79f, -2011.53f, 7262.73f}, 0.2f,
         {{1.0701f, -0.3390f, 0.3805f, 0.5295f, -0.4903f, 0.5471f, 0.0743f, -0.5500f, 0.1591f},
          {1.1088f, -0.3229f, 0.3631f, 0.5468f, -0.4680f, 0.5221f, 0.0706f, -0.5244f, 0.1525f},
          {1.0956f, -0.3061f, 0.3347f, 0.5471f, -0.4312f, 0.4813f, 0.0689f, -0.4898f, 0.1317f}}},
        {"arms, far from the lamp", {-9283.12f, -2004.43f, 7291.19f}, 0.1f,
         {{0.9458f, -0.4303f, 0.4309f, 0.5686f, -0.5565f, 0.6200f, 0.0981f, -0.6738f, 0.1341f},
          {0.9810f, -0.4067f, 0.4078f, 0.5929f, -0.5266f, 0.5867f, 0.0926f, -0.6374f, 0.1274f},
          {0.9783f, -0.3753f, 0.3700f, 0.5981f, -0.4775f, 0.5323f, 0.0876f, -0.5813f, 0.1087f}}},
        {"arms, near the lamp", {-8985.39f, -2069.36f, 7268.03f}, 0.1f,
         {{1.0081f, -0.3564f, 0.4508f, 0.6168f, -0.5165f, 0.6382f, 0.0859f, -0.5792f, 0.2007f},
          {1.0398f, -0.3362f, 0.4267f, 0.6389f, -0.4884f, 0.6040f, 0.0809f, -0.5470f, 0.1910f},
          {1.0224f, -0.3192f, 0.3850f, 0.6346f, -0.4471f, 0.5460f, 0.0783f, -0.5096f, 0.1592f}}},
    };
    Level level(maps, data, plain);
    auto& w = *level.world;
    auto& lights = level.state.character_lights;
    Object* mesh = nullptr;
    for (auto* o : level.rt.linker.objects())
        if (!mesh && o && o->props && o->cls && apt::is_a(o, "MeshComponent") && !w.get_object(o, "LightEnvironment")) mesh = o;
    CHECK(mesh != nullptr);
    if (!mesh) return;
    write(mesh, "LightingChannels", 9u);
    for (const auto& row : rows) {
        auto settings = CharacterLights::settings(w, mesh);
        settings.environment = true;
        settings.bounce = 0;
        LightSphere all = lights.sum(w, mesh, row.at, settings, false), pc;
        all.add(lights.sum(w, mesh, row.at, settings, true));
        all.bounce(row.bounce);
        for (int k = 0; k < 3; ++k) std::copy_n(row.sum[k], 9, pc.c[k]);
        const auto lamp = all.main_lamp(nullptr), wanted = pc.main_lamp(nullptr);
        std::printf("    %s: at most %.4f from the PC, lamp %.3f of it\n", row.name, double(away(all, pc)), double(lamp.color[1]/wanted.color[1]));
        CHECK(away(all, pc) < .001f);
        CHECK(dot(lamp.towards, wanted.towards) > .99999f);
        for (int k = 0; k < 3; ++k) CHECK_NEAR(lamp.color[k]/wanted.color[k], 1.f, .001f);
    }
}

// Whatever is in the way of the sun is found at any distance, with one ray in a tick.
TEST(character_light_finds_what_is_in_the_way) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string map = "Edge_Ext_Lgts";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + map + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", map.c_str());
        return;
    }
    Level level({map}, data, plain);
    auto& w = *level.world;
    auto& lights = level.state.character_lights;
    Object* mesh = nullptr;
    for (auto* o : level.rt.linker.objects())
        if (!mesh && o && o->props && o->cls && apt::is_a(o, "MeshComponent") && !w.get_object(o, "LightEnvironment")) mesh = o;
    CHECK(mesh != nullptr);
    write(mesh, "LightingChannels", ~0u);
    const auto settings = CharacterLights::settings(w, mesh);
    Ball ball;
    InTheWorld here(&ball);
    const Vec3 at{-8938, -2012, 7238};
    const Object* who = mesh;
    (void)lights.sum(w, who, at, settings, false);
    const CharacterLights::Light* sun = nullptr;
    int shadows = 0;
    for (const auto& l : lights.lights()) {
        if (!l.shadows || !(l.plain & settings.channels)) continue;
        const Vec3 d{l.at.x-at.x, l.at.y-at.y, l.at.z-at.z};
        if (l.kind == CharacterLights::Light::Kind::Directional) sun = &l;
        else if (dot(d, d) >= l.radius*l.radius) continue;
        ++shadows;
    }
    CHECK(sun != nullptr);
    CHECK_EQ(shadows, 1);
    if (!sun) return;
    const Vec3 up{-sun->direction.x, -sun->direction.y, -sun->direction.z};
    const auto away_at = [&](float d) { return Vec3{at.x + up.x*d, at.y + up.y*d, at.z + up.z*d}; };
    double t = 1;
    const auto play = [&](int ticks) {
        size_t most = 0;
        LightSphere last;
        for (int i = 0; i < ticks; ++i, t += 1/30.) {
            const size_t before = ball.asked.size();
            lights.tick(w, t);
            last = lights.sample(w, who, mesh, at, t).direct;
            if (i) most = std::max(most, ball.asked.size() - before);
        }
        CHECK(most <= 1);  // the sun stands
        return last;
    };
    const auto open = [&] { ball.radius = 0; return lights.sum(w, who, at, settings, false); }();
    (void)play(5);
    // Free: each ray goes from the body to the far end.
    ball.asked.clear();
    (void)play(90);
    CHECK(!ball.asked.empty());
    for (const auto& [a, b] : ball.asked) {
        CHECK(std::abs(dot({a.x-at.x, a.y-at.y, a.z-at.z}, up)) < .1f);
        CHECK(dot({b.x-at.x, b.y-at.y, b.z-at.z}, up) > 99999.f);
    }
    CHECK(away(play(1), open) < 1e-5f);
    // A thing at any distance, one after the other, and gone in between.
    for (const float d : {60.f, 1000.f, 1490.f, 1510.f, 4000.f, 5990.f, 6010.f, 15000.f, 30000.f, 90000.f, 800.f}) {
        ball.at = away_at(d), ball.radius = 40;
        const auto dark = lights.sum(w, who, at, settings, false);
        CHECK(away(dark, open) > .1f);
        CHECK(away(play(90), dark) < 1e-5f);
        ball.radius = 0;
        CHECK(away(play(90), open) < 1e-5f);
    }
    // Out of the picture for ten seconds, back at the same place: his light is there without a whole sum in one tick.
    const auto late = lights.counts.late;
    t += 10;
    ball.asked.clear();
    CHECK(away(play(1), open) < 1e-5f);
    CHECK(ball.asked.size() <= 1);
    CHECK_EQ(lights.counts.late, late);
    // Back at another place: he is as new, and has the light of there at once.
    t += 10;
    ball.at = away_at(500), ball.radius = 40;
    lights.tick(w, t);
    const Vec3 there{at.x + 900, at.y, at.z};
    const auto got = lights.sample(w, who, mesh, there, t).direct;
    CHECK_EQ(lights.counts.late, late + 1);
    CHECK(away(got, lights.sum(w, who, there, settings, false)) < 1e-5f);
}

namespace {
// What tex_char_v.cg makes of a corner, times the scale of the fragment program.
void shown(const VertexShade& v, const Vec3& n, float out[3]) {
    const float x = std::max(dot(n, {v.direction[0], v.direction[1], v.direction[2]}), v.direction[3]);
    const float h = dot(n, {v.up[0], v.up[1], v.up[2]});
    for (int k = 0; k < 3; ++k) {
        const float c = v.ambient[k] + v.lamp[k]*x + v.ground[k]*std::clamp(v.up[3]-h, 0.f, 1.f) + v.sky[k]*std::clamp(v.up[3]+h, 0.f, 1.f);
        CHECK(c >= -1e-6f && c <= 1 + 1e-6f);
        out[k] = c*v.scale;
    }
}
}  // namespace

TEST(character_light_adds_the_second_light_of_a_surface) {
    std::mt19937 random(11);
    std::uniform_real_distribution<float> any(-1, 1), some(0, 1);
    const MeSecondLight kinds[] = {{.4f, 3, -.3f, .85f}, {.4f, 3, -.5f, .85f}, {.4f, 2.25f, -1, .35f}, {.15f, 3, 0, .5f}, {}, {.7f, 1, 0, 0}};
    for (int i = 0; i < 6000; ++i) {
        const auto& kind = kinds[i % 6];
        const auto back = vita::second_light(vita::second_light_flags(kind));
        CHECK_NEAR(back.edge, kind.share ? kind.edge : 0, 1e-6f);
        CHECK_NEAR(back.share, kind.share, 1e-6f);
        CHECK_NEAR(back.down, kind.share ? kind.down : 0, 1e-6f);
        CHECK_NEAR(back.up, kind.share ? kind.up : 0, 1e-6f);
        CharacterShade s;
        s.direction = unit(any(random), any(random), any(random) + 1.01f);
        s.up = i % 2 ? Vec3{0, 0, 1} : unit(any(random), any(random), any(random) + 1.01f);
        for (int k = 0; k < 3; ++k) s.ambient[k] = some(random), s.lamp[k] = 2*some(random), s.second[k] = some(random);
        const Vec3 n = unit(any(random), any(random), any(random) + .001f);
        float with[3], without[3];
        shown(vertex_shade(s, back), n, with);
        shown(vertex_shade(s), n, without);
        const float grey = .3f*s.second[0] + .59f*s.second[1] + .11f*s.second[2], z = dot(n, s.up);
        for (int k = 0; k < 3; ++k) {
            const auto desat = [&](float part) { return std::max(0.f, s.second[k] + part*(grey - s.second[k])); };
            const float want = kind.share ? std::clamp(kind.edge-z, 0.f, 1.f)*desat(kind.down) + kind.share*std::clamp(kind.edge+z, 0.f, 1.f)*desat(kind.up) : 0;
            CHECK_NEAR(with[k] - without[k], want, 2e-5f);
        }
    }
    CHECK_EQ(vita::second_light_flags({.41f, 3, 0, 0}), 0u);  // does not fit in the row
    for (uint32_t other : {vita::kMeLoiGlow, vita::kMeLoiTint, vita::kAliceTwoSided}) CHECK_EQ(vita::second_light(other | 0xffffff00u).share, 0.f);
    // The row finds its material by the name, and the red of a weapon keeps away from it.
    const uint32_t row = vita::second_light_flags(kinds[0]), red = vita::kMeLoiTint | 255u << 8;
    std::vector<vita::AliceMaterial> rows = {{0, red, "cloth"}, {1, 0, "eyes"}, {-1, row, "cloth"}, {2, vita::kMeLoiGlow, "eyes"}};
    vita::join_second_lights(rows);
    CHECK_EQ(rows[0].second, row);
    CHECK_EQ(rows[1].second, 0u);
    CHECK_EQ(vita::loi_glow_row(rows, 0), -1);
    CHECK_EQ(vita::loi_glow_row(rows, 1), 3);
}

TEST(character_light_reads_the_second_light_of_the_materials) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/TdGame.upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with TdGame");
        return;
    }
    Level level({"Subway_Train_Spt"}, data, plain);
    // The numbers of the graphs, read node by node in the packages.
    const std::map<std::string, std::array<float, 4>> want = {
        {"CH_TKY_Cop_Patrol.MI_TKY_Cop_Patrol_PK", {.4f, 3, -.3f, .85f}}, {"CH_TKY_Cop_SWAT.MI_TKY_Cop_SWAT_SH", {.4f, 3, -.3f, .85f}},
        {"CH_TKY_Crim_Fixer_1P.MI_Female_Arm_Skinn", {.4f, 3, -.5f, .85f}}, {"CH_TKY_Crim_Fixer_1P.MI_SHtest", {.4f, 2.25f, -1, .35f}},
        {"CH_TKY_Cop_Patrol.MI_TKY_Cop_Patrol_Eyes", {.15f, 3, 0, .5f}}, {"CH_Materials.M_Generic_Diff_Spec_Norm", {}}, {"CH_Materials.M_Eyes", {}}};
    size_t found = 0, all = 0, lit = 0;
    for (auto* o : level.rt.linker.objects()) {
        if (!o || !o->cls || !o->props || !apt::is_a(o, "MaterialInterface")) continue;
        // A material without this light, one with a black emission too, gives four plain zeros.
        const auto any = me_second_light(o);
        const bool has = any.share > 0;
        ++all, lit += has;
        for (const float x : {any.edge, any.share, any.down, any.up}) CHECK(has ? std::isfinite(x) : x == 0);
        if (has) CHECK(vita::second_light_flags(any) != 0);
        const auto row = want.find(o->path());
        if (row == want.end()) continue;
        ++found;
        const auto l = me_second_light(o);
        const float got[4] = {l.edge, l.share, l.down, l.up};
        for (int k = 0; k < 4; ++k) CHECK_NEAR(got[k], row->second[k], 2e-4f);
        CHECK((vita::second_light_flags(l) != 0) == (row->second[1] > 0));
    }
    std::printf("    %zu materials, %zu with a second light\n", all, lit);
    CHECK_EQ(found, want.size());
    CHECK(lit >= 11 && all > 100);
}

TEST(character_light_floor_can_be_a_mover) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::vector<std::string> maps{"Escape_Off_Spt", "Escape_Off_Art", "Escape_Off", "Escape_Off_LW"};
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + maps.front() + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", maps.front().c_str());
        return;
    }
    struct Flat final : CollisionWorld {
        float z = 0;
        CollisionStats none{};
        bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override { return false; }
        bool line_trace(const Vec3& a, const Vec3& b, const Vec3&, SweepHit* hit, const Object*, float, bool, SweepContact, const LineTraceQuery*) override {
            if (a.z < z || b.z > z) return false;
            hit->time = (a.z - z)/(a.z - b.z), hit->normal = {0, 0, 1};
            return true;
        }
        const CollisionStats& stats() const override { return none; }
    } flat;
    Level level(maps, data, plain);
    auto& w = *level.world;
    auto& lights = level.state.character_lights;
    InTheWorld here(&flat);
    Object *mesh = nullptr, *cylinder = nullptr, *lift = nullptr, *who = nullptr;
    for (auto* o : level.rt.linker.objects()) {
        if (!o || !o->props || !o->cls) continue;
        if (!mesh && apt::is_a(o, "MeshComponent") && !w.get_object(o, "LightEnvironment")) mesh = o;
        if (!cylinder && apt::is_a(o, "CylinderComponent")) cylinder = o;
    }
    for (auto* actor : w.actors()) {
        if (!lift && apt::is_a(actor, "InterpActor")) lift = actor;
        else if (!who && !apt::is_a(actor, "InterpActor")) who = actor;
    }
    CHECK(mesh && cylinder && lift && who);
    if (!mesh || !cylinder || !lift || !who) return;
    // The meshes are not loaded, so the lift gets a cylinder: its top is at z = 140.
    w.set_object(lift, "CollisionComponent", cylinder);
    w.set_vec(lift, "Location", {1000, 2000, 100});
    w.set_bool(lift, "bCollideActors", true);
    write(cylinder, "CollisionRadius", 50.f), write(cylinder, "CollisionHeight", 40.f);
    for (const char* flag : {"CollideActors", "BlockActors", "BlockZeroExtent"}) w.set_bool(cylinder, flag, true);
    double t = 1;
    const auto floor_at = [&](float level_z) {
        flat.z = level_z;
        (void)lights.sample(w, who, mesh, {1000, 2000, 200}, t);
        lights.ask_floor(who, {1010, 2000, 200}, 200);
        for (int i = 0; i < 3; ++i) lights.tick(w, t += 1/60.);
        const auto& floor = lights.known(who)->floor;
        CHECK(floor.found && floor.plane[2] > .999f);
        return floor.plane[3];
    };
    // A ray at an actor ends a thousandth of its length too early.
    CHECK_NEAR(floor_at(60), 140.f, .3f);   // the lift stands on the level
    CHECK_NEAR(floor_at(170), 170.f, .3f);  // and here below it
    CHECK_NEAR(floor_at(-900), 140.f, .3f);  // no level in reach
    w.set_vec(lift, "Location", {1000, 2000, 90});
    CHECK_NEAR(floor_at(60), 130.f, .3f);
}
