#include "core/me_force_field.h"
#include "core/particle_cylinder.h"
#include "core/particle_visual.h"
#include "vita/skin_workers.h"
#include "test.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

using namespace amr;
using namespace amr::particles;

namespace {
Distribution scalar(float f) {
    Distribution d;
    d.source = Distribution::Source::Constant;
    d.a.x = f;
    return d;
}
Distribution vector(float x, float y, float z) {
    Distribution d = scalar(x);
    d.vector = true;
    d.a = {x,y,z};
    return d;
}
Distribution table(float first, float last) {
    Distribution d;
    d.source = Distribution::Source::Table;
    d.lookup = {first,last,first,last};
    d.op = 1;
    d.chunk = 1;
    d.time_scale = 1;
    return d;
}
Module op(Kind kind, Distribution a, Distribution b = {}, Distribution c = {}) {
    Module m;
    m.kind = kind;
    m.value = std::move(a);
    m.extra = std::move(b);
    m.third = std::move(c);
    return m;
}
std::shared_ptr<Program> effect(unsigned count = 1) {
    auto p = std::make_shared<Program>();
    p->path = "Fixture.Effect";
    Slot& slot = p->slots.emplace_back();
    slot.present = true;
    slot.visual_name = "source";
    auto& l = slot.lods.emplace_back();
    l.enabled = l.local = l.has_spawn = true;
    l.duration = 4;
    l.bursts.push_back({0,int32_t(count),-1});
    l.modules = {op(Kind::Lifetime,scalar(2)),op(Kind::Size,vector(4,8,1))};
    l.visual = std::make_shared<VisualLod>();
    l.visual->material = {"fixture","fixture.vtex"};
    return p;
}
VisualCommand command(VisualAction action, unsigned id = 1, unsigned generation = 1) {
    VisualCommand c{};
    c.action = action;
    c.component = id;
    c.generation = generation;
    return c;
}
VisualCommand start(std::shared_ptr<const Program> p, unsigned id = 1, unsigned generation = 1) {
    auto c = command(VisualAction::Activate,id,generation);
    c.program = std::move(p);
    return c;
}
VisualCommand step(float dt = .25f, unsigned id = 1, unsigned generation = 1) {
    auto c = command(VisualAction::Step,id,generation);
    c.dt = dt;
    c.pose.origin.x = 40;
    return c;
}
VisualSimulator::Sample sample(VisualSimulator& sim, unsigned id = 1, size_t slot = 0, size_t i = 0) {
    VisualSimulator::Sample p{};
    CHECK(sim.sample(id,slot,i,&p));
    return p;
}
} // namespace

// Compare with the wide offsets and floor of the original lookup, including
// the seed after each call. The header pair is never an interpolation key.
TEST(particle_table_fraction_offsets_and_draws) {
    const float inf = std::numeric_limits<float>::infinity();
    const float times[] = {-inf, -1, -0.f, 0.f, std::numeric_limits<float>::denorm_min(),
        .375f, std::nextafter(1.f,0.f), 1, std::nextafter(1.f,2.f), 1.75f, 2, 3,
        0x1.fffffep23f, 0x1p24f, 0x1.000002p24f, 4294967040.f, 0x1p32f, inf,
        std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::signaling_NaN()};
    for (unsigned width : {1u,3u}) for (unsigned op : {1u,2u,3u}) for (bool padded : {false,true}) {
        Distribution d;
        d.source = Distribution::Source::Table;
        d.vector = width == 3;
        d.visual_table = true;
        d.op = uint8_t(op);
        d.chunk = uint8_t(padded ? 255 : width*(op == 1 ? 1 : 2));
        d.time_scale = 1;
        d.lookup = {-100,100};
        for (int row = 0; row < 3; ++row)
            for (int j = 0; j < d.chunk; ++j)
                d.lookup.push_back(float((row*31+j*7)%29-14)*.3f);
        for (uint32_t seed : {0x8db7f381u,0x027f950au,0xfedcb987u}) for (float time : times) {
            Random actual{seed}, ref{seed};
            const Vec3 v = d.value(time,actual,{});
            const float t = time < 0 ? 0.f : time;
            const float alpha = t - std::floor(t);
            const uint64_t index = t < 4294967040.f ? uint32_t(t) : 0xffffff00u;
            const unsigned base = op == 3 && ref.draw() > .5f ? width : 0;
            const auto key = [&](uint64_t row, unsigned axis) {
                return d.lookup[2 + size_t(row > 2 ? 2 : row)*d.chunk + axis];
            };
            const auto at = [&](unsigned axis) {
                const float a = key(index,axis);
                return a + (key(index+1,axis)-a)*alpha;
            };
            float expected[3]{};
            for (unsigned i = 0; i < width; ++i) {
                expected[i] = at(base+i);
                if (op == 2) expected[i] += (at(width+i)-expected[i])*ref.draw();
            }
            const float got[] = {v.x,v.y,v.z};
            CHECK(std::memcmp(got,expected,sizeof got) == 0);
            CHECK_EQ(actual.seed,ref.seed);
        }
    }
}

TEST(particle_table_empty_kill_and_respawn) {
    VisualSimulator sim;
    sim.advance({});
    CHECK_EQ(sim.stats().live,0u);
    auto p = effect(1000000);
    auto& l = p->slots[0].lods[0];
    l.duration = 0;
    l.modules[0].value = table(0,0);
    l.modules.push_back(op(Kind::ColorLife,vector(1,1,1),table(.25f,.75f)));
    sim.advance({start(p),step()});
    CHECK_EQ(sim.stats().live,VisualSimulator::budget);
    CHECK_EQ(sample(sim).lifetime,0.f);
    CHECK_EQ(sample(sim).alpha,.25f);
    sim.advance({command(VisualAction::Kill),step()});
    CHECK_EQ(sim.stats().live,0u);
    auto other = effect();
    auto& next = other->slots[0].lods[0];
    next.duration = std::numeric_limits<float>::infinity();
    Distribution curve;
    curve.source = Distribution::Source::ConstantCurve;
    Random rng{};
    CHECK_EQ(curve.scalar(.25f,rng,{}),0.f);
    curve.curve[0] = {{0,2},{0,3}};
    next.modules[0].value = curve;
    sim.advance({start(other,1,2),step(.25f,1,2)});
    CHECK_EQ(sim.stats().live,1u);
    CHECK_EQ(sample(sim).lifetime,3.f);
}

