// The waves on the water behind the menu: the name that carries them, and the graphs that are waves.
#include "../../tools/me_waves_material.h"
#include "test.h"

using namespace amr;
using namespace amr::me;
using graph::Op;

namespace {
// Two reads of one picture, each with its own tiles and speed, over a constant emission.
graph::Program water(int channel = 1, bool sum = false) {
    graph::Program p;
    p.textures = {nullptr};
    p.emission = p.constant(200);
    int side[2];
    const float tiles[2] = {25,15}, speed[2] = {.005f,.015f};
    for (int i = 0; i < 2; ++i) {
        const int uv = p.emit({Op::Coord,0,0,0,{tiles[i],tiles[i]}});
        side[i] = p.select(p.emit({Op::Sample,p.emit({Op::Pan,uv,0,0,{0,speed[i]}}),0}),i ? 7 : channel);
    }
    p.coverage = p.emit({sum ? Op::Add : Op::Multiply,side[0],side[1]});
    p.color = p.emit({Op::Multiply,p.emission,p.coverage});
    return p;
}
}  // namespace

TEST(me_waves_match_and_survive_the_name) {
    const auto m = waves::match(water());
    CHECK(m.has_value());
    if (!m) return;
    CHECK(m->light[0] == 200);
    CHECK((m->sheet.first == waves::Side{25,25,0,.005f}));
    CHECK((m->sheet.second == waves::Side{15,15,0,.015f}));
    const auto name = waves::name("UI_City.Water",m->sheet);
    CHECK(waves::read(name) == m->sheet);
    CHECK(!waves::read("UI_City.Water"));
    CHECK(!waves::read("UI_City.Water@4:selected=1/0"));
}

TEST(me_waves_refuse_another_graph) {
    CHECK(!waves::match(water(1,true)));  // a sum, not a product
    CHECK(!waves::match(water(2)));       // another channel
    auto two = water();
    two.textures.push_back(nullptr);
    CHECK(!waves::match(two));
}

TEST(me_waves_keep_their_place_after_hours) {
    const auto at = waves::placed({25,25,0,.015f},36000.5);
    CHECK(at[0] == 25 && at[2] == 0);
    CHECK(std::fabs(at[3]-float(double(.015f)*36000.5-540)) < 1e-6f);
    const auto back = waves::placed({1,1,-.25f,0},1);
    CHECK(back[2] == .75f);
}
