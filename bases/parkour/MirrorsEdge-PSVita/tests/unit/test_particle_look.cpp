// The pictures of the particles (core/particle_look.h) and the rule that an effect out of sight costs nothing.
#include "core/particle_half.h"
#include "vita/particle_smoke.h"
#include "core/particle_look.h"
#include "core/particle_visual.h"
#include "test.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>

using namespace amr;
using namespace amr::particles;

namespace {
Look sample_look() {
    Look l;
    l.texture = "p001.vtex";
    l.fade = Fade::Erode;
    l.alpha_from = 1;
    l.picture = {.5f,1.25f,2};
    l.picture_behind = .75f;
    l.behind = {.1f,.2f,.3f};
    l.tint_behind = false;
    l.strength = 1.5f;
    l.opacity = .25f;
    l.opacity_behind = .5f;
    l.side = 4;
    l.step = .125f;
    l.soft = 32;
    l.jumps = true;
    l.close = 200;
    l.line = 250;
    return l;
}

// An endless fountain: 8 births a second that live 2 seconds and rise 10 units a second.
std::shared_ptr<Program> fountain(int loops) {
    const auto constant = [](float f) {
        Distribution d;
        d.source = Distribution::Source::Constant;
        d.a = {f,f,f};
        return d;
    };
    auto p = std::make_shared<Program>();
    p->path = "Fixture.Fountain";
    auto& slot = p->slots.emplace_back();
    slot.present = true;
    auto& l = slot.lods.emplace_back();
    l.enabled = l.has_spawn = true;
    l.duration = 1;
    l.loops = loops;
    l.rate = constant(8);
    l.rate_scale = constant(1);
    Module life, size, speed;
    life.kind = Kind::Lifetime; life.value = constant(2);
    size.kind = Kind::Size; size.value = constant(4); size.value.vector = true;
    speed.kind = Kind::Velocity; speed.value = constant(10); speed.value.vector = true;
    l.modules = {life,size,speed};
    l.visual = std::make_shared<VisualLod>();
    l.visual->material = {"fixture","fixture.vtex"};
    return p;
}
VisualCommand command(VisualAction action, std::shared_ptr<const Program> p = nullptr) {
    VisualCommand c{};
    c.action = action;
    c.component = c.generation = 1;
    c.program = std::move(p);
    c.dt = .0625f;
    c.pose.origin = {5000,0,0};
    return c;
}
VisualView looking(float along_x) {
    VisualView v;
    v.camera.axes[0] = {along_x,0,0};
    v.camera.axes[1] = {0,along_x,0};
    v.tan_half_vertical = .5f;
    v.aspect = 1.76f;
    return v;
}
}

TEST(particle_look_line_keeps_every_number) {
    const Look l = sample_look();
    std::string material;
    Look back;
    CHECK(read_look(look_line("Pack.Folder.M_Smoke",l),&material,&back));
    CHECK(material == "Pack.Folder.M_Smoke");
    CHECK(look_line(material,back) == look_line(material,l));
    CHECK(back.fade == Fade::Erode && back.alpha_from == 1 && back.tint_picture && !back.tint_behind && !back.add);
    CHECK_NEAR(back.opacity_behind,.5f,1e-6);
    CHECK(back.side == 4 && back.step == .125f && back.soft == 32 && back.jumps && back.close == 200 && back.line == 250);
    CHECK(!read_look("Pack.M\tp.vtex\t0\t1\t3",&material,&back));      // cut short
    auto wrong = l;
    wrong.alpha_from = 4;
    CHECK(!read_look(look_line("Pack.M",wrong),&material,&back));

    const auto file = (std::filesystem::temp_directory_path()/"amr_particle_looks.tsv").string();
    auto own = l;
    own.texture = "a000.vtex", own.ages = true, own.pick = false;
    // The VFS reads the cooked file as bytes. Keep its LF even on Windows.
    std::ofstream(file,std::ios::binary) << "looks 5\n" << look_line("Pack.Folder.M_Smoke",l) << "\t# a remark\n" << look_line("Pack.Folder.M_Smoke@Pack.PS_One.Level_0",own) << '\n';
    Looks all;
    std::string error;
    CHECK(all.load(file,&error));
    CHECK_EQ(all.size(),size_t(2));
    CHECK(all.find("pack.folder.m_smoke") != nullptr && !all.find("Pack.Folder.M_Other"));
    const auto level = all.find("Pack.Folder.M_Smoke","Pack.PS_One.LEVEL_0"), other = all.find("Pack.Folder.M_Smoke","Pack.PS_One.Level_1");
    CHECK(level && level->ages && level->texture == "a000.vtex");
    CHECK(other && !other->ages);  // without one of its own it has the one of the material
    std::ofstream(file,std::ios::binary) << "looks 4\n" << look_line("Pack.Folder.M_Smoke",l) << '\n';  // a stage of an older cook
    CHECK(all.load(file,&error) && all.size() == 1);
    std::ofstream(file,std::ios::binary) << "looks 1\n";
    CHECK(!all.load(file,&error));
    CHECK_EQ(all.size(),size_t(1));  // a refused list leaves the one before
    std::remove(file.c_str());
}