// A sprite that nobody can see costs the console the same as any other. MEASURED prices: rule-particle-unseen-is-left-out.md.
TEST(particle_visual_what_nobody_can_see_is_not_drawn) {
    const auto drawn = [](float alpha, float light, bool add, float size, bool all) {
        auto p = effect();
        auto& l = p->slots[0].lods[0];
        l.modules = {op(Kind::Lifetime,scalar(2)),op(Kind::Color,vector(light,light,light),scalar(alpha)),
                     op(Kind::Size,vector(size,size,size))};
        auto look = std::make_shared<Look>();
        look->add = add;
        look->picture = {1,1,1};
        l.visual->material.look = std::move(look);
        VisualSimulator s;
        s.advance({start(p),step()});
        VisualView view;
        view.camera.origin = {-500,0,0};
        VisualFrame frame;
        draw_unseen = all;
        s.build(view,frame);
        draw_unseen = false;
        CHECK_EQ(frame.unseen,frame.vertices.empty() ? 1u : 0u);
        CHECK((frame.pixels > 0) == !frame.vertices.empty());
        return !frame.vertices.empty();
    };
    CHECK(drawn(.02f,1,false,40,false));
    CHECK(!drawn(.005f,1,false,40,false));  // changes a colour by 1.3 of 255
    CHECK(drawn(.005f,1,false,40,true));
    CHECK(drawn(.005f,20,false,40,false));  // so bright that it shows
    CHECK(!drawn(1,1,false,.2f,false));     // smaller than half a pixel
    CHECK(drawn(1,1,false,4,false));
    CHECK(!drawn(1,0,true,40,false));       // light of nothing, added
    CHECK(drawn(1,0,false,40,false));       // black smoke
}

// Value 1 of particles.flag: smoke that fills the picture costs the console too much at full size, sparks and flashes do not.
TEST(particle_visual_large_smoke_thins_out_and_light_stays) {
    const auto alpha = [](float size, bool add, float limit) {
        auto p = effect();
        auto& l = p->slots[0].lods[0];
        l.modules = {op(Kind::Lifetime,scalar(2)),op(Kind::Color,vector(1,1,1),scalar(1)),op(Kind::Size,vector(size,size,size))};
        auto look = std::make_shared<Look>();
        look->add = add;
        look->picture = {1,1,1};
        l.visual->material.look = std::move(look);
        VisualSimulator s;
        s.advance({start(p),step()});
        VisualView view;  // the picture is 1,080 units high at the distance of the sprite
        view.camera.origin = {-500,0,0};
        VisualFrame frame;
        cover_limit = limit;
        s.build(view,frame);
        cover_limit = 0;
        CHECK_EQ(frame.too_large,frame.vertices.empty() ? 1u : 0u);
        return frame.vertices.empty() ? 0 : int(frame.vertices[0].rgba[3]);
    };
    CHECK_EQ(alpha(800,false,0),255);     // 2: all is drawn
    CHECK_EQ(alpha(800,false,.25f),0);
    CHECK_EQ(alpha(100,false,.25f),255);  // under half the limit nothing changes
    CHECK_EQ(alpha(270,false,.25f),0);
    CHECK_NEAR(alpha(202.5f,false,.25f),128,1);
    CHECK_EQ(alpha(800,true,.25f),255);   // added light
}

// Independent fixtures for Required and Spawn. Two-loop delay, fractional
// rates, a burst CountLow endpoint, local-space transform and disabled LOD.
TEST(particle_visual_required_spawn_lifetime) {
    auto p = effect(2);
    auto& l = p->slots[0].lods[0];
    l.duration = 1;
    l.delay = .5f;
    l.delay_first = true;
    l.loops = 2;
    l.rate = scalar(2);
    l.rate_scale = scalar(.5f);
    l.bursts[0].low = 2;
    l.modules.push_back(op(Kind::Lifetime,scalar(2)));
    p->slots[0].lods.push_back(Lod{});
    VisualSimulator s;
    s.advance({start(p),step()});
    CHECK_EQ(s.stats().live,0u);
    s.advance({step()});
    CHECK_EQ(s.stats().live,2u);
    CHECK_NEAR(sample(s).lifetime,4,1e-6);
    s.advance({step(),step(),step()});
    CHECK_EQ(s.stats().live,3u);
    s.advance({step()});
    CHECK_EQ(s.stats().live,5u);
    auto lod = step();
    lod.lod = 1;
    s.advance({lod});
    CHECK_EQ(s.stats().live,0u);
}

TEST(particle_visual_location_velocity_acceleration) {
    auto p = effect();
    auto& l = p->slots[0].lods[0];
    auto& mods = l.modules;
    mods.push_back(op(Kind::Location,vector(3,4,0)));
    mods.push_back(op(Kind::Velocity,vector(2,0,0),scalar(5)));
    mods.push_back(op(Kind::Acceleration,vector(4,0,0)));
    mods.push_back(op(Kind::AccelerationOverLife,vector(0,8,0)));
    mods.push_back(op(Kind::VelocityOverLife,vector(2,.5f,1)));
    VisualSimulator s;
    s.advance({start(p),step()});
    const auto a = sample(s);
    // Initial radial velocity (3,4,0) plus (2,0,0). Accelerations add
    // (1,2,0), then relative velocity scaling yields (12,3,0).
    CHECK_NEAR(a.velocity.x,12,1e-5);
    CHECK_NEAR(a.velocity.y,3,1e-5);
    CHECK_NEAR(a.position.x,6,1e-5);
    CHECK_NEAR(a.position.y,4.75,1e-5);
    s.advance({step()});
    const auto b = sample(s);
    CHECK_NEAR(b.velocity.x,14,1e-5);
    CHECK_NEAR(b.velocity.y,4,1e-5);
}

TEST(particle_visual_primitive_and_emitter_location) {
    auto p = effect();
    auto sphere = op(Kind::Sphere,vector(2,0,0),scalar(3),scalar(2));
    sphere.axes = 1u; // +X only
    sphere.flag1 = sphere.flag2 = true;
    p->slots[0].lods[0].modules.push_back(sphere);
    p->slots.push_back(effect()->slots[0]);
    auto sibling = op(Kind::Sibling,{});
    sibling.mode = 1;
    sibling.flag1 = true;
    sibling.scale = .5f;
    sibling.visual = std::make_shared<VisualModule>();
    sibling.visual->source_key = "source";
    p->slots[1].visual_name = "destination";
    p->slots[1].lods[0].modules.push_back(sibling);
    auto cylinder = op(Kind::Cylinder,vector(0,3,0),scalar(4),scalar(7));
    cylinder.mode = 2;
    cylinder.axes = 4; // +Y only, axial axis locked to zero
    cylinder.flag1 = cylinder.flag2 = cylinder.flag3 = true;
    cylinder.visual = std::make_shared<VisualModule>();
    cylinder.visual->cylinder_velocity = scalar(.5f);
    p->slots.push_back(effect()->slots[0]);
    p->slots[2].lods[0].modules.push_back(cylinder);
    VisualSimulator s;
    s.advance({start(p),step()});
    const auto a = sample(s);
    CHECK_NEAR(a.position.x,6.5,1e-5);
    CHECK_NEAR(a.velocity.x,6,1e-5);
    const auto b = sample(s,1,1);
    CHECK_NEAR(b.position.x,7.25,1e-5);
    CHECK_NEAR(b.velocity.x,3,1e-5);
    const auto c = sample(s,1,2);
    CHECK_NEAR(c.position.y,7.5,1e-5);
    CHECK_NEAR(c.position.z,0,1e-5);
}

