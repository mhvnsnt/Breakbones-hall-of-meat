#include "test.h"
#include "../../tools/me_image_check.h"

namespace {
using namespace amr;
using namespace amr::me::image_check;

// A wall filling the view at 100 units, and a card in front of it at 50.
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
        m.name = x == 100 ? "Wall" : "Card";
        m.flags = vita::kMaterialTwoSided | vita::SceneMaterial::kBaseTint;
        std::fill_n(m.loi_color, 3, x == 100 ? .25f : 0.f);
        if (x == 50) m.flags |= vita::kMaterialModulate;
        s.materials.push_back(m);
    }
    return s;
}
const Texels& no_texture(int) { static const Texels t; return t; }
}  // namespace

TEST(me_image_check_names_what_hides_the_wall) {
    Camera cam;
    cam.gamma = 2;
    auto scene = room();
    const std::vector<float> pc(32 * 18 * 3, .5f);  // sqrt(0.25)

    // A card whose gain could not be cooked multiplies the wall by black.
    scene.materials[1].loi_color[0] = -1;
    scene.materials[1].loi_color[1] = 49;
    auto frame = shade(scene, no_texture, cam, 32, 18);
    CHECK(frame.complete(0));
    CHECK_EQ(frame.layers[0].size(), size_t(2));
    CHECK_NEAR(frame.rgb[0], 0, 1.e-4f);
    auto found = compare(scene, frame, cam, pc, 1);
    CHECK_EQ(found.size(), size_t(1));
    CHECK(found[0].material == "Card");
    CHECK(found[0].through == "Card > Wall");
    CHECK_NEAR(found[0].error, .5f, 1.e-3f);

    // With its real gain it leaves the wall alone at that depth.
    scene.materials[1].loi_color[0] = .01f;
    scene.materials[1].loi_color[1] = 60;
    frame = shade(scene, no_texture, cam, 32, 18);
    CHECK_NEAR(frame.rgb[0], .25f, 1.e-4f);
    CHECK_NEAR(compare(scene, frame, cam, pc, 1)[0].error, 0, 1.e-3f);
}

TEST(me_image_check_applies_exposure_and_ignores_open_sky) {
    Camera cam;
    cam.gamma = 2;
    cam.exposure = 4;
    auto scene = room();
    scene.draws.pop_back();
    const std::vector<float> pc(32 * 18 * 3, 1.f);
    CHECK_NEAR(compare(scene, shade(scene, no_texture, cam, 32, 18), cam, pc, 1)[0].error, 0, 1.e-3f);
    CHECK(compare(scene, shade(scene, no_texture, cam, 32, 18), cam, pc, 100000).empty());
    cam.yaw = 3.14159f;  // nothing on that side
    CHECK(compare(scene, shade(scene, no_texture, cam, 32, 18), cam, pc, 1).empty());
}

// The last pass of the PC: a wall of .36 has .6 before the curve, and this curve makes .7 of it.
TEST(me_image_check_goes_through_the_colour_curve_of_the_camera) {
    Camera cam;
    cam.gamma = 2;
    auto scene = room();
    scene.draws.pop_back();
    std::fill_n(scene.materials[0].loi_color, 3, .36f);
    MePostSettings curve;
    for (auto& row : curve.slope) std::fill_n(row, 3, 2.f);
    for (auto& row : curve.intercept) std::fill_n(row, 3, -.5f);
    const std::vector<float> pc(32 * 18 * 3, .7f);
    const auto frame = shade(scene, no_texture, cam, 32, 18);
    CHECK_NEAR(compare(scene, frame, cam, pc, 1)[0].error, .1f, 1.e-3f);
    CHECK_NEAR(compare(scene, frame, cam, pc, 1, &curve)[0].error, 0, 1.e-3f);
    CHECK_NEAR(compare(scene, frame, cam, pc, 1, &curve)[0].ours[1], .7f, 1.e-3f);

    // The exposure comes before the curve: a quarter of the light at four times the exposure is the same picture.
    std::fill_n(scene.materials[0].loi_color, 3, .09f);
    cam.exposure = 4;
    CHECK_NEAR(compare(scene, shade(scene, no_texture, cam, 32, 18), cam, pc, 1, &curve)[0].error, 0, 1.e-3f);
}