TEST(particle_shape_line_keeps_every_corner) {
    Shape s, back;
    s.material = "Pack.M_Own";
    s.corners = {{1.5f,-2,3,0,0,0,0,1},{4,5,-6.25f,1,.5f,0,1,0},{7,8,9,.25f,1,-1,0,0}};
    std::string mesh;
    CHECK(read_shape(shape_line("Pack.S_Smoke",s),&mesh,&back));
    CHECK(mesh == "Pack.S_Smoke" && back.material == s.material);
    CHECK_EQ(back.corners.size(),size_t(3));
    CHECK(shape_line(mesh,back) == shape_line(mesh,s));
    CHECK(!read_shape("Pack.S\tPack.M\t3\t1 2 3 0 0 0 0 1",&mesh,&back));  // two corners are missing
    CHECK(!read_shape("Pack.S\tPack.M\t2\t1 2 3 0 0 0 0 1\t1 2 3 0 0 0 0 1",&mesh,&back));
}

TEST(particle_moving_picture_follows_the_clock) {
    Look l;
    CHECK(flip(l,3).first == 0 && flip(l,3).blend == 0);
    l.side = 4;
    l.step = .5f;
    CHECK(flip(l,0).first == 0 && flip(l,0).second == 1);
    CHECK(flip(l,.75).first == 1 && flip(l,.75).second == 2);
    CHECK_NEAR(flip(l,.75).blend,.5f,1e-6);
    CHECK(flip(l,7.75).first == 15 && flip(l,7.75).second == 0);  // the last goes over into the first
    CHECK(flip(l,8).first == 0);
    l.jumps = true;  // the pictures of a flip-book do not mix
    CHECK(flip(l,.75).first == 1 && flip(l,.75).second == 1 && flip(l,.75).blend == 0);
    CHECK(flip(l,1).first == 2);
    l.jumps = false;
    CHECK(picked(.4f,.4f) == 0 && picked(.5f,0) == 1 && picked(0,.5f) == 2 && picked(1,1) == 3);

    // The sprites of an effect show the pictures of the clock of the frame, and a mesh its own corners.
    auto p = fountain(0);
    auto& lod = p->slots[0].lods[0];
    lod.visual->material.look = std::make_shared<Look>(l);
    const auto draw = [&] {
        VisualSimulator s;
        auto view = looking(1);
        view.seconds = 1.75;
        view.camera.origin = {4850,0,0};  // from 5000 away a sprite of this size has no pixel and is left out
        s.look_from(view);
        s.advance({command(VisualAction::Activate,p)});
        for (int i = 0; i < 8; ++i) s.advance({command(VisualAction::Step)});
        VisualFrame frame;
        s.build(view,frame);
        return frame;
    };
    const auto sprites = draw();
    CHECK_EQ(sprites.batches.size(),size_t(1));
    if (sprites.batches.empty()) return;
    CHECK(sprites.batches[0].columns == 4 && sprites.batches[0].rows == 4 && !sprites.batches[0].mesh);
    CHECK(sprites.vertices[0].first == 3 && sprites.vertices[0].second == 4);
    CHECK_NEAR(sprites.vertices[0].blend,128,1);

    // The flame of a gun keeps the picture that its red and green chose. Its blue is its light.
    Look flame;
    flame.side = 2, flame.pick = true;
    lod.visual->material.look = std::make_shared<Look>(flame);
    Module colour;
    colour.kind = Kind::Color;
    colour.value.source = Distribution::Source::Constant;
    colour.value.a = {.2f,.7f,.5f};
    colour.value.vector = true;
    lod.modules.push_back(colour);
    const auto chosen = draw();
    CHECK_EQ(chosen.batches.size(),size_t(1));
    if (chosen.batches.empty()) return;
    CHECK(chosen.batches[0].columns == 2 && chosen.vertices[0].first == 2 && chosen.vertices[0].second == 2);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(chosen.vertices[0].rgba[k],128,1);
    lod.mesh = true;
    lod.visual->mesh_triangles = {{{0,-50,0},{},0,0},{{0,50,0},{},255,0},{{0,0,50},{},128,255}};
    const auto worn = draw();
    CHECK_EQ(worn.batches.size(),size_t(1));
    if (worn.batches.empty()) return;
    CHECK(worn.batches[0].columns == 1 && worn.batches[0].flip.second == 0);
    CHECK(worn.vertices[0].first == 2 && worn.vertices[0].second == 129);  // the left column, the lower row
    CHECK(worn.vertices[1].first == 125 && worn.vertices[2].second == 253);
    lod.mesh = false;
    lod.modules.pop_back();
    lod.visual->material.look = std::make_shared<Look>(l);

    // Steps of the fade: the alpha of the particle chooses, not the clock.
    Look faded;
    faded.side = 4, faded.steps = true, faded.fade = Fade::Full;
    CHECK(step_of(faded,0).first == 0 && step_of(faded,1).first == 15 && step_of(faded,1).second == 15 && step_of(faded,3).first == 15);
    CHECK(step_of(faded,.25f).first == 7 && step_of(faded,.25f).second == 8);
    CHECK_NEAR(step_of(faded,.25f).blend,.5f,1e-5);
    std::string name;
    Look again;
    CHECK(read_look(look_line("a.b",faded = [&] { auto x = faded; x.texture = "p.vtex"; return x; }()),&name,&again));
    CHECK(again.steps && !again.pick && again.side == 4);
    lod.visual->material.look = std::make_shared<Look>(faded);
    const auto thin = draw();
    CHECK_EQ(thin.batches.size(),size_t(1));
    if (thin.batches.empty()) return;
    CHECK(thin.batches[0].columns == 4 && thin.vertices[0].first == 15 && thin.vertices[0].second == 15);  // it is all there
    lod.visual->material.look = std::make_shared<Look>(l);

    // The ages of the particle, with its own colour and alpha in the pictures: the clock and the fade choose nothing.
    Look aged;
    aged.side = 4, aged.ages = true, aged.fade = Fade::Full, aged.tint_picture = aged.tint_behind = false;
    CHECK(age_of(aged,0).first == 0 && age_of(aged,1).first == 15 && age_of(aged,1).second == 15);
    CHECK(age_of(aged,.5f).first == 7 && age_of(aged,.5f).second == 8);
    CHECK_NEAR(age_of(aged,.5f).blend,.5f,1e-4);
    CHECK(read_look(look_line("a.b",[&] { auto x = aged; x.texture = "p.vtex"; return x; }()),&name,&again));
    CHECK(again.ages && !again.steps && !again.pick && again.side == 4);
    lod.visual->material.look = std::make_shared<Look>(aged);
    const auto old = draw();
    CHECK_EQ(old.batches.size(),size_t(1));
    if (old.batches.empty()) return;
    CHECK(old.batches[0].columns == 4 && old.batches[0].rows == 4);
    std::set<int> cells;  // four births an eighth of a second apart, of a life of two seconds
    for (const auto& v : old.vertices) {
        cells.insert(v.first);
        CHECK(v.first < 4 && v.second == v.first+1);
    }
    CHECK(cells.size() > 1);
    lod.visual->material.look = std::make_shared<Look>(l);

    // Cloth shines at its edges: straight from the front it keeps the least light, from the very side all of it.
    Look cloth;
    cloth.texture = "p.vtex", cloth.edge_least = .25f, cloth.edge_power = 2, cloth.edge_white = true;
    CHECK_NEAR(edge_of(cloth,1),.25f,1e-6);
    CHECK_NEAR(edge_of(cloth,0),1,1e-6);
    CHECK_NEAR(edge_of(cloth,.5f),.4375f,1e-6);
    CHECK(edge_of(l,0) == 1);
    CHECK(read_look(look_line("a.b",cloth),&name,&again) && again.edge_white && again.edge_least == .25f && again.edge_power == 2);
    lod.visual->material.look = std::make_shared<Look>(cloth);
    lod.mesh = true;
    for (const bool side : {false,true}) {
        const Vec3 n = side ? Vec3{0,0,1} : Vec3{-1,0,0};
        lod.visual->mesh_triangles = {{{0,-5,0},{},0,0,n},{{0,5,0},{},255,0,n},{{0,0,5},{},128,255,n}};
        const auto seen = draw();
        CHECK_EQ(seen.batches.size(),size_t(1));
        if (seen.batches.empty()) return;
        std::printf("    cloth %d: %d\n",int(side),int(seen.vertices[0].rgba[0]));
        CHECK(side ? seen.vertices[0].rgba[0] > 200 : seen.vertices[0].rgba[0] < 80);
    }
    lod.visual->material.look = std::make_shared<Look>(l);

    lod.mesh = true;
    lod.visual->mesh_triangles = {{{0,-50,0},{},0,0},{{0,50,0},{},255,0},{{0,0,50},{},128,255}};
    const auto mesh = draw();
    CHECK_EQ(mesh.batches.size(),size_t(1));
    if (mesh.batches.empty()) return;
    CHECK(mesh.batches[0].mesh && mesh.batches[0].flip.first == 3 && mesh.batches[0].flip.second == 4);
    CHECK(mesh.vertices[1].first == 255 && mesh.vertices[1].second == 0 && mesh.vertices[2].first == 128 && mesh.vertices[2].second == 255);
}