// PC 0x00d71e80: in turn, from the second particle of the source on.
TEST(particle_visual_emitter_location_in_turn_starts_at_the_second) {
    auto p = effect(3);
    auto sphere = op(Kind::Sphere,vector(0,0,0),scalar(30),scalar(0));
    sphere.axes = 63;
    p->slots[0].lods[0].modules.push_back(sphere);
    p->slots.push_back(effect(3)->slots[0]);
    auto sibling = op(Kind::Sibling,{});
    sibling.mode = 1;
    sibling.visual = std::make_shared<VisualModule>();
    sibling.visual->source_key = "source";
    p->slots[1].visual_name = "destination";
    p->slots[1].lods[0].modules.push_back(sibling);
    VisualSimulator s;
    s.advance({start(p),step()});
    CHECK(std::fabs(sample(s,1,0,0).position.x-sample(s,1,0,1).position.x) > .01f);
    for (size_t i = 0; i < 3; ++i) CHECK_NEAR(sample(s,1,1,i).position.x,sample(s,1,0,(i+1)%3).position.x,1e-4);
}

// PC 0x00d6b830: a direction is drawn once. In the corners of the square, 1 - pi/4 of them, it is longer than one, and the
// particle is born on the rim. An axis that is not used takes a number too.
TEST(particle_visual_cylinder_birth_draws_once) {
    auto p = effect(1000);  // one emitter keeps fewer than 2,000
    auto cylinder = op(Kind::Cylinder,vector(0,0,0),scalar(10),scalar(4));
    cylinder.mode = 2;
    cylinder.axes = 63;
    p->slots[0].lods[0].modules.push_back(cylinder);
    VisualSimulator s;
    s.advance({start(p),step()});
    int rim = 0;
    for (size_t i = 0; i < 1000; ++i) {
        const Vec3 at = sample(s,1,0,i).position;
        rim += std::hypot(at.x,at.y) > 9.999f;
    }
    CHECK(rim > 163 && rim < 267);  // 215 of 1000 are expected, 13 is one standard deviation
    Random a{7}, b{7};
    const Vec3 none = primitive_direction(0,a);
    CHECK(none.x == 0 && none.y == 0 && none.z == 0);
    for (int i = 0; i < 3; ++i) b.draw();
    CHECK(a.seed == b.seed);
}

// PC 0x00d6f746: the curve multiplies the speed axis by axis in the space of the speed. The effect is turned by a quarter here.
TEST(particle_visual_speed_curve_does_not_turn_with_the_effect) {
    auto p = effect();
    auto& l = p->slots[0].lods[0];
    l.local = false;
    l.modules.push_back(op(Kind::Velocity,vector(8,0,2)));
    l.modules.push_back(op(Kind::VelocityOverLife,vector(3,.5f,1)));
    auto at = step();
    at.pose.axes[0] = {0,1,0};
    at.pose.axes[1] = {-1,0,0};
    VisualSimulator s;
    s.advance({start(p),at});
    CHECK_NEAR(sample(s).velocity.x,0,1e-5);
    CHECK_NEAR(sample(s).velocity.y,4,1e-5);
    CHECK_NEAR(sample(s).velocity.z,2,1e-5);
}

TEST(particle_visual_size_by_speed_and_rate_by_life) {
    auto p = effect();
    auto& mods = p->slots[0].lods[0].modules;
    mods.push_back(op(Kind::Velocity,vector(3,4,0)));
    auto speed = op(Kind::SizeSpeed,vector(.1f,.2f,.3f));
    speed.flag1 = speed.flag3 = true;
    mods.push_back(speed);
    mods.push_back(op(Kind::RotationRate,scalar(.5f)));
    mods.push_back(op(Kind::RotationRateLife,scalar(2)));
    VisualSimulator s;
    s.advance({start(p),step()});
    s.advance({step()});
    const auto a = sample(s);  // each tick starts again from the size and the rate of the birth
    CHECK_NEAR(a.size.x,2,1e-5);
    CHECK_NEAR(a.size.y,8,1e-5);
    CHECK_NEAR(a.size.z,1.5,1e-5);
    CHECK_NEAR(a.rotation_rate,6.2831853,1e-5);
    CHECK_NEAR(a.rotation,3.14159265,1e-5);

    p = effect();
    auto& l = p->slots[0].lods[0];
    l.mesh = true;
    l.visual->mesh_triangles.resize(3);
    l.modules.push_back(op(Kind::MeshRotationRate,vector(0,0,1)));
    l.modules.push_back(op(Kind::MeshRotationRateLife,vector(1,1,2)));
    VisualSimulator pieces;
    pieces.advance({start(p),step()});
    CHECK_NEAR(sample(pieces).mesh_rotation.z,1,1e-6);  // birth and tick: twice in the first tick, PC 0x01096b30
    pieces.advance({step()});
    CHECK_NEAR(sample(pieces).mesh_rotation.z,1.5,1e-6);
}

TEST(particle_visual_kill_box) {
    for (const bool inside : {true,false}) for (const float x : {10.f,30.f}) {
        auto p = effect();
        auto& l = p->slots[0].lods[0];
        l.local = false;
        l.modules.push_back(op(Kind::Location,vector(x,0,0)));
        auto kill = op(Kind::KillBox,vector(-20,-20,-20),vector(20,20,20));  // it moves with the effect
        kill.flag1 = inside;
        l.modules.push_back(kill);
        VisualSimulator s;
        s.advance({start(p),step()});
        CHECK_EQ(s.stats().live, inside == (x < 20) ? 0u : 1u);
    }
}

TEST(particle_visual_color_size_rotation) {
    const auto p = effect();
    auto& mods = p->slots[0].lods[0].modules;
    mods.push_back(op(Kind::Color,vector(.2f,.4f,.6f),scalar(.8f)));
    mods.push_back(op(Kind::ColorScale,vector(.5f,1,2),scalar(.25f)));
    auto multiply = op(Kind::SizeLife,vector(2,3,9));
    multiply.flag1 = multiply.flag2 = true;
    mods.push_back(multiply);
    mods.push_back(op(Kind::Rotation,scalar(.25f)));
    mods.push_back(op(Kind::RotationRate,scalar(.5f)));
    VisualSimulator s;
    s.advance({start(p),step()});
    auto a = sample(s);
    CHECK_NEAR(a.color.x,.1,1e-6);
    CHECK_NEAR(a.color.z,1.2,1e-6);
    CHECK_NEAR(a.alpha,.2,1e-6);
    CHECK_NEAR(a.size.x,8,1e-6);
    CHECK_NEAR(a.size.y,24,1e-6);
    CHECK_NEAR(a.size.z,1,1e-6);
    CHECK_NEAR(a.rotation,2.35619449,1e-6);
    CHECK_NEAR(a.rotation_rate,3.14159265,1e-6);

    const auto q = effect();
    auto& more = q->slots[0].lods[0].modules;
    more.push_back(op(Kind::SizeScale,vector(.5f,3,1)));
    auto time = op(Kind::SizeTime,table(1,5));
    time.value.vector = true;
    time.value.lookup = {1,5,1,1,1,5,3,3};
    time.value.chunk = 3;
    time.flag1 = true;
    more.push_back(time);
    more.push_back(op(Kind::ColorLife,vector(.1f,.2f,.3f),table(1,0)));
    s.advance({start(q,1,2),step(.25f,1,2)});
    a = sample(s);
    CHECK_NEAR(a.size.x,4,1e-6);
    CHECK_NEAR(a.size.y,24,1e-6);
    CHECK_NEAR(a.color.z,.3,1e-6);
    CHECK_NEAR(a.alpha,.875,1e-6);
}

