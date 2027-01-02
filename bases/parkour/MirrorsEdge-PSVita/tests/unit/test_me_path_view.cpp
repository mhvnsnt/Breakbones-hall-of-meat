#include "test.h"
#include "../../tools/me_path_view.h"

namespace {
using namespace amr;
using namespace amr::me::path_view;
using me::beam::encode;
using me::beam::decode;

// A grey wall at 100 units that fills the view, and a black card in front of it at 50.
vita::SceneData room() {
    vita::SceneData s;
    for (float x : {100.f, 50.f}) {
        for (auto [y, z] : {std::pair{-900.f, -900.f}, {900.f, -900.f}, {900.f, 900.f}, {-900.f, 900.f}}) {
            vita::SceneVertex v;
            v.x = x; v.y = y; v.z = z;
            s.vertices.push_back(v);
        }
        for (uint16_t i : {0, 1, 2, 0, 2, 3}) s.indices.push_back(i);
        vita::SceneDraw d;
        d.first_index = uint32_t(s.indices.size() - 6);
        d.index_count = 6;
        d.first_vertex = uint32_t(s.vertices.size() - 4);
        d.vertex_count = 4;
        d.material_index = int(s.draws.size());
        s.draws.push_back(d);
        vita::SceneMaterial m;
        m.flags = vita::kMaterialTwoSided | vita::SceneMaterial::kBaseTint;
        std::fill_n(m.loi_color, 3, x == 100 ? .25f : .1f);
        s.materials.push_back(m);
    }
    return s;
}
Geometry whole(const vita::SceneData& s) { return {s.draws, {s.indices.begin(), s.indices.end()}}; }

Chain flat(int size, float value) {
    Chain c;
    for (; size; size /= 2) c.levels.push_back({size, size, std::vector<float>(size_t(size) * size * 4, value)});
    return c;
}
}  // namespace

TEST(me_path_view_emission_fades_without_lamps) {
    auto scene = room();
    auto& m = scene.materials[1];
    m.flags = vita::kMaterialTwoSided | vita::kMaterialVertexLight;
    scene.draws[1].flags = vita::scene_channel_flags(2048);
    auto effect = std::make_shared<vita::SurfaceEffect>();
    effect->emission.texture = 0;
    effect->emission.rate = .01f;
    m.surface = effect;
    const auto mask = flat(4,.5f);
    View view;
    const auto red = [&] {
        auto p = draw(scene, whole(scene), [&](int) -> const Chain& { return mask; }, view, 31, 17);
        return p.rgb[(8*31+15)*3];
    };
    const float glow = decode_srgb(.5f)*.6f;
    CHECK_NEAR(red(), glow, .0001f);
    effect->emission.rate = .025f;
    CHECK_NEAR(red(), 0.f, .0001f);
    effect->emission.rate = .005f;
    CHECK_NEAR(red(), decode_srgb(.5f)*.8f, .0001f);
}

TEST(me_path_view_adds_light_in_the_frame_of_the_console) {
    auto scene = room();
    scene.materials[1].flags |= vita::kMaterialAdditive;
    CHECK(scene.materials[1].has_added_light());
    const Chain none;
    View view;
    view.exposure = 2;
    auto p = draw(scene, whole(scene), [&](int) -> const Chain& { return none; }, view, 32, 18);
    CHECK_NEAR(p.depth[0], 100, 1e-3f);
    CHECK_EQ(int(p.added[0]), 1);
    // .25 and .1 of light at exposure 2: a linear sum, although the frame is encoded.
    CHECK_NEAR(p.rgb[0], .35f, 1e-4f);
    // The screen value of the last pass.
    CHECK_NEAR(p.at(view, 0, 0), std::sqrt(.7f), 1e-4f);

    // A card that is only transparent mixes the encoded colours.
    scene.materials[1].flags = vita::kMaterialTwoSided | vita::SceneMaterial::kBaseTint |
                               vita::kMaterialTranslucent | vita::kMaterialConstantOpacity;
    p = draw(scene, whole(scene), [&](int) -> const Chain& { return none; }, view, 32, 18);
    const float a = scene.materials[1].opacity();
    CHECK_NEAR(p.rgb[0], decode(encode(.2f) * a + encode(.5f) * (1 - a)) / 2, 1e-4f);
    CHECK_EQ(int(p.added[0]), 0);
}