// Smoke near the eye is thin, else one puff would cover the screen. A sprite has one distance, a mesh one for each corner.
TEST(particle_smoke_thins_on_its_way_to_the_eye) {
    Look l;
    CHECK(close_of(l,11) == 1);
    l.close = 200;
    CHECK_NEAR(close_of(l,110),.5f,1e-6);
    CHECK(close_of(l,10) == 0 && close_of(l,5) == 0 && close_of(l,210) == 1);
    auto p = fountain(0);
    auto& lod = p->slots[0].lods[0];
    const auto draw = [&] {
        lod.visual->material.look = std::make_shared<Look>(l);
        VisualSimulator s;
        auto view = looking(1);
        view.camera.origin = {4890,0,0};
        s.look_from(view);
        s.advance({command(VisualAction::Activate,p)});
        for (int i = 0; i < 8; ++i) s.advance({command(VisualAction::Step)});
        VisualFrame frame;
        s.build(view,frame);
        return frame;
    };
    const auto near = draw();
    CHECK(!near.vertices.empty());
    if (near.vertices.empty()) return;
    const auto of = [&](const ParticleVertex& at) { return 255*close_of(l,at.position.x-4890); };
    CHECK_NEAR(near.vertices[0].rgba[3],of(near.vertices[0]),1);
    CHECK(near.vertices[0].rgba[3] > 100 && near.vertices[0].rgba[3] < 160);
    lod.mesh = true;
    lod.visual->mesh_triangles = {{{-10,-5,0},{},0,0},{{10,5,0},{},255,0},{{0,0,5},{},128,255}};  // the size of a particle is 4
    const auto mesh = draw();
    CHECK(mesh.vertices.size() > 2);
    if (mesh.vertices.size() < 3) return;
    for (int k = 0; k < 2; ++k) CHECK_NEAR(mesh.vertices[k].rgba[3],of(mesh.vertices[k]),1);
    CHECK(mesh.vertices[1].rgba[3] > mesh.vertices[0].rgba[3]+80);
}