TEST(particle_visual_height_point_and_dynamic) {
    auto p = effect();
    auto& mods = p->slots[0].lods[0].modules;
    mods.push_back(op(Kind::Location,vector(0,0,4)));
    auto height = op(Kind::KillHeight,scalar(4));
    height.flag1 = height.flag2 = true;
    mods.push_back(height);
    auto point = op(Kind::AttractorPoint,vector(3,0,4),scalar(5/std::sqrt(3.f)),table(0,10));
    point.flag3 = true;
    mods.push_back(point);
    auto dynamic = op(Kind::Dynamic,{});
    dynamic.visual = std::make_shared<VisualModule>();
    dynamic.visual->dynamic.push_back({scalar(2),1,false,false,true});
    dynamic.visual->dynamic.push_back({scalar(.4f),0,false,true,false});
    mods.push_back(dynamic);
    VisualSimulator s;
    s.advance({start(p),step()});
    const auto a = sample(s);
    CHECK_NEAR(a.position.z,4,1e-6);
    CHECK_NEAR(a.position.x,.25,1e-6);
    CHECK_NEAR(a.velocity.x,1,1e-6);
    CHECK_NEAR(a.dynamic[0],2,1e-6);
    CHECK_NEAR(a.dynamic[1],.4,1e-6);
    const auto q = effect();
    q->slots[0].lods[0].modules.push_back(height);
    s.advance({start(q,1,2),step(.25,1,2)});
    CHECK_EQ(s.stats().live,0u);
}

TEST(particle_visual_orbit_and_subuv) {
    auto p = effect();
    auto& l = p->slots[0].lods[0];
    auto orbit = op(Kind::Orbit,vector(5,0,0),vector(0,0,0),vector(0,0,1));
    orbit.visual = std::make_shared<VisualModule>();
    orbit.visual->orbit_options = {1,1,1};
    l.modules.push_back(orbit);
    l.visual->subuv = 2;
    l.visual->columns = 4;
    l.visual->rows = 2;
    l.modules.push_back(op(Kind::SubUV,table(2,6)));
    VisualSimulator s;
    s.advance({start(p),step()});
    auto a = sample(s);
    CHECK_NEAR(a.orbit.x,0,1e-5);
    CHECK_NEAR(a.orbit.y,5,1e-5);
    CHECK_EQ(a.first,2);
    CHECK_EQ(a.second,3);
    CHECK_NEAR(a.blend,.5,1e-6);
    const auto q = effect();
    auto& random = q->slots[0].lods[0];
    random.visual->subuv = 4;
    random.visual->columns = random.visual->rows = 2;
    random.modules.push_back(op(Kind::SubUV,{}));
    s.advance({start(q,1,2),step(.25,1,2)});
    a = sample(s);
    CHECK_EQ(a.second, (a.first+1)%4);
    CHECK_EQ(a.first, unsigned(a.blend*4));
    s.advance({step(.25,1,2)});
    CHECK_EQ(sample(s).first,a.first);
    CHECK_NEAR(sample(s).blend,a.blend,1e-6);
}

TEST(particle_visual_generation_stubs_and_caps) {
    const auto ambient = effect(1100);
    ambient->path = "Fixture.LeavesFalling";
    const auto contact = effect(3);
    contact->path = "Fixture.ImpactNPC";
    const auto death = effect(4);
    death->path = "Fixture.Bubble_Death";
    const auto stub = effect(990);
    stub->slots[0].lods[0].visual->sprite = false;
    VisualSimulator s;
    s.advance({start(ambient),start(contact,2),start(death,3),start(stub,4),
               step(.25,1),step(.25,2),step(.25,3),step(.25,4)});
    CHECK_EQ(s.stats().live,1024u);
    CHECK_EQ(s.stats().requested,1107u);
    CHECK_EQ(s.stats().shed,83u);
    CHECK(sample(s,2,0,2).lifetime > 0);
    CHECK(sample(s,3,0,3).lifetime > 0);
    s.advance({start(contact,2,2),step(.25,2,2),command(VisualAction::Kill,2,1)});
    CHECK(sample(s,2).lifetime > 0);
    s.advance({command(VisualAction::Kill,2,2),command(VisualAction::Deactivate,3),step(.1,3)});
    VisualSimulator::Sample ignored;
    CHECK(!s.sample(2,0,0,&ignored));
    CHECK(s.sample(3,0,0,&ignored)); // drain
    s.advance({command(VisualAction::Remove,3)});
    CHECK(!s.sample(3,0,0,&ignored));
}

TEST(particle_visual_order_quad_fov_and_worker_identity) {
    const auto p = effect(100);
    auto far = step(.125f,1);
    far.pose.origin = {80,5,0};
    far.fov = 90;
    far.player_owned = true;
    auto near = step(.125f,2);
    near.pose.origin.x = 40;
    VisualSimulator a, b;
    amr::vita::SkinWorkers lanes(2);
    const auto commands = std::vector<VisualCommand>{start(p),start(p,2),far,near};
    a.advance(commands);
    unsigned dispatches = 0;
    b.advance(commands,[&](const auto& main,const auto& worker) {
        ++dispatches;
        lanes.run_auxiliary(main,worker);
    });
    CHECK_EQ(dispatches,1u);
    VisualView view;
    view.aspect = 2;
    VisualFrame f, g;
    a.build(view,f);
    b.build(view,g);
    CHECK_EQ(f.batches.size(),1u);
    CHECK_EQ(f.vertices.size(),800u);
    CHECK_EQ(f.vertices.size(),g.vertices.size());
    CHECK(std::memcmp(f.vertices.data(),g.vertices.data(),f.vertices.size()*sizeof(ParticleVertex))==0);
    CHECK_NEAR(f.vertices[0].position.x,80,1e-5);
    CHECK_NEAR(f.vertices[0].position.y,6,1e-5); // camera-lateral 2x warp
    CHECK_NEAR(f.vertices[0].position.z,4,1e-5);
    CHECK_EQ(f.vertices[400].corner,0);
    CHECK_NEAR(f.vertices[400].position.x,40,1e-5);
    CHECK(f.pixels > 0);
    build_particle_probe(view,40,f);
    CHECK_EQ(f.vertices.size()*sizeof(ParticleVertex),81920u);
    CHECK_EQ(f.batches[0].count+f.batches[1].count,40u);
    CHECK(f.batches[0].two_tap && f.batches[1].two_tap);
    CHECK_EQ(f.batches[0].columns*f.batches[0].rows,16);
    CHECK_EQ(f.batches[1].columns*f.batches[1].rows,4);
    CHECK(f.vertices[4*f.batches[1].first].first < 4);
    CHECK(f.batches[0].material->texture != f.batches[1].material->texture);
    build_particle_probe(view,0,g);
    CHECK_EQ(g.vertices.size(),f.vertices.size());
    CHECK_EQ(g.batches[0].count+g.batches[1].count,0u);
    CHECK_EQ(g.pixels,0);
    CHECK_NEAR(f.pixels,960.*544.*10.,.01f);
}