TEST(me_path_view_beam_fades_before_a_wall_that_its_room_knows) {
    // A flat beam in front of the wall. The cook measured 50 units to it.
    auto scene = room();
    const me::beam::Light light{me::beam::Kind::Cone, 100, 200, 1};
    scene.materials[1].flags |= vita::kMaterialAdditive | vita::kMaterialVertexLight | *me::beam::pack(light);
    scene.materials[1].texture_index = 0;
    CHECK(scene.materials[1].is_beam());
    const auto measure = [&](float room) {
        me::beam::Corner c;
        c.normal = {-1, 0, 0};
        c.tangent = {0, 1, 0};
        c.room = {800, room, 800, 800, 800, 800};
        const auto bytes = me::beam::pack(c);
        for (int i = 4; i < 8; ++i) std::copy(bytes.begin(), bytes.end(), reinterpret_cast<uint8_t*>(&scene.vertices[i]) + 12);
    };
    const auto chain = flat(4, 1.f);
    const auto textures = [&](int) -> const Chain& { return chain; };
    const auto pixel = [&](bool true_depth) {  // off the diagonal, which belongs to both triangles
        View view;
        view.true_depth = true_depth;
        return draw(scene, whole(scene), textures, view, 33, 19).rgb[(9 * 33 + 12) * 3];
    };
    measure(52);
    const float exact = pixel(true);
    CHECK_NEAR(exact, .25f + .1f * .2f * .5f, 1e-4f);  // 40 of 200 from the eye, 50 of 100 to the wall
    CHECK_NEAR(pixel(false), exact, 1e-3f);
    // A corner behind the wall gets no light, whatever is behind the wall.
    measure(-40);
    CHECK_NEAR(pixel(false), .25f, 1e-4f);
}

TEST(me_path_view_picks_the_mip_of_a_console_pixel) {
    Chain c;
    for (int size : {8, 4, 2}) c.levels.push_back({size, size, std::vector<float>(size_t(size) * size * 4, float(size))});
    const float still[2] = {0, 0}, two[2] = {2 / 8.f, 0};
    float out[4];
    c.sample(.3f, .3f, still, still, out);
    CHECK_NEAR(out[0], 8, 1e-5f);
    c.sample(.3f, .3f, two, still, out);
    CHECK_NEAR(out[0], 4, 1e-5f);
}

TEST(me_path_view_tells_the_steps_of_the_waves_with_their_tiles) {
    auto scene = room();
    auto& m = scene.materials[1];
    m.flags |= vita::kMaterialAdditive;
    m.texture_index = 0;
    for (size_t i = 4; i < 8; ++i) scene.vertices[i].u = float_to_half(scene.vertices[i].y / 900), scene.vertices[i].v = float_to_half(scene.vertices[i].z / 900);
    const Chain c = flat(64, 1);
    const auto longest = [&](const std::string& name) {
        m.name = name;
        float most = 0;
        draw(scene, whole(scene), [&](int) -> const Chain& { return c; }, View{}, 32, 18, 960, {},
             [&](const TextureFragment& f) { most = std::max(most, f.longer); });
        return most;
    };
    const float plain = longest("water");
    CHECK(plain > 0);
    // The read with the smaller steps picks the picture, on whichever side it is.
    CHECK_NEAR(longest(me::waves::name("water", {{3, 3, 0, 0}, {5, 5, 0, 0}})), 3 * plain, 1e-3f * plain);
    CHECK_NEAR(longest(me::waves::name("water", {{5, 5, 0, 0}, {3, 3, 0, 0}})), 3 * plain, 1e-3f * plain);
}