// A laser: the PC makes it narrower near the eye, never shorter. Each end has its own distance.
TEST(particle_beam_gets_narrower_near_the_eye) {
    Look l;
    CHECK(line_of(l,1) == 1);
    l.line = 250;
    CHECK(line_of(l,125) == .5f && line_of(l,250) == 1 && line_of(l,5000) == 1 && line_of(l,-5) == 0);
    auto p = fountain(0);
    auto& lod = p->slots[0].lods[0];
    lod.modules.pop_back();  // no speed: the corners stay 50 and 250 in front of the eye
    lod.mesh = true;
    lod.visual->mesh_triangles = {{{-25,-5,0},{},0,0},{{25,5,0},{},255,255},{{25,-5,0},{},255,0}};  // the size of a particle is 4
    const auto draw = [&] {
        lod.visual->material.look = std::make_shared<Look>(l);
        VisualSimulator s;
        auto view = looking(1);
        view.camera.origin = {4850,0,30};  // above it, else its one plane is seen from the edge
        s.look_from(view);
        s.advance({command(VisualAction::Activate,p)});
        for (int i = 0; i < 8; ++i) s.advance({command(VisualAction::Step)});
        VisualFrame frame;
        s.build(view,frame);
        return frame.vertices;
    };
    const auto beam = draw();
    l.line = 0;
    const auto plain = draw();
    CHECK(beam.size() > 2 && beam.size() == plain.size());
    if (beam.size() < 3 || beam.size() != plain.size()) return;
    for (int k = 0; k < 3; ++k) {
        CHECK_NEAR(beam[k].position.x,plain[k].position.x,1e-3);
        CHECK_NEAR(plain[k].position.y,k == 1 ? 20 : -20,1e-3);
        CHECK_NEAR(beam[k].position.y,plain[k].position.y*(k ? 1.f : 50/250.f),.02f);
    }
}

// A sheet of steam on a mesh: the PC shows less of it from the side, and nothing of a triangle that faces away.
TEST(particle_mesh_thins_towards_its_rim) {
    Look l;
    CHECK_NEAR(rim_of(l,0),1,1e-6);
    l.rim = 1.45f;
    CHECK_NEAR(rim_of(l,1),1,1e-6);
    CHECK_NEAR(rim_of(l,.6f),.42f,1e-5);
    CHECK_NEAR(rim_of(l,.2f),0,1e-6);
    CHECK_NEAR(rim_of(l,-1),0,1e-6);
    l.rim_power = 3;
    CHECK_NEAR(rim_of(l,.5f),1-1.45f*.125f,1e-6);

    auto p = fountain(0);
    auto look = std::make_shared<Look>();
    look->texture = "p000.vtex";
    look->rim = 1;
    look->two_sided = false;
    auto& lod = p->slots[0].lods[0];
    lod.mesh = true;
    lod.visual->material.look = look;
    lod.visual->material.texture = look->texture;
    const auto vertices = [&](Vec3 normal, Vec3 second) {
        lod.visual->mesh_triangles = {{{0,-50,0},{},0,0,normal},{{0,50,0},{},255,0,second},{{0,0,50},{},128,255,normal}};
        VisualSimulator sim;
        sim.look_from(looking(1));
        sim.advance({command(VisualAction::Activate,p)});
        for (int i = 0; i < 8; ++i) sim.advance({command(VisualAction::Step)});
        VisualFrame frame;
        sim.build(looking(1),frame);
        return frame.vertices;
    };
    const auto front = vertices({-1,0,0},{0,1,0});
    CHECK(!front.empty());
    if (front.empty()) return;
    CHECK(front[0].rgba[3] > 100 && front[1].rgba[3] < front[0].rgba[3]/8);
    CHECK(vertices({1,0,0},{1,0,0}).empty());
}