// The PC adds the haze after the scene, by the depth of the solid surface (0x012cd960).
TEST(me_image_check_adds_the_haze_toward_the_sun) {
    Camera cam;
    cam.gamma = 2;
    auto scene = room();
    scene.materials[1].loi_color[0] = .01f;  // the card lets the wall through
    scene.materials[1].loi_color[1] = 60;
    MeHaze haze;
    haze.on = true;
    haze.sun[0] = 1.e6f;  // straight ahead
    haze.color[0] = 1, haze.color[1] = .5f;
    haze.angle_curve = haze.distance_curve = 1;
    haze.distance_divider = 1000;
    haze.angle_high = haze.close_high = haze.far_high = haze.multiplier = 1;
    haze.far_distance = 5000;
    auto frame = shade(scene, no_texture, cam, 33, 19);
    const int middle = 9 * 33 + 16, corner = 0;
    add_haze(haze, cam, frame);
    // 100 units of 1,000, although the card stands at 50. The corner looks 49 degrees aside: longer ray, less sun, the same product.
    CHECK_NEAR(frame.rgb[middle * 3], .35f, 1.e-4f);
    CHECK_NEAR(frame.rgb[middle * 3 + 1], .30f, 1.e-4f);
    CHECK_NEAR(frame.rgb[middle * 3 + 2], .25f, 1.e-4f);
    CHECK_NEAR(frame.rgb[corner * 3], .35f, 1.e-4f);

    haze.sun[0] = -1.e6f;  // behind her
    frame = shade(scene, no_texture, cam, 33, 19);
    add_haze(haze, cam, frame);
    CHECK_NEAR(frame.rgb[middle * 3], .25f, 1.e-4f);
}

namespace {
// A decal in the plane of a wall of that light. The picture holds the root of the factor (vita/decal.h).
vita::SceneData wall_with_decal(float light, uint32_t kind) {
    auto s = room();
    for (size_t i = 4; i < 8; ++i) s.vertices[i].x = 100;
    std::fill_n(s.materials[0].loi_color, 3, light);
    s.materials[1].name = "Decal";
    s.materials[1].flags = vita::kMaterialTwoSided | vita::kMaterialModulate;
    s.materials[1].texture_index = 0;
    s.draws[1].flags |= vita::kSceneDecal | kind;
    return s;
}
Texels picture(float rgb, float alpha) {
    Texels t;
    t.w = t.h = 1;
    t.rgba = {rgb, rgb, rgb, alpha};
    return t;
}
Surface judged(const vita::SceneData& scene, const Texels& t, float pc) {
    Camera cam;
    cam.gamma = 2;
    const auto frame = shade(scene, [&](int) -> const Texels& { return t; }, cam, 32, 18);
    const auto found = compare(scene, frame, cam, std::vector<float>(32 * 18 * 3, pc), 1);
    CHECK_EQ(found.size(), size_t(1));  // the decal owns every pixel of its wall
    return found.empty() ? Surface{} : found[0];
}
constexpr float kRed = .15f, kHalf = .70710678f;  // the limit of the tool; the root of a half
}  // namespace

TEST(me_image_check_decal_darkens_its_wall) {
    // A factor of .49 on a wall of .8.
    const auto scene = wall_with_decal(.8f, 0);
    const float pc = std::sqrt(.8f * .49f);
    const auto good = judged(scene, picture(.7f, 1), pc);
    CHECK(good.material == "Decal");
    CHECK(good.through == "Decal > Wall");
    CHECK(good.error < .03f);
    CHECK(judged(scene, picture(.7f * kHalf, 1), pc).error > kRed);  // cooked with half the factor

    // The picture is read as stored: the curve of its format is not for a root.
    auto srgb = picture(std::pow((.7f + .055f) / 1.055f, 2.4f), 1);
    srgb.srgb = true;
    CHECK_NEAR(judged(scene, srgb, pc).error, good.error, 1.e-3f);
}

TEST(me_image_check_decal_brightens_its_wall) {
    // White letters: a factor of 1.44 on a wall of .25. The alpha holds the part that all colours share.
    const auto scene = wall_with_decal(.25f, vita::kSceneDecalBrightens);
    const float pc = std::sqrt(.25f * 1.44f);
    CHECK(judged(scene, picture(.2f, 1), pc).error < .03f);
    CHECK(judged(scene, picture(.2f, 0), pc).error > kRed);                  // the alpha is lost
    CHECK(judged(scene, picture(.2f * kHalf, kHalf), pc).error > kRed);  // cooked with half the factor

    // What stands before the wall hides the decal too.
    auto hidden = scene;
    for (size_t i = 4; i < 8; ++i) hidden.vertices[i].x = 101;
    Camera cam;
    const auto t = picture(.2f, 1);
    CHECK_EQ(shade(hidden, [&](int) -> const Texels& { return t; }, cam, 32, 18).layers[0].size(), size_t(1));
}