TEST(particle_visual_hdr_alpha_and_world_orbit) {
    auto p = effect();
    auto& l = p->slots[0].lods[0];
    l.local = false;
    auto color = op(Kind::Color,vector(9.73f,.235f,.077f),scalar(3));
    color.flag1 = true; // Editor clamp must have no runtime effect.
    l.modules.push_back(color);
    l.modules.push_back(op(Kind::ColorScale,vector(1,1,1),scalar(.25f)));
    auto orbit = op(Kind::Orbit,vector(2,0,0));
    orbit.visual = std::make_shared<VisualModule>();
    orbit.visual->orbit_options = {1,0,0};
    l.modules.push_back(orbit);
    auto move = step();
    move.pose.axes[0] = {0,1,0};
    move.pose.axes[1] = {-1,0,0};
    move.pose.scale = {3,1,1};
    VisualSimulator sim;
    sim.advance({start(p),move});
    CHECK_NEAR(sample(sim).alpha,.75f,1e-6);
    VisualFrame frame;
    sim.build(VisualView{},frame);
    CHECK_EQ(frame.vertices.size(),4u);
    if (frame.vertices.size() != 4) return;
    const auto& first = frame.vertices.front();
    CHECK_EQ(first.corner_index(),0u);
    CHECK_EQ(frame.vertices.back().corner_index(),3u);
    CHECK_EQ(first.rgb_scale(),16.f);
    CHECK_NEAR(first.rgba[0]*first.rgb_scale()/255.f,9.73f,.032f);
    CHECK_NEAR(first.rgba[1]*first.rgb_scale()/255.f,.235f,.032f);
    CHECK_NEAR(first.rgba[3]/255.f,.75f,.003f);
    CHECK_NEAR((first.position.y+frame.vertices.back().position.y)*.5f,6.f,1e-5);
}

// TV-0022-trail2 exercises the visual path through scheduling, pose sampling,
// Hermite insertion and ring admission, including exact threshold equality.
TEST(particle_visual_trail2_vectors) {
    auto blade = [](float interval, bool use_gate, bool loop, uint32_t cap) {
        auto p = effect();
        auto& l = p->slots[0].lods[0];
        l.visual->sprite = false;
        l.rate = scalar(100);
        l.bursts.clear();
        l.trail = {true,use_gate,loop,{{{0,0,15},{0,0,-15}}},10,interval,1,cap};
        return p;
    };
    auto pose = step(.02f);
    pose.pose = {{100,200,300},{{1,0,0},{0,0,1},{0,-1,0}},{1,1,1}};
    VisualSimulator seed;
    seed.advance({start(blade(100,true,false,50)),pose});
    TrailEdges edges;
    CHECK(seed.trail_sample(1,0,0,&edges));
    CHECK_NEAR(edges[0].y,185,1e-5);
    CHECK_NEAR(edges[1].y,215,1e-5);
    pose.pose.origin.x += 10;
    seed.advance({pose});
    CHECK_EQ(seed.stats().live,1u);
    pose.pose.origin.x += .5f;
    seed.advance({pose});
    CHECK_EQ(seed.stats().live,3u);

    // One edge moves past the threshold while the other remains fixed.
    for (float direction : {-1.f,1.f}) {
        VisualSimulator one_edge;
        auto at = step(.02f);
        at.pose = {};
        one_edge.advance({start(blade(0,false,false,50)),at});
        at.pose.scale.z = 1.35f;
        at.pose.origin.z = direction*5.25f;
        one_edge.advance({at});
        CHECK_EQ(one_edge.stats().live,2u);
    }

    auto x = [&](const VisualSimulator& s, size_t index) {
        TrailEdges pair;
        CHECK(s.trail_sample(1,0,index,&pair));
        CHECK_NEAR(pair[0].x,pair[1].x,1e-5);
        return pair[0].x;
    };
    for (const auto& fixture : std::vector<std::pair<float,std::vector<float>>>{
             {-1,{0,7.5f,15,22.5f,30}}, {30,{0,30}}, {12,{0,10,20,30}}, {0,{0,30}}}) {
        VisualSimulator s;
        auto origin = step(.02f);
        origin.pose = {};
        s.advance({start(blade(fixture.first < 0 ? 100 : fixture.first,fixture.first < 0,false,50)),origin});
        origin.pose.origin.x = 30;
        s.advance({origin});
        CHECK_EQ(s.stats().live,fixture.second.size());
        for (size_t i = 0; i < fixture.second.size(); ++i) CHECK_NEAR(x(s,i),fixture.second[i],1e-5);
    }
    for (bool loop : {false,true}) {
        for (size_t live : {4u,5u}) {
            VisualSimulator s;
            auto at = step(.02f);
            at.pose = {};
            s.advance({start(blade(12,false,loop,6)),at});
            for (size_t i = 1; i < live; ++i) {
                at.pose.origin.x = float(i*11);
                s.advance({at});
            }
            at.pose.origin.x += live == 5 ? 30 : 15;
            s.advance({at});
            CHECK_EQ(s.stats().live,5u);
            CHECK_NEAR(x(s,0),loop && live == 5 ? 33 : 0,1e-5);
            CHECK_NEAR(x(s,4),live == 4 ? 40.5f : loop ? 74.f : 44.f,1e-5);
        }
    }
}