TEST(particle_look_shades_as_the_material) {
    Look l;
    l.picture = {2,1,0};
    l.strength = 1.5f;
    // Opacity .5 x .4 x 1.5 = .3 over a light of 1: .7 + .3 x own.
    auto c = shade(l,{.5f,.5f,.5f,.5f},{1,.5f,1,.4f},{1,1,1});
    CHECK_NEAR(c[0],1.f,1e-6);
    CHECK_NEAR(c[1],.7f+.3f*.25f,1e-6);
    CHECK_NEAR(c[2],.7f,1e-6);
    l.add = true;
    c = shade(l,{.5f,.5f,.5f,.5f},{1,.5f,1,.4f},{1,1,1});
    CHECK_NEAR(c[0],1.3f,1e-6);
    // The picture is eaten away: 1 - k x k of it, less k (1 - k), with k the alpha to the fifth.
    l = {};
    l.fade = Fade::Erode;
    CHECK_NEAR(cover(l,.5f).scale,1-.03125f*.03125f,1e-6);
    CHECK_NEAR(cover(l,.5f).offset,-.03125f*.96875f,1e-6);
    CHECK(shows(l,0) && shows(l,.9f) && !shows(l,1));
    l.fade = Fade::Once;
    CHECK(!shows(l,0) && shows(l,.01f));
    // A cutout: under its limit nothing, over it all, and half of it at the limit.
    l.fade = Fade::Full;
    l.clip = .4f;
    CHECK_NEAR(.4f*cover(l,1).scale+cover(l,1).offset,.5f,1e-6);
    l.clip = 0;
    // The light behind, through a grey glass.
    l.behind = {.5f,.5f,.5f};
    c = shade(l,{1,1,1,1},{1,1,1,1},{.8f,.4f,0});
    CHECK_NEAR(c[0],.4f,1e-6);
    CHECK_NEAR(c[1],.2f,1e-6);
}

TEST(particle_out_of_sight_costs_no_step_and_comes_back_full) {
    VisualSimulator always, sighted;
    const auto p = fountain(0);
    const auto run = [&](float facing, int ticks) {
        sighted.look_from(looking(facing));
        for (int i = 0; i < ticks; ++i) {
            always.advance({command(VisualAction::Step)});
            sighted.advance({command(VisualAction::Step)});
        }
    };
    always.advance({command(VisualAction::Activate,p)});
    sighted.advance({command(VisualAction::Activate,p)});
    run(-1,100);
    CHECK(always.stats().live >= 16 && always.stats().live <= 17);
    CHECK_EQ(sighted.stats().live,size_t(0));
    CHECK_EQ(sighted.stats().away,size_t(1));
    run(1,1);
    CHECK_EQ(sighted.stats().away,size_t(0));
    CHECK(sighted.stats().live >= 15 && sighted.stats().live <= 17);
    // The oldest and the youngest stand where they would have been.
    float low = 1e9f, high = 0;
    VisualSimulator::Sample s;
    for (size_t i = 0; sighted.sample(1,0,i,&s); ++i) {
        CHECK_NEAR(s.position.z,10*s.age,.01f);
        low = std::min(low,s.position.z), high = std::max(high,s.position.z);
    }
    CHECK(low < 1.5f && high > 18.5f);
    run(1,20);
    CHECK(sighted.stats().live+1 >= always.stats().live && sighted.stats().live <= always.stats().live+1);

    // One that ends while nobody looks has ended.
    VisualSimulator once;
    once.look_from(looking(-1));
    once.advance({command(VisualAction::Activate,fountain(1))});
    for (int i = 0; i < 100; ++i) once.advance({command(VisualAction::Step)});
    once.look_from(looking(1));
    once.advance({command(VisualAction::Step)});
    CHECK_EQ(once.stats().live,size_t(0));
}

// The rule of the PC, from its recordings: 7,474 effects in sight of three routes have the level that this gives.
TEST(particle_level_of_detail_follows_the_distance) {
    const std::vector<float> steam{0,2500,5000,7500};
    CHECK_EQ(level_at(steam,0),0);
    CHECK_EQ(level_at(steam,2499),0);
    CHECK_EQ(level_at(steam,2500),1);
    CHECK_EQ(level_at(steam,1e6f),3);
    CHECK_EQ(level_at({},100),0);
    CHECK_EQ(level_at({500,1000},10),0);

    // 8 births a second near, 2 a second from 2,500 units on. It is 5,000 units away.
    auto p = fountain(0);
    p->distances = {0,2500,9000};  // the emitter has two levels only: over 9,000 units it is back at the first
    auto far = p->slots[0].lods[0];
    far.rate.a = {2,2,2};
    p->slots[0].lods.push_back(far);
    const auto live = [&](bool by_distance, float x) {
        VisualSimulator s;
        s.look_from(looking(1));
        s.advance({command(VisualAction::Activate,p)});
        auto step = command(VisualAction::Step);
        step.by_distance = by_distance;
        step.pose.origin.x = x;
        for (int i = 0; i < 100; ++i) s.advance({step});
        return s.stats().live;
    };
    CHECK(live(false,5000) >= 16);
    CHECK(live(true,5000) >= 3 && live(true,5000) <= 5);
    CHECK(live(true,2000) >= 16);
    CHECK(live(true,9500) >= 16);

    // Out of sight it keeps the level that it had, and takes the one of its distance when it is seen again.
    VisualSimulator s;
    auto step = command(VisualAction::Step);
    step.by_distance = true;
    step.pose.origin = {};
    auto eye = looking(-1);
    eye.camera.origin = {4000,0,0};
    s.look_from(eye);
    s.advance({command(VisualAction::Activate,p)});
    for (int i = 0; i < 100; ++i) s.advance({step});
    CHECK(s.stats().live >= 3 && s.stats().live <= 5);
    auto away = looking(1);
    away.camera.origin = {2000,0,0};
    s.look_from(away);
    for (int i = 0; i < 100; ++i) s.advance({step});
    CHECK_EQ(s.stats().away,size_t(1));
    CHECK(s.stats().live <= 5);
    eye.camera.origin = {2000,0,0};
    s.look_from(eye);
    s.advance({step});
    for (int i = 0; i < 100; ++i) s.advance({step});
    CHECK(s.stats().live >= 15);
}

// A level that is switched off keeps its modules. Every stop and every return to sight sets the number of particles to 0.
TEST(particle_level_that_is_off_can_be_stopped) {
    auto p = fountain(0);
    Module orbit, push;
    orbit.kind = Kind::Orbit;
    push.kind = Kind::Acceleration;
    auto& l = p->slots[0].lods[0];
    l.modules.push_back(orbit);
    l.modules.push_back(push);
    l.enabled = false;
    VisualSimulator s;
    s.advance({command(VisualAction::Activate,p),command(VisualAction::Step),command(VisualAction::Kill)});
    s.look_from(looking(-1));
    for (int i = 0; i < 100; ++i) s.advance({command(VisualAction::Step)});
    s.look_from(looking(1));
    s.advance({command(VisualAction::Step)});
    CHECK_EQ(s.stats().live,size_t(0));
}

namespace {
// The console programs, step by step: shaders/particle_look_v.cg in float, particle_look_behind_f.cg in half.
float half(float x) {  // 11 bits of the number stay
    if (x == 0 || !std::isfinite(x)) return x;
    int e = 0;
    const float m = std::frexp(x,&e);
    return e < -13 ? std::ldexp(std::round(std::ldexp(x,24)),-24) : std::ldexp(std::round(m*2048)/2048,e);
}
float most(std::initializer_list<float> v) { return std::max(v); }
float decode_frame(float code) {
    return most({half(code/1023),half((code-32)/511.5f),half((code-64)/255.75f),half((code-128)/127.875f)});
}
float encode_frame(float x) {
    return std::clamp(std::min({half(x*(1023.f/255)),half(half(x*(511.5f/255))+32.f/255),half(half(x*(255.75f/255))+64.f/255),
                                half(half(x*(127.875f/255))+128.f/255)}),0.f,1.f);
}
std::array<int,3> console(const Look& l, float exposure, const std::array<uint8_t,4>& texel, const std::array<float,4>& particle,
                          const std::array<uint8_t,3>& frame) {
    float peak = 1;
    if (l.fade != Fade::Erode) while (presence(l.fade,particle[l.alpha_from]) > peak) peak *= 2;
    const auto steps = cover_steps(l,peak);
    const float k = std::round(std::clamp(presence(l.fade,particle[l.alpha_from])/peak,0.f,1.f)*255)/255;
    const float scale = half((steps[1] != 0 ? 1-k*k : k)*steps[0]*steps[2]), offset = half(steps[3]-steps[1]*k*(1-k)*steps[2]);
    float there[3], grey = 0;
    const float share[3] = {.3f,.59f,.11f};
    for (int c = 0; c < 3; ++c) there[c] = decode_frame(frame[c]), grey = half(grey+half(there[c]*share[c]));
    float cover = std::clamp(half(half(texel[3]/255.f*scale)+offset),0.f,1.f);
    cover = std::clamp(half(cover*half(l.opacity+half(half(l.opacity_behind/exposure)*grey))),0.f,1.f);
    std::array<int,3> out;
    for (int c = 0; c < 3; ++c) {
        const float tint = l.tint_picture ? particle[c] : 1, root = half(texel[c]/255.f), picture = half(root*root);
        float light = half(picture*half(l.picture[c]*exposure*tint));
        if (l.reads_light())
            light = half(light+half(there[c]*half(half(half(picture*half(tint))*half(l.picture_behind))+half(l.behind[c]*(l.tint_behind?particle[c]:1)))));
        const float sum = half(half(there[c]*half(1-half(cover*(l.add?0:1))))+half(cover*light));
        out[size_t(c)] = int(encode_frame(sum)*255+.5f);
    }
    return out;
}
}