TEST(particle_visual_animtrail_windows_and_layers) {
    auto p = effect();
    auto& l = p->slots[0].lods[0];
    l.anim_trail = true;
    l.visual->sprite = false;
    l.modules = {op(Kind::Lifetime,scalar(.2f))};
    const char* layers[] = {"back","pattern","edge"};
    l.visual->material.key = layers[0];
    for (size_t i = 1; i < 3; ++i) {
        auto slot = p->slots[0];
        auto& level = slot.lods[0];
        level.visual = std::make_shared<VisualLod>(*level.visual);
        level.visual->material.key = layers[i];
        level.modules = {op(Kind::Lifetime,scalar(.3f))};
        p->slots.push_back(std::move(slot));
    }
    auto samples = std::make_shared<TrailSamples>();
    for (unsigned i = 0; i < 9; ++i) {
        const float y = float(i)*3;
        samples->push_back({std::min(float(i)/60.f,.12f),{{{0,y,-4},{0,y,4}}}});
    }
    VisualSimulator s;
    auto window = command(VisualAction::TrailWindow);
    window.program = p;
    window.pose.origin = {100,5,0};
    window.window = {samples,-.01f,.05f,true};
    s.advance({window});
    window.window = {samples,.05f,.12f,false};
    s.advance({window});
    CHECK_EQ(s.stats().swing_samples,9u);
    VisualFrame frame;
    s.build({},frame);
    CHECK_EQ(frame.batches.size(),3u);
    for (size_t i = 0; i < 3; ++i) {
        CHECK(frame.batches[i].material->key == layers[i]);
        CHECK_EQ(frame.batches[i].count,8u);
        CHECK_NEAR(frame.vertices[frame.batches[i].first*4].position.x,100,1e-5);
        CHECK_NEAR(frame.vertices[(frame.batches[i].first+8)*4-1].position.y,29,1e-5);
    }
    auto tick = command(VisualAction::TrailTick);
    tick.dt = .25f;
    s.advance({tick});
    s.build({},frame);
    CHECK_EQ(frame.batches.size(),2u);
    s.advance({tick});
    CHECK_EQ(s.stats().swing_samples,0u);
}

TEST(particle_visual_mesh_fov_vectors_and_submission_cap) {
    VisualView view;
    view.camera.origin = {10,20,30};
    view.player_horizontal_fov = 90;
    const VisualPose ordinary{{50,30,35},{{1,0,0},{0,1,0},{0,0,1}},{2,3,4}};
    const auto warped = mesh_fov_pose(ordinary,view,60);
    CHECK_NEAR(warped.origin.x,50,5e-5);
    CHECK_NEAR(warped.origin.y,37.320508,5e-5);
    CHECK_NEAR(warped.origin.z,38.660254,5e-5);
    CHECK_NEAR(warped.scale.x*warped.scale.y*warped.scale.z,72,5e-5);
    CHECK_NEAR(mesh_fov_pose(ordinary,view,-0.f).scale.y,3,5e-5);

    view.camera.origin = {3,1,-5};
    view.camera.axes[0] = {.6f,-.8f,0};
    const VisualPose yaw{{42,-18,12},{{1.5f,.1f,-.5f},{.2f,.7f,.1f},{.4f,.7f,1.8f}},{1,1,1}};
    const auto skew = mesh_fov_pose(yaw,view,60);
    CHECK_NEAR(skew.axes[0].x*skew.scale.x,2.237907,5e-5);
    CHECK_NEAR(skew.axes[1].y*skew.scale.y,.954754,5e-5);
    CHECK_NEAR(skew.axes[2].z*skew.scale.z,3.117691,5e-5);
    CHECK_NEAR(skew.origin.x,53.595685,5e-5);
    CHECK_NEAR(skew.origin.y,-9.303236,5e-5);
    CHECK_NEAR(skew.origin.z,24.444864,5e-5);

    auto p = effect(55);
    auto& l = p->slots[0].lods[0];
    l.mesh = true;
    l.visual->sprite = false;
    l.visual->mesh_triangles = {{{0,0,0},geometry_uv(0,0)},{{0,1,0},geometry_uv(1,0)},
                                {{0,0,1},geometry_uv(0,1)}};
    VisualSimulator s;
    auto at = step();
    at.pose.scale = {2,3,4};
    at.owner_scale = {2,2,2};
    at.fov = 60; // mark without a player owner, keep the ordinary transform
    s.advance({start(p),at});
    VisualFrame frame;
    s.build({},frame);
    CHECK_EQ(frame.batches.size(),1u);
    CHECK_EQ(frame.batches[0].count,VisualSimulator::mesh_budget);
    CHECK_EQ(s.stats().live,VisualSimulator::mesh_budget);
    CHECK_NEAR(frame.vertices[1].position.y,16,5e-5);
    at.fov = -0.f; // the existing mesh keeps its marker
    s.advance({at});
    s.build({},frame);
    CHECK_NEAR(frame.vertices[1].position.y,16,5e-5);
    s.advance({start(p,1,2),step(.25f,1,2)});
    s.build({},frame);
    CHECK_NEAR(frame.vertices[1].position.y,8,5e-5);

    p->path = "Fixture.Impact";
    l.bursts.front().count = 1;
    VisualSimulator crowded;
    std::vector<VisualCommand> commands;
    for (uint32_t id = 1; id <= 34; ++id) {
        commands.push_back(start(p,id));
        commands.push_back(step(.25f,id));
    }
    crowded.advance(commands);
    crowded.build({},frame);
    size_t meshes = 0, contact_sprites = 0;
    for (const auto& batch : frame.batches)
        (batch.columns == 16 ? meshes : contact_sprites) += batch.count;
    CHECK_EQ(meshes,VisualSimulator::mesh_budget);
    CHECK_EQ(contact_sprites,2u);
    CHECK_EQ(frame.batches.size(),2u); // adjacent mesh and fallback draws coalesce

    VisualSimulator mixed;
    auto ambient = effect(1200);
    mixed.advance({start(ambient),start(p,2),step(),step(.25f,2)});
    CHECK_EQ(mixed.stats().live,VisualSimulator::budget+1);

}

TEST(particle_visual_scaled_socket_attachment) {
    const VisualPose mesh{{100,200,300},{{0,1,0},{-1,0,0},{0,0,1}},{2,3,4}};
    const VisualPose socket{{1,2,3},{{0,0,1},{0,1,0},{-1,0,0}},{1,1,1}};
    VisualPose relative;
    relative.origin = {1,0,0};
    VisualPose ordinary;
    ordinary.scale = {2,2,2};
    const auto attached = visual_socket_attachment(mesh,socket,relative,ordinary,false,false,false);
    CHECK_NEAR(attached.origin.x,94,1e-5);
    CHECK_NEAR(attached.origin.y,202,1e-5);
    CHECK_NEAR(attached.origin.z,316,1e-5);
    CHECK_NEAR(attached.axes[0].z,1,1e-5);
    CHECK_NEAR(attached.axes[1].x,-1,1e-5);
    CHECK_NEAR(attached.axes[2].y,-1,1e-5);
    // A bone attachment with a scale of its own: it stretches the offset of the component and the component.
    VisualPose wide = socket;
    wide.scale = {5,1,1};
    const auto stretched = visual_socket_attachment(mesh,wide,relative,ordinary,false,false,false);
    CHECK_NEAR(stretched.origin.z,300+4*(3+5),1e-4);
    CHECK_NEAR(stretched.scale.x,attached.scale.x*5,1e-4);
    CHECK_NEAR(stretched.scale.y,attached.scale.y,1e-4);
    auto p = effect();
    auto& lod = p->slots[0].lods[0];
    lod.visual->sprite = false;
    lod.trail = {true,false,false,{{{0,0,1},{0,0,-1}}},0,0,1,50};
    auto at = step();
    at.pose = attached;
    VisualSimulator sim;
    sim.advance({start(p),at});
    TrailEdges edges{};
    CHECK(sim.trail_sample(1,0,0,&edges));
    CHECK_NEAR(edges[0].y,198,1e-5);
    CHECK_NEAR(edges[1].y,206,1e-5);
    const auto absolute = visual_socket_attachment(mesh,socket,relative,ordinary,true,true,true);
    CHECK_NEAR(absolute.origin.x,ordinary.origin.x,1e-5);
    CHECK_NEAR(absolute.axes[0].x,1,1e-5);
    CHECK_NEAR(absolute.scale.z,2,1e-5);
}