// Every way to fade and to mix, over frames of every brightness: one step of 255 from the reference, two in very few.
TEST(particle_look_steps_of_the_console_match_the_reference) {
    uint32_t seed = 7;
    const auto next = [&] { seed = seed*196314165u+907633515u; return float(seed>>8)/16777216.f; };
    int worst = 0, far = 0;
    constexpr int count = 60000;
    for (int n = 0; n < count; ++n) {
        Look l;
        l.add = n&1;
        l.fade = Fade((n>>1)&3);
        l.tint_picture = n&8;
        l.tint_behind = n&16;
        if (n&32) l.strength = 1+next();
        if (n&64) l.clip = .2f+.4f*next();
        for (int c = 0; c < 3; ++c) l.picture[size_t(c)] = next()*1.5f;
        if (n&128) {
            l.picture_behind = next();
            for (auto& b : l.behind) b = next();
            l.opacity = .5f+.5f*next();
            l.opacity_behind = next();
        }
        const float exposure = .5f+next();
        std::array<uint8_t,4> texel;
        for (auto& t : texel) t = uint8_t(next()*256);
        std::array<uint8_t,3> frame;
        for (auto& f : frame) f = uint8_t(next()*256);
        std::array<float,4> particle{next(),next(),next(),next()};
        float peak = 1;
        if ((n&256) && l.fade != Fade::Erode) {  // some curves go over 1
            particle[3] *= 2.5f;
            while (presence(l.fade,particle[3]) > peak) peak *= 2;
        }
        // The vertex holds the presence in 8 bits, so give the reference an alpha that such a step can hold.
        if (l.fade != Fade::Full) {
            const float k = std::round(presence(l.fade,particle[3])/peak*255)/255*peak;
            particle[3] = l.fade == Fade::Once ? k : l.fade == Fade::Twice ? std::sqrt(k) : std::pow(k,.2f);
        }
        std::array<float,4> picture{0,0,0,texel[3]/255.f};
        Look::Rgb behind;
        for (size_t c = 0; c < 3; ++c) {
            picture[c] = texel[c]/255.f*texel[c]/255.f;
            const float code = frame[c];
            behind[c] = most({code/1023,(code-32)/511.5f,(code-64)/255.75f,(code-128)/127.875f})/exposure;
        }
        const auto want = shade(l,picture,particle,behind);
        const auto got = console(l,exposure,texel,particle,frame);
        for (size_t c = 0; c < 3; ++c) {
            const float x = want[c]*exposure;
            const float code = std::clamp(std::min({x*1023,x*511.5f+32,x*255.75f+64,x*127.875f+128}),0.f,255.f);
            const int off = std::abs(got[c]-int(code+.5f));
            worst = std::max(worst,off);
            far += off > 1;
        }
        // Where nothing covers it the frame keeps its value.
        auto nothing = l;
        nothing.strength = 0; nothing.fade = Fade::Once; nothing.clip = 0;
        const auto same = console(nothing,exposure,texel,particle,frame);
        CHECK(same[0] == frame[0] && same[1] == frame[1] && same[2] == frame[2]);
    }
    std::printf("particle looks in half: worst %d of 255, more than one step in %d of %d\n",worst,far,count*3);
    CHECK(worst <= 2 && far < count/10000);
}

// Smoke of 2 emitters: 40 broad sprites close together, and the same spread along the view.
TEST(particle_half_size_smoke_covers_its_sprites) {
    auto look = std::make_shared<Look>();
    look->texture = "smoke.vtex";
    look->picture = {1,1,1};
    look->fade = Fade::Once;
    VisualMaterial smoke{"smoke","smoke.vtex"};
    smoke.look = look;
    VisualView v;
    v.camera.axes[0] = {1,0,0}; v.camera.axes[1] = {0,1,0}; v.camera.axes[2] = {0,0,1};
    v.tan_half_vertical = .5f; v.aspect = 960.f/544;
    v.near = 10; v.far = 20000;
    const auto fill = [&](float apart, float size) {
        VisualFrame f;
        for (int i = 0; i < 40; ++i) {
            const Vec3 at{500+apart*float((i*7)%40),float(i%5)*4-8,float(i%3)*5};
            for (uint8_t k = 0; k < 4; ++k)
                f.vertices.push_back({{at.x,at.y+(k&1?size:-size),at.z+(k&2?-size:size)},{255,255,255,uint8_t(i)},0,0,k,0});
        }
        f.batches.push_back({&smoke,0,40});
        return f;
    };
    vita::SmokePlan plan;
    plan.reserve(VisualSimulator::quad_capacity);
    const auto* const storage = plan.sorted.data();
    auto equal = fill(0,120);
    const auto compare = [&](const VisualFrame& frame) {
        HalfPlan reference;
        reference.make(frame,v);
        plan.make(frame,v);
        CHECK(plan.sorted.data() == storage);
        CHECK_EQ(plan.parts.size(),reference.parts.size());
        CHECK_EQ(plan.taken.size(),reference.taken.size());
        CHECK_EQ(plan.sorted.size(),reference.sorted.size());
        for (size_t i = 0; i < reference.sorted.size(); ++i)
            CHECK_EQ(plan.sorted.at(i).rgba[3],reference.sorted[i].rgba[3]);
        for (size_t i = 0; i < reference.parts.size(); ++i) {
            const auto& a = plan.parts.at(i);
            const auto& b = reference.parts[i];
            CHECK(a.batch == b.batch && a.first == b.first && a.count == b.count);
            CHECK(a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h);
            CHECK(a.at_x == b.at_x && a.at_y == b.at_y && a.depth == b.depth && a.bright == b.bright);
        }
    };
    compare(equal);
    CHECK_EQ(plan.sorted.size(),equal.vertices.size());
    CHECK(plan.sorted.data() == storage);
    for (size_t q = 0; q < plan.sorted.size()/4; ++q)
        CHECK_EQ(plan.sorted[q*4].rgba[3],uint8_t(q));
    auto close = fill(1,120);
    compare(close);
    CHECK_EQ(plan.parts.size(),size_t(1));
    CHECK(plan.small+plan.quads < .4*plan.before);
    const auto& p = plan.parts.at(0);
    CHECK(p.w%HalfPlan::kTile == 0 && p.h%HalfPlan::kTile == 0 && p.at_x+p.w <= HalfPlan::kSide && p.at_y+p.h <= HalfPlan::kSide);
    float before = 1e9f;
    std::vector<bool> seen(40);
    for (size_t q = 0; q < 40; ++q) {
        const auto& corner = plan.sorted[q*4];
        CHECK(corner.position.x <= before);  // from far to near
        before = corner.position.x;
        seen[corner.rgba[3]] = true;
        for (size_t k = 0; k < 4; ++k) {
            const Vec3 at = plan.sorted[q*4+k].position;
            CHECK_EQ(int(plan.sorted[q*4+k].corner),int(k));
            const float x = std::clamp((at.y/(at.x*.5f*v.aspect)+1)*240,0.f,480.f), y = std::clamp((1-at.z/(at.x*.5f))*136,0.f,272.f);
            CHECK(x >= p.x+1 && x <= p.x+p.w-1 && y >= p.y+1 && y <= p.y+p.h-1);
        }
    }
    CHECK(std::all_of(seen.begin(),seen.end(),[](bool s) { return s; }));

    ParticleVertex join[4];
    join_corners(p,v,join);
    CHECK_NEAR((join[3].position.y/(join[3].position.x*.5f*v.aspect)+1)*240,float(p.x+p.w),.01f);
    CHECK_NEAR((1-join[3].position.z/(join[3].position.x*.5f))*136,float(p.y+p.h),.01f);
    CHECK_EQ(int(join[3].first)-int(join[0].first),p.w/HalfPlan::kTile);

    auto spread = fill(20,300);
    compare(spread);
    CHECK(plan.parts.size() != 1);  // one depth for 800 units would put smoke before a wall that stands in it
    for (size_t i = 0; i < plan.parts.size(); ++i) {
        const auto& a = plan.parts[i];
        for (size_t k = 0; k < i; ++k) {
            const auto& b = plan.parts[k];
            CHECK(a.at_x >= b.at_x+b.w || b.at_x >= a.at_x+a.w || a.at_y >= b.at_y+b.h || b.at_y >= a.at_y+a.h);
        }
    }
    auto little = fill(1,5);
    compare(little);
    CHECK(plan.parts.empty());
    look->clip = .5f;  // a hard edge: it stays in the frame
    compare(close);
    CHECK(plan.parts.empty());
}