// EmitterRenderMode None: the emitter lives for the others, and nothing of it is drawn.
TEST(particle_visual_a_helper_is_not_drawn) {
    for (const uint8_t mode : {0,3}) {
        auto p = effect();
        p->slots[0].lods[0].visual->render_mode = mode;
        VisualSimulator s;
        s.advance({start(p),step()});
        VisualFrame frame;
        s.build({},frame);
        CHECK_EQ(s.stats().live,1u);
        CHECK_EQ(frame.vertices.size(),mode ? 0u : 4u);
    }
}
// ParticleModuleSubUVDirect names a part without a size: the PC stretches one texel over the sprite (0x00d8b8bb). Without
// a picture made of pieces it does not use that part at all.
TEST(particle_visual_a_part_without_size_is_not_drawn) {
    for (unsigned with = 0; with < 4; ++with) {
        auto p = effect();
        auto& v = *p->slots[0].lods[0].visual;
        v.no_part = with&1; v.subuv = with&2 ? 3 : 0;
        v.columns = v.rows = 4;
        VisualSimulator s;
        s.advance({start(p),step()});
        VisualFrame frame;
        s.build({},frame);
        CHECK_EQ(s.stats().live,1u);
        CHECK_EQ(frame.vertices.size(),with == 3 ? 0u : 4u);
    }
}
// A sprite of 4 by 8 on an axis, whatever the camera does. First corner: u 0, v 0. Last: u 1, v 1.
TEST(particle_visual_a_sprite_lies_on_its_axis) {
    const auto corners = [](uint8_t axis, bool local) {
        auto p = effect();
        auto& l = p->slots[0].lods[0];
        l.local = local;
        l.visual->lock_axis = axis;
        l.visual->alignment = 1;
        auto place = step();
        place.pose.axes[0] = {0,1,0};
        place.pose.axes[1] = {-1,0,0};
        VisualSimulator s;
        s.advance({start(p),place});
        VisualFrame frame;
        VisualView above;  // seen from its edge, it is not drawn
        above.camera.origin = {0,1,20};
        s.build(above,frame);
        CHECK_EQ(frame.vertices.size(),4u);
        frame.vertices.resize(4);
        return frame;
    };
    const auto is = [](Vec3 a, Vec3 b) { CHECK_NEAR(a.x,b.x,1e-5); CHECK_NEAR(a.y,b.y,1e-5); CHECK_NEAR(a.z,b.z,1e-5); };
    const auto flat = corners(3,false);   // left is X, down is -Y
    is(flat.vertices[0].position,{42,4,0});
    is(flat.vertices[3].position,{38,-4,0});
    const auto turned = corners(3,true);  // the X of the effect is the Y of the world
    is(turned.vertices[0].position,{36,2,0});
    is(turned.vertices[3].position,{44,-2,0});
    const auto wall = corners(1,false);   // left is Z, down is Y
    is(wall.vertices[0].position,{40,-4,2});
    is(wall.vertices[3].position,{40,4,-2});
}
// PC 0x01093b10 and 0x01096b30: the direction is added to the first turn, then it takes its place.
TEST(particle_visual_a_piece_points_along_its_speed) {
    auto p = effect();
    auto& l = p->slots[0].lods[0];
    l.mesh = true;
    l.visual->alignment = 2;
    l.visual->mesh_triangles.resize(3);
    l.modules.push_back(op(Kind::Velocity,vector(0,8,0),scalar(0)));
    l.modules.push_back(op(Kind::MeshRotation,vector(.125f,0,0)));
    VisualSimulator s;
    s.advance({start(p),step()});
    CHECK_NEAR(sample(s).mesh_rotation.x,.125f,1e-5);
    CHECK_NEAR(sample(s).mesh_rotation.z,.25f,1e-5);
    s.advance({step()});
    CHECK_NEAR(sample(s).mesh_rotation.x,0,1e-5);
    CHECK_NEAR(sample(s).mesh_rotation.z,.25f,1e-5);
}
// The vertex shader of the PC: a positive rotation turns a sprite clockwise on the screen.
TEST(particle_visual_a_sprite_turns_clockwise) {
    auto p = effect();
    p->slots[0].lods[0].modules.push_back(op(Kind::Rotation,scalar(.25f)));
    VisualSimulator s;
    s.advance({start(p),step()});
    VisualFrame frame;
    s.build({},frame);  // right is Y, up is Z
    CHECK_EQ(frame.vertices.size(),4u);
    frame.vertices.resize(4);
    CHECK_NEAR(frame.vertices[0].position.y,2,1e-5);  // the first corner goes from the top left to the top right
    CHECK_NEAR(frame.vertices[0].position.z,2,1e-5);
    CHECK_NEAR(frame.vertices[1].position.y,2,1e-5);
    CHECK_NEAR(frame.vertices[1].position.z,-2,1e-5);
}
// PC: birth 00d6c550, update 00d6c590. Both multiply the turning speed alone by the curve at the relative
// time, and the tick puts the speed of the birth back first (01095460), so the curve never piles up.
TEST(particle_visual_rotation_rate_over_life) {
    const auto p = effect();
    auto& mods = p->slots[0].lods[0].modules;
    mods.push_back(op(Kind::RotationRate,scalar(1)));
    mods.push_back(op(Kind::RotationRateLife,table(1,0)));
    VisualSimulator s;
    s.advance({start(p),step()});  // two seconds of life, a quarter of a second old
    CHECK_NEAR(sample(s).rotation_rate,.875*6.28318531,1e-5);
    CHECK_NEAR(sample(s).rotation,.25*.875*6.28318531,1e-5);
    s.advance({step()});
    CHECK_NEAR(sample(s).rotation_rate,.75*6.28318531,1e-5);
    CHECK_NEAR(sample(s).rotation,.25*(.875+.75)*6.28318531,1e-5);
}

// Smoke, steam and flying paper. The numbers follow the rule that the tapes of the PC gave (test_particle_tape.cpp).
TEST(particle_visual_a_fluid_moves_in_short_steps) {
    const auto place_after = [](int ticks, float dt, float* relative) {
        auto p = effect();
        auto& l = p->slots[0].lods[0];
        l.local = false;
        l.fluid = Fluid{{0,0,-25},.25f};
        l.modules.push_back(op(Kind::Velocity,vector(10,0,100)));
        VisualSimulator sim;
        sim.advance({start(p)});
        for (int i = 0; i < ticks; ++i) sim.advance({step(dt)});
        const auto s = sample(sim);
        *relative = s.relative;
        return s.position;
    };
    float relative = 0;
    Vec3 at = place_after(1,1/30.f,&relative);
    CHECK_NEAR(at.x,40,1e-4); CHECK_NEAR(at.z,0,1e-4);  // it does not move in the tick of its birth
    CHECK_NEAR(relative,.01,1e-6);                      // .02 s of 2 s
    at = place_after(5,1/30.f,&relative);
    CHECK_NEAR(at.x,40.79402,1e-3); CHECK_NEAR(at.z,7.88077,1e-3);
    CHECK_NEAR(relative,.05,1e-6);
    at = place_after(9,1/60.f,&relative);               // a tick shorter than .02 s is used whole
    CHECK_NEAR(relative,.075,1e-6);
    CHECK(at.z > 12);
    fluid_clock_off = fluid_move_off = true;
    at = place_after(5,1/30.f,&relative);
    fluid_clock_off = fluid_move_off = false;
    CHECK_NEAR(at.z,100*5/30.,1e-3); CHECK_NEAR(relative,5/60.,1e-6);
}

// The strength is read in the program of the PC, no tape has a funnel. A field that is not meant for particles does nothing.
TEST(particle_visual_a_funnel_pushes_what_a_fluid_moves) {
    const auto speed_after = [](bool fluid, bool particles, float x) {
        auto p = effect();
        auto& l = p->slots[0].lods[0];
        l.local = false;
        if (fluid) l.fluid = Fluid{{0,0,0},0};
        MeForceField f;
        f.particles = particles;
        f.cylinder.base = {x,0,-100}, f.cylinder.axis = {0,0,200};
        f.cylinder.radius = f.cylinder.top_radius = 50, f.cylinder.lift = 6;
        f.low = {x-50,-50,-100}, f.high = {x+50,50,100};
        VisualSimulator sim;
        sim.pushed_by({f});
        sim.advance({start(p)});
        for (int i = 0; i < 3; ++i) sim.advance({step(1/30.f)});
        return sample(sim).velocity.z;
    };
    CHECK_NEAR(speed_after(true,true,40),2*6*50*.02,1e-3);  // two steps, the first tick only gives birth
    CHECK_NEAR(speed_after(true,true,200),0,1e-6);
    CHECK_NEAR(speed_after(true,false,40),0,1e-6);
    CHECK_NEAR(speed_after(false,true,40),0,1e-6);
}

// PC 0x00de2460 with 0x00d75d30: each axis has its range and its mode. Nobody sets it: the constant. A number of that name
// stands for the three axes.
TEST(particle_visual_a_vector_parameter_steers_each_axis) {
    Distribution d;
    d.vector = true;
    d.source = Distribution::Source::Parameter;
    d.parameter_key = "wind";
    d.a = {1,2,3};
    auto range = std::make_shared<Distribution::VectorRange>();
    range->input_min = {0,0,0};
    range->input_max = {10,10,10};
    range->output_min = {100,0,0};
    range->output_max = {200,50,1};
    range->mode = {0,1,2};  // as it is, without its sign, straight
    d.range = range;
    Random rng;
    std::vector<VisualParameter> set;
    const Parameters params{nullptr,&set};
    const auto near = [](Vec3 a, Vec3 b) { CHECK_NEAR(a.x,b.x,1e-5); CHECK_NEAR(a.y,b.y,1e-5); CHECK_NEAR(a.z,b.z,1e-5); };
    near(d.value(0,rng,params),{110,10,3});
    VisualParameter one;
    one.key = "wind", one.type = 1, one.scalar = 5;
    set.push_back(one);
    near(d.value(0,rng,params),{150,25,5});
    VisualParameter wind;
    wind.key = "wind", wind.type = 2, wind.vector = {-4,-4,-4};
    set.push_back(wind);
    near(d.value(0,rng,params),{100,20,-4});
    CHECK_EQ(rng.seed,0u);
}

// The PC does not draw an effect whose owner is hidden. Its clock goes on, so it is full again at once when it is shown.
TEST(particle_visual_a_hidden_effect_comes_back_full) {
    auto p = effect(1);
    auto& l = p->slots[0].lods[0];
    l.rate = scalar(20);
    l.modules.push_back(op(Kind::Lifetime,scalar(1)));
    VisualSimulator s;
    s.advance({start(p)});
    for (int i = 0; i < 8; ++i) s.advance({step()});
    const auto full = s.stats().live;
    CHECK(full > 10u);
    auto show = command(VisualAction::Show);
    show.shown = false;
    s.advance({show,step()});
    CHECK_EQ(s.stats().away,1u);
    for (int i = 0; i < 40; ++i) s.advance({step()});
    CHECK_EQ(s.stats().away,1u);
    show.shown = true;
    s.advance({show,step()});
    CHECK_EQ(s.stats().away,0u);
    CHECK(s.stats().live+8 > full && s.stats().live < full+8);
}

// PC 0x00d70400: a particle beside the line turns about it, more so near it. PC 0x00d75030: the game gives the colour.
TEST(particle_visual_a_line_turns_and_the_game_gives_the_colour) {
    auto p = effect();
    auto& l = p->slots[0].lods[0];
    auto line = op(Kind::AttractorLine,vector(0,0,0),scalar(10),scalar(2));
    line.value.b = {0,0,100};
    l.modules.push_back(op(Kind::Location,vector(5,0,50)));
    l.modules.push_back(line);
    auto colour = op(Kind::ColorParameter,vector(.5f,.25f,1),scalar(.75f));
    colour.visual = std::make_shared<VisualModule>();
    colour.visual->source_key = "tint";
    l.modules.push_back(colour);
    VisualSimulator s;
    auto still = step();
    still.pose.origin = {};
    s.advance({start(p),still});
    auto a = sample(s);
    CHECK_NEAR(a.velocity.y,-5*100*2*.25,1e-3);  // away x line, times the strength and the step
    CHECK_NEAR(a.velocity.x,0,1e-6);
    CHECK_NEAR(a.color.y,.25,1e-6);
    CHECK_NEAR(a.alpha,.75,1e-6);
    auto given = command(VisualAction::Parameters,1,2);
    VisualParameter tint;
    tint.key = "tint", tint.type = 3, tint.color = 0x80ff0040u;
    given.parameters.push_back(tint);
    s.advance({start(p,1,2),given,step(.25f,1,2)});
    a = sample(s);
    CHECK_NEAR(a.color.x,.9965,1e-3);
    CHECK_NEAR(a.color.y,0,1e-6);
    CHECK_NEAR(a.color.z,.2501,1e-3);
    CHECK_NEAR(a.alpha,.5002,1e-3);
}