// The two steps give what `shade` gives for one sprite. The PC draws the sprites of an emitter in one call, and all of them read the same
// copy of the frame, from before that call: so ten over each other are compared with `shade` on that copy, blended one by one.
TEST(particle_half_size_smoke_has_the_colours_of_the_whole) {
    Look looks[5];
    for (auto& l : looks) l.fade = Fade::Once, l.tint_behind = false;
    looks[0].picture = {.4f,.5f,.6f};
    looks[1].picture = {2,1.5f,1}, looks[1].add = true;
    looks[2].picture = {0,0,0}, looks[2].picture_behind = 1.6f, looks[2].opacity = 1.54f, looks[2].opacity_behind = -1.08f;  // water rings
    looks[3].picture = {.1f,.1f,.1f}, looks[3].picture_behind = 1.9f, looks[3].behind = {.4f,.4f,.4f}, looks[3].opacity = .94f, looks[3].opacity_behind = .12f;
    looks[4].picture = {0,0,0}, looks[4].behind = {4.9f,4.9f,4.9f}, looks[4].tint_behind = true;  // splash
    float worst = 0;
    for (const auto& l : looks) {
        VisualMaterial m{"smoke","smoke.vtex"};
        m.look = std::make_shared<Look>(l);
        VisualBatch batch{&m,0,2};
        CHECK(can_be_half(batch));
        for (const Look::Rgb behind : {Look::Rgb{.05f,.06f,.08f},Look::Rgb{.3f,.25f,.2f},Look::Rgb{.8f,.8f,.7f}}) for (int layers : {1,2,4,10}) {
            const float bright = 2;
            const auto h = half_look(l,bright);
            std::array<float,4> held{};
            auto whole = behind;
            const float c = l.picture == Look::Rgb{0,0,0} && l.picture_behind == 0 ? 1.f : .7f;  // its picture is white then
            for (int i = 0; i < layers; ++i) {
                const std::array<float,4> texel{c,c,c,.2f+.05f*float(i%4)}, particle{1.4f-.1f*float(i),.9f,.5f+.05f*float(i),.5f};
                const float o = std::clamp(texel[3]*particle[3]*(l.opacity+l.opacity_behind*brightness(behind)),0.f,1.f)*(l.add ? 0.f : 1.f);
                const auto lit = shade(l,texel,particle,behind);
                for (size_t k = 0; k < 3; ++k) whole[k] = whole[k]*(1-o)+lit[k]-behind[k]*(1-o);
                half_add(h,l.add,{c,c,c},texel[3]*particle[3],{particle[0],particle[1],particle[2]},bright,&held);
            }
            const auto got = half_join(h,held,behind);
            for (size_t k = 0; k < 3; ++k) {
                if (layers == 1) CHECK_NEAR(got[k],whole[k],1e-5);
                else worst = std::max(worst,std::fabs(got[k]-whole[k])/std::max(.1f,whole[k]));
            }
        }
    }
    std::printf("    ten layers: worst share %.3f\n",double(worst));
    CHECK(worst < .1f);
}
