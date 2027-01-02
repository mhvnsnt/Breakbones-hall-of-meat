#include "test.h"
#include "temp_dir.h"

#include "core/mesh.h"
#include <filesystem>
#include <tuple>
#include <cstdlib>
#include "../../tools/me_mirror_rows.h"

#include "../../tools/me_mirror_cook.h"
#include "vita/level_resident.h"

namespace {
using namespace amr;
using namespace amr::vita;

// A cube of one colour per side, so that a wrong side shows.
MeCubeImage sides() {
    MeCubeImage c;
    const float colours[6][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 0}, {.25f, .25f, .25f}, {1, 1, 1}};
    for (int f = 0; f < 6; ++f) {
        c.faces[f].side = 8;
        c.faces[f].pixels.assign(64, {colours[f][0], colours[f][1], colours[f][2]});
    }
    return c;
}

MirrorFile whole() {
    MirrorFile f;
    f.sources.resize(2);
    f.skies = {{8, 2, 0, 40}};
    f.looks.resize(1);
    f.levels["Town"] = {3, 10, {{1, 0}}};
    f.levels["Town"].frames.resize(10);
    f.levels["Town"].frames.back().turn[3] = 127;
    f.sky_bytes = 40;
    return f;
}
// As the vertex program: the eye in the frame of the surface, mirrored.
std::array<float, 3> seen(const MirrorFrame& f, const float to[3]) {
    float q[4], v[3], c[3];
    float norm = 0;
    for (int k = 0; k < 4; ++k) norm += f.turn[k] * f.turn[k];
    const float inv = 1.f / std::sqrt(std::max(norm, 1.e-8f * 127 * 127));
    for (int k = 0; k < 4; ++k) q[k] = f.turn[k] * inv;
    for (int k = 0; k < 3; ++k) c[k] = q[(k + 1) % 3] * to[(k + 2) % 3] - q[(k + 2) % 3] * to[(k + 1) % 3] - q[3] * to[k];
    for (int k = 0; k < 3; ++k) v[k] = to[k] + 2 * (q[(k + 1) % 3] * c[(k + 2) % 3] - q[(k + 2) % 3] * c[(k + 1) % 3]);
    return {-v[0], q[3] < 0 ? v[1] : -v[1], std::abs(v[2])};
}
std::string mirror_path(const char* name) { return (std::filesystem::temp_directory_path() / name).string(); }
}  // namespace

TEST(me_mirror_zero_turn_has_the_identity_frame) {
    const float eye[3] = {2, -3, -4};
    const auto direction = seen(MirrorFrame{}, eye);
    CHECK_EQ(direction[0], -2.f);
    CHECK_EQ(direction[1], 3.f);
    CHECK_EQ(direction[2], 4.f);
}

TEST(me_mirror_each_direction_in_front_has_one_place) {
    for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
        float d[3], back[2];
        mirror_direction((x + .5f) / 16, (y + .5f) / 16, d);
        CHECK(d[2] >= 0);
        CHECK_NEAR(d[0] * d[0] + d[1] * d[1] + d[2] * d[2], 1, 1e-5f);
        mirror_place(d, back);
        CHECK_NEAR(back[0], (x + .5f) / 16, 1e-5f);
        CHECK_NEAR(back[1], (y + .5f) / 16, 1e-5f);
    }
    const float straight[3] = {0, 0, 1}, along[3] = {1, 0, 0};
    float at[2];
    mirror_place(straight, at);
    CHECK_NEAR(at[0], .5f, 1e-6f);
    mirror_place(along, at);
    CHECK_NEAR(at[0], 1, 1e-6f);  // the rim of the half is the rim of the picture
    CHECK_NEAR(at[1], 1, 1e-6f);
}

TEST(me_mirror_projection_preserves_the_sample_coordinates) {
    // Include cancellation on each diagonal, the horizon and the zero-length guard.
    unsigned changed = 0;
    for (int i = -512; i <= 512; ++i) for (int j = -512; j <= 512; ++j)
        for (float z : {0.f, 1.e-6f, 1.f, 1.e5f}) {
            const float d[] = {float(i), float(j), z};
            const float sum = std::max(std::abs(d[0]) + std::abs(d[1]) + z, .00001f);
            const float x = d[0] / sum, y = d[1] / sum;
            const float before[] = {(x+y)*.5f+.5f, (x-y)*.5f+.5f};
            float after[2];
            mirror_place(d, after);
            changed += std::memcmp(before, after, sizeof after) != 0;
        }
    CHECK_EQ(changed, 0u);
}

// What the pixel program makes of the picture for one direction.
float shown(const me::mirror::Seen& s, const float d[3], float colour, int k) {
    TextureMip mip;
    mip.width = mip.height = int(s.sky.side);
    mip.data.assign(s.bytes.begin(), s.bytes.begin() + s.sky.side * s.sky.side / 2);
    std::vector<uint8_t> rgba;
    std::string why;
    if (!decode_texture_mip(mip, TextureFormat::DXT1, &rgba, &why)) return -1;
    float uv[2];
    mirror_place(d, uv);
    const auto at = [&](float x) { return size_t(std::min(x * s.sky.side, s.sky.side - 1.f)); };
    const float root = rgba[(at(uv[1]) * s.sky.side + at(uv[0])) * 4 + k] / 255.f;
    return colour + (s.look.at[k] + s.look.by[k] * colour) * (root * root - s.look.mean[k]);
}

TEST(me_mirror_picture_shows_what_the_material_makes_of_the_light) {
    // As the golden tower: the square of the light, partly grey, in a tint, times a mask; and a Fresnel term of power 2.
    const float tint[3] = {1, .875f, .54f}, mean[3] = {.3f, .3f, .4f};
    const auto material = [&](const float c[3], float bend, float mask, int k) {
        const float two[3] = {2 * c[0] * c[0], 2 * c[1] * c[1], 2 * c[2] * c[2]};
        const float grey = .3f * two[0] + .59f * two[1] + .11f * two[2];
        return .05f + mask * tint[k] * (two[k] + (grey - two[k]) * .6f) * (.2f + bend);
    };
    const float masks[4] = {.1f, .3f, .6f, 1};
    std::vector<float> baked;
    for (float m : masks) for (int k = 0; k < 3; ++k) baked.push_back(material(mean, .5f, m, k));
    const auto s = me::mirror::see(me::mirror::half_of(sides(), 256), [&](const std::array<float, 4>& light, std::vector<float>& to) {
        to.clear();
        for (float m : masks) for (int k = 0; k < 3; ++k) to.push_back(material(light.data(), (1 - light[3]) * (1 - light[3]), m, k));
    }, baked);
    CHECK_EQ(int(s.sky.levels), 7);
    CHECK_EQ(int(s.bytes.size()), (4096 * 16 + 4096 * 4 + 4096 + 1024 + 256 + 64 + 16) / 2);
    CHECK_EQ(int(s.sky.bytes), int(s.bytes.size()));
    CHECK_NEAR(s.left, 0, 1e-2f);  // here every place is the same line of its colour
    const MeCubeImage cube = sides();
    for (const auto& way : {std::array<float, 3>{0, 0, 1}, {.95f, .05f, .3f}, {-.95f, .05f, .3f}, {.05f, .95f, .3f}, {.05f, -.95f, .3f}}) {
        const float size = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]), d[3] = {way[0] / size, way[1] / size, way[2] / size};
        const auto c = cube.sample({d[0], d[1], d[2]});
        for (int i = 0; i < 4; ++i) for (int k = 0; k < 3; ++k)
            CHECK_NEAR(shown(s, d, baked[size_t(i) * 3 + k], k), material(c.data(), (1 - d[2]) * (1 - d[2]), masks[i], k), .03f);
    }
}

TEST(me_mirror_frame_follows_the_picture_of_the_surface) {
    // A wall that looks along -X. U runs along +Y, V down; then the same with U turned round.
    for (const float turn : {1.f, -1.f}) {
        const double normal[3] = {-1, 0, 0}, tangent[3] = {0, turn, 0};
        const auto v = me::mirror::turn(normal, tangent, turn);
        {
            // Normal x tangent = (0, 0, -turn); V grows downwards, so the second axis of the picture is that or its opposite.
            CHECK(turn > 0 ? v.turn[3] > 0 : v.turn[3] < 0);
            const float straight[3] = {-1, 0, 0}, along[3] = {0, turn, 0}, down[3] = {0, 0, -1};
            for (int k = 0; k < 3; ++k) {
                CHECK_NEAR(seen(v, straight)[k], k == 2, .02f);
                CHECK_NEAR(seen(v, along)[k], k == 0 ? -1 : 0, .02f);  // the shader gives the mirrored eye
                CHECK_NEAR(seen(v, down)[k], k == 1 ? -1 : 0, .02f);
            }
        }
    }
}

TEST(me_mirror_frame_of_any_surface_is_a_turn) {
    // Normals and pictures in many directions: the axes must come back within what a byte can hold.
    for (int n = 0; n < 200; ++n) {
        const float z = 1 - 2 * (n + .5f) / 200, a = n * 2.4f, ring = std::sqrt(1 - z * z), c[3] = {ring * std::cos(a), ring * std::sin(a), z};
        const float other[3] = {std::sin(n * 1.7f), std::cos(n * 1.1f), .3f}, along = other[0] * c[0] + other[1] * c[1] + other[2] * c[2];
        float t[3], b[3];
        for (int k = 0; k < 3; ++k) t[k] = other[k] - along * c[k];
        const float size = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
        if (size < .2f) continue;
        for (float& x : t) x /= size;
        const float side = n % 2 ? 1.f : -1.f;
        for (int k = 0; k < 3; ++k) b[k] = side * (c[(k + 1) % 3] * t[(k + 2) % 3] - c[(k + 2) % 3] * t[(k + 1) % 3]);
        const double normal[3] = {c[0] * 3, c[1] * 3, c[2] * 3}, tangent[3] = {t[0] + .2 * c[0], t[1] + .2 * c[1], t[2] + .2 * c[2]};
        const auto f = me::mirror::turn(normal, tangent, side);
        for (int k = 0; k < 3; ++k) {
            CHECK_NEAR(seen(f, c)[k], k == 2, .03f);
            CHECK_NEAR(seen(f, t)[k], k == 0 ? -1 : 0, .03f);
            CHECK_NEAR(seen(f, b)[k], k == 1 ? -1 : 0, .03f);
        }
    }
}

TEST(me_mirror_file_comes_back_and_a_bad_one_is_refused) {
    const auto path = mirror_path("me_mirror_test.mirror");
    std::vector<uint8_t> pictures(40, 7);
    CHECK(whole().write(path, pictures));
    MirrorFile f;
    CHECK(f.open(path));
    if (!(f.open(path))) return;
    CHECK_EQ(int(f.levels.at("Town").vertices), 10);
    CHECK_EQ(int(f.levels.at("Town").rows.at(0).material), 1);
    std::vector<uint8_t> p(40);
    CHECK(f.load(p.data()));
    CHECK(p == pictures);
    MirrorFrame frames[10]{};
    CHECK(!f.read_frames("Town",frames,9));
    CHECK(!f.read_frames("Unknown",frames,10));
    CHECK(f.read_frames("Town",frames,10));
    CHECK_EQ(int(frames[9].turn[3]),127);
    CHECK(!f.load(p.data()));  // once
    const auto refused = [&](auto change) {
        auto bad = whole();
        change(bad);
        return !bad.write(path, std::vector<uint8_t>(bad.sky_bytes));
    };
    CHECK(refused([](MirrorFile& b) { b.levels["Town"].rows[0].look = 1; }));
    CHECK(refused([](MirrorFile& b) { b.levels["Town"].rows[0].material = 3; }));
    CHECK(refused([](MirrorFile& b) { b.skies[0].bytes = 32; }));
    CHECK(refused([](MirrorFile& b) { b.looks[0].sky = 1; }));
    // A file that ends too early.
    CHECK(whole().write(path, pictures));
    std::filesystem::resize_file(path, std::filesystem::file_size(path) - 1);
    CHECK(f.open(path));
    if (!(f.open(path))) return;
    CHECK(!f.load(p.data()));
    f = {};
    std::filesystem::remove(path);
}

TEST(me_mirror_frames_stay_with_the_validated_file) {
    const amrtest::TempDir dir("me-mirror-XXXXXX");
    const auto path = dir.path + "/levels.mirror";
    auto writer = whole();
    constexpr char other_name[] = "Another_level_with_a_long_directory_name";
    auto& other = writer.levels[other_name];
    other.vertices = 1;
    other.frames.resize(1);
    other.frames.front().turn[0] = -12;
    std::vector<uint8_t> sky(writer.sky_bytes, 7);
    CHECK(writer.write(path, sky));
    MirrorFile reader;
    MirrorFrame frames[10]{};
    CHECK(reader.open(path));
    CHECK(!reader.read_frames("Town", frames, 10));
    CHECK(reader.load(sky.data()));
    // A replacement loose file must not supply frames for the previous tables.
    CHECK(std::filesystem::remove(path));
    writer.levels["Town"].frames.back().turn[3] = 42;
    CHECK(writer.write(path, sky));
    CHECK(reader.read_frames("Town", frames, 10));
    CHECK_EQ(int(frames[9].turn[3]), 127);
    CHECK(reader.read_frames(std::string_view(other_name), frames, 1));
    CHECK_EQ(int(frames[0].turn[0]), -12);
    CHECK(reader.open(path));
    CHECK(!reader.read_frames("Town", frames, 10));
    CHECK(reader.load(sky.data()));
    CHECK(reader.read_frames("Town", frames, 10));
    CHECK_EQ(int(frames[9].turn[3]), 42);
    std::filesystem::resize_file(path, std::filesystem::file_size(path) - 1);
    CHECK(!reader.read_frames("Town", frames, 10));
    CHECK(reader.open(path));
    CHECK(!reader.load(sky.data()));
    CHECK(!reader.read_frames(other_name, frames, 1));
}

TEST(me_mirror_wet_floor_and_glass_reconstruct_the_graph_from_bc1) {
    using namespace amr::me::graph;
    const auto half = me::mirror::half_of(sides(),64);
    Probe probe;
    auto& p = probe.program;
    const auto cube = p.emit({Op::Cube,0,0,0,scalar(.18f),4});
    const auto f = p.emit({Op::Fresnel,0,0,0,{3}});
    const auto coat = p.emit({Op::Multiply,cube,f});
    p.color = p.emit({Op::Add,p.constant(.1f),coat});
    p.alpha = p.emit({Op::Lerp,p.constant(.1f),p.constant(.2f),f});
    probe.places.resize(1);
    probe.vertex.push_back(scalar(1));
    std::vector<Vec> reg;
    CHECK(p.evaluate({}, {}, reg));
    const float baked = reg.at(p.color)[0];
    CHECK_NEAR(baked,.19f,1e-6f);
    const auto picture = me::mirror::response(probe,{&half});
    const float front[] = {0,0,1}, outside[] = {.96f,0,.28f};
    CHECK_NEAR(shown(picture,front,baked,0),.1f,.01f);
    CHECK_NEAR(shown(picture,outside,baked,0),.1f+std::pow(.72f,3),.055f);
    CHECK_NEAR(shown(picture,outside,baked,1),.1f,.01f);
    const auto* opacity = picture.look.opacity;
    CHECK_NEAR(opacity[0]+opacity[1]*std::pow(.72f,opacity[2]),.1f+.1f*std::pow(.72f,3),1e-5f);

    // In a metal the cube can be an input of SpecularColor alone.
    p.highlight_node = p.constant(highlight(20));
    p.highlight_power = 20;
    p.color = p.emit({Op::Multiply,cube,p.highlight_node});
    const auto metal = me::mirror::response(probe,{&half});
    const float window[] = {0,.81649658f,.57735027f};
    CHECK_NEAR(shown(metal,window,.18f*highlight(20),2),1.f,.08f);
    CHECK_NEAR(shown(metal,front,.18f*highlight(20),2),0.f,.01f);
}

TEST(me_mirror_off_and_missing_material_use_the_base_draw) {
    CHECK(!reflections);
    MirrorLook look;
    std::vector<const MirrorLook*> materials{&look};
    SceneDraw draw;
    draw.material_index = 0;
    CHECK(!reflection_for(false,materials,draw,-1));
    CHECK(reflection_for(true,materials,draw,-1) == &look);
    CHECK(!reflection_for(true,materials,draw,0));
    CHECK(!reflection_for(true,{},draw,-1));
    draw.flags |= kSceneDecal;
    CHECK(!reflection_for(true,materials,draw,-1));
}

TEST(me_mirror_strong_is_optional_and_preserves_glass) {
    CHECK(!reflections_strong);
    MirrorLook look;
    look.at[0] = .05f;
    CHECK(!strong_reflection(look, 0));
    CHECK(strong_reflection(look, kMaterialTranslucent));
    look.by[2] = -1.5f;
    CHECK(strong_reflection(look, 0));
    look.by[2] = 0;
    look.at[0] = .2f;
    CHECK(strong_reflection(look, 0));
    look.at[0] = 0;
    look.opacity[2] = 3.f;
    CHECK(strong_reflection(look, 0));
}

// Sweep the final half-precision atlas transfer over the entire display range,
// including negative light after mean subtraction and values above saturation.
TEST(me_mirror_half_transfer_keeps_the_atlas_within_one_code) {
    const auto pixel = [](float light, auto round) {
        const float x = round(light);
        const auto line = [&](float gain, float offset) {
            return round(round(x * round(gain / 255)) + round(offset / 255));
        };
        const float encoded = std::min({line(1023,0), line(511.5f,32), line(255.75f,64), line(127.875f,128)});
        return int(std::lround(255 * std::clamp(encoded,0.f,1.f)));
    };
    int worst = 0;
    for (int i = -65536; i < 131072; ++i) {
        const float light = float(i) / 65536;
        const int a = pixel(light, [](float x) { return x; });
        const int b = pixel(light, [](float x) { return half_to_float(float_to_half(x)); });
        worst = std::max(worst, std::abs(a-b));
    }
    std::printf("Reflection atlas transfer worst %d/255 over 196608 samples\n", worst);
    CHECK(worst <= 1);
}

// The angular response stays in float. Check both half lighting products and
// the exposure moved ahead of interpolation. Atlas UVs keep unit exposure.
TEST(me_mirror_final_light_in_half) {
    const auto h = [](float x) { return half_to_float(float_to_half(x)); };
    const auto code = [](float x) { return int(std::lround(255 * std::clamp(x,0.f,1.f))); };
    const auto atlas = [&](float x, auto r) {
        const auto line = [&](float slope, float offset) {
            return r(r(x * r(slope / 255)) + r(offset / 255));
        };
        return code(std::min({line(1023,0),line(511.5f,32),line(255.75f,64),line(127.875f,128)}));
    };
    int worst_atlas = 0, worst_vc = 0;
    for (int i = -32; i <= 512; ++i) for (float a = 1.f/256; a < 4; a *= 1.21f)
        for (float exposure : {.31f,1.f,1.77f,4.f}) for (float t : {0.f,.13f,.5f,.79f,1.f}) {
            const float base = i / 255.f;
            const float b = 1.f - std::min(a,1.f);
            const float light = (1-t)*a + t*b;
            const int x = atlas(base*light,[](float v) { return v; });
            const int y = atlas(h(h(base)*h(light)),h);
            worst_atlas = std::max(worst_atlas,std::abs(x-y));
            const float encoded = std::pow(std::max(0.f,base),1.f/2.2f);
            const float moved = (1-t)*(a*exposure) + t*(b*exposure);
            const int before = code(encoded*light*exposure);
            const int after = code(h(h(encoded)*h(moved)));
            worst_vc = std::max(worst_vc,std::abs(before-after));
        }
    std::printf("Reflection lighting worst atlas %d/255 vertex %d/255\n",worst_atlas,worst_vc);
    CHECK(worst_atlas <= 1 && worst_vc <= 1);
}

// ME_REFLECTION_SCENE is an Office scene cooked with --mirrors. Measure the actual
// material/texture pairs and eligible source draws before visibility or LOD grouping.
TEST(me_mirror_retail_office_draws) {
    const auto* env = std::getenv("ME_REFLECTION_SCENE");
    if (!env) { amrtest::skip("requires ME_REFLECTION_SCENE"); return; }
    const std::filesystem::path dir(env);
    SceneData scene;
    std::string why;
    if (!load_scene_file((dir/"Escape_p.vsc").string(),&scene,&why)) throw std::runtime_error(why);
    me::mirror::Rows rows;
    rows.read(dir);
    std::vector<MirrorFrame> frames(scene.vertices.size());
    std::ifstream in(dir/"mirror.frames",std::ios::binary);
    CHECK(in.read(reinterpret_cast<char*>(frames.data()),frames.size()*sizeof(MirrorFrame)) && in.peek()==EOF);
    std::map<std::string,unsigned> counts;
    std::set<std::string> used;
    unsigned draws = 0, vertex = 0, glass = 0, strong = 0, strong_vertex = 0;
    std::vector<const MirrorLook*> chosen(scene.materials.size());
    for (const auto& d : scene.draws) {
        const auto* row = rows.of(scene,d);
        if (!row) continue;
        const auto& m = scene.materials[d.material_index];
        chosen[d.material_index] = &row->second.look;
        CHECK(reflection_for(true,chosen,d,-1) == &row->second.look);
        CHECK(!reflection_for(false,chosen,d,-1));
        CHECK(frames.at(d.first_vertex).turn[3] != 0);
        used.insert(row->first);
        ++draws;
        const bool kept = strong_reflection(row->second.look, m.flags);
        if (kept) {
            ++strong;
            if (m.flags & kMaterialVertexLight) ++strong_vertex;
        }
        if (m.flags & kMaterialVertexLight) ++vertex;
        if (m.flags & kMaterialTranslucent) ++glass;
        for (const auto* name : {"M_SP01_LobbyFloor_01","M_SP01_LobbyFloor_02","M_OfficeRailings_01B",
                                 "M_OfficeBrushedMetal_01","M_OfficeRailings_02_Glass"}) {
            if (m.name.substr(m.name.rfind('.')+1) != name) continue;
            ++counts[name];
            if (std::string(name).find("LobbyFloor") == std::string::npos) CHECK(kept);
            CHECK(row->second.amount > 0);
            if (counts[name] == 1 && std::string(name).find("LobbyFloor") != std::string::npos) {
                // Both authored floors have SpecularColor .1 and SpecularPower 4.
                // Compare two directions after actual BC1 encoding. The diffuse term cancels.
                me::mirror::Seen image;
                image.look = row->second.look;
                std::ifstream bytes(dir / row->second.sky,std::ios::binary);
                bytes.read(reinterpret_cast<char*>(&image.sky),sizeof image.sky);
                if (!bytes || image.sky.side != 64 || image.sky.bytes != 2728) { CHECK(false); return; }
                image.bytes.resize(image.sky.bytes);
                if (!bytes.read(reinterpret_cast<char*>(image.bytes.data()),image.bytes.size())) { CHECK(false); return; }
                const float front[] = {0,0,1}, window[] = {0,.81649658f,.57735027f};
                const float change = .1f * (1.f - 3.f * std::pow(1.f/std::sqrt(3.f),5));
                for (int k = 0; k < 3; ++k)
                    CHECK_NEAR(shown(image,window,.3f,k)-shown(image,front,.3f,k),change,.006f);
            }
            if (std::string(name)=="M_OfficeRailings_02_Glass") {
                CHECK_NEAR(row->second.look.opacity[0],.1f,1e-6f);
                CHECK_NEAR(row->second.look.opacity[1],.1f,1e-6f);
                CHECK_NEAR(row->second.look.opacity[2],3.f,1e-6f);
            }
        }
    }
    std::printf("Office reflections %u pairs %u/%u draws, %u vertex, %u translucent\n",
                unsigned(used.size()),draws,unsigned(scene.draws.size()),vertex,glass);
    for (const auto& [name,n] : counts) std::printf("%s %u\n",name.c_str(),n);
    std::printf("Office strong %u draws, %u vertex\n",strong,strong_vertex);
    CHECK(strong >= glass && strong < draws);
    CHECK_EQ(counts.size(),5u);
    CHECK(vertex && glass);
}

// Compare two single-zone packs made with the same chapter table and pool limits.
// Then exercise the console's resident reader, including the vertex offsets after welding.
TEST(me_mirror_retail_stream_keeps_the_g21_pack) {
    const auto* base = std::getenv("ME_REFLECTION_BASE");
    const auto* path = std::getenv("ME_REFLECTION_PACK");
    if (!base || !path) { amrtest::skip("requires ME_REFLECTION_BASE and ME_REFLECTION_PACK"); return; }
    uint64_t before = 0, after = 0;
    Sha256Digest a{}, b{};
    CHECK(sha256_file(base,&before,&a) && sha256_file(path,&after,&b));
    CHECK(before && before == after && a == b);

    struct Heap : levels::Allocator {
        bool take(levels::Block& b) override { b.base = new uint8_t[b.reserved()]; return true; }
        void give(levels::Block& b) override { delete[] b.base; }
    } heap;
    MirrorFile file;
    std::vector<MirrorFrame> frames;
    levels::Resident resident(heap);
    SceneLodOptions options;
    options.enabled = options.index16 = true;
    std::string why;
    if (!resident.open(path,80u << 20,false,options,nullptr,why)) throw std::runtime_error(why);
    auto sidecar = std::filesystem::path(path).replace_extension(".mirror");
    if (!file.open(sidecar.string())) { CHECK(false); return; }
    const auto& dir = resident.directory();
    CHECK(file.sources == dir.sources);
    std::vector<uint8_t> pictures(file.sky_bytes);
    CHECK(file.load(pictures.data()));
    frames.resize(dir.header.capacity[levels::Vertex]/sizeof(SceneVertex));
    resident.reflections_file = &file;
    resident.reflection_frames = frames.data();
    levels::Resident::Names names;
    for (const auto& pair : file.levels) names.push_back(pair.first);
    if (!resident.update(names,{},[]{},why)) throw std::runtime_error(why);
    SceneData scene;
    std::vector<unsigned> textures;
    resident.assemble(scene,textures);
    // Replay the opaque sort before visibility, with no lamp or replacement.
    // Count each glass draw as a separate bind for an upper bound independent of camera order.
    struct Submission {
        std::tuple<bool,bool,bool,bool,unsigned,int,int> key;
        int material, light;
        const MirrorLook* look;
    };
    std::vector<Submission> opaque;
    unsigned loaded = 0, eligible = 0, glass = 0;
    unsigned variants[2][3][2]{};  // strong, lighting, Fresnel
    for (auto* chunk : resident.visible()) {
        CHECK(chunk->has_frames);
        const auto& level = file.levels.at(dir.levels[chunk->level].name);
        CHECK_EQ(level.materials,chunk->scene.materials.size());
        CHECK_EQ(level.vertices,chunk->vertices.bytes/sizeof(SceneVertex));
        std::vector<const MirrorLook*> materials(level.materials);
        for (const auto& row : level.rows) materials.at(row.material) = &file.looks.at(row.look);
        for (const auto& draw : chunk->scene.draws) {
            CHECK(!reflection_for(false,materials,draw,-1));
            const auto* look = reflection_for(true,materials,draw,draw.binding_index);
            if (draw.material_index < 0) continue;
            const int index = chunk->material + draw.material_index;
            const auto& m = scene.materials.at(index);
            const auto flags = m.flags;
            const bool vc = flags & kMaterialVertexLight;
            const int slot = m.texture_index;
            const bool srgb = slot >= 0 && (dir.images.at(textures.at(slot)).desc.flags & 1);
            if (flags & (kMaterialTranslucent | kMaterialAdditive | kMaterialModulate)) {
                if (look) ++glass;
            } else {
                const int lm = vc || draw.lightmap_index < 0 ? -1 :
                    scene.lightmaps.at(chunk->light + draw.lightmap_index).texture_index;
                opaque.push_back({{vc, bool(flags & kMaterialTwoSided), srgb, m.vision_amount(false)>0,
                                   flags >> 16, lm, slot}, index, lm, look});
            }
            if (!look) continue;
            CHECK_EQ(m.emitted_light(true),0.f);
            const int mode = vc ? 2 : int(srgb);
            const bool angle = look->opacity[2] > 0;
            ++variants[0][mode][angle];
            if (strong_reflection(*look, flags)) ++variants[1][mode][angle];
            const size_t first = chunk->vertices.start/sizeof(SceneVertex) + draw.first_vertex;
            CHECK(frames.at(first).turn[3] != 0);
            ++eligible;
        }
        ++loaded;
    }
    std::printf("Streamed reflections %u levels, %u static draws before visibility\n",loaded,eligible);
    std::stable_sort(opaque.begin(),opaque.end(),[](const auto& a, const auto& b) { return a.key < b.key; });
    for (bool filter : {false,true}) {
        int last = -1, light = -1, last_vp = -1, last_fp = -1;
        unsigned draws = glass, binds = glass, vp = 0, fp = 0, uploads = 0;
        for (const auto& d : opaque) {
            if (!d.look || (filter && !strong_reflection(*d.look,scene.materials[d.material].flags))) {
                last = last_vp = last_fp = -1;
                continue;
            }
            ++draws;
            const int vertex = std::get<0>(d.key);
            const int fragment = 2*(vertex ? 2 : int(std::get<2>(d.key))) + int(d.look->opacity[2] > 0);
            vp += vertex != last_vp;
            fp += fragment != last_fp;
            last_vp = vertex;
            last_fp = fragment;
            uploads += last != d.material;
            if (last != d.material || light != d.light) ++binds;
            last = d.material;
            light = d.light;
        }
        std::printf("Streamed strong=%d draws=%u material/light runs<=%u reused>=%u\n",int(filter),draws,binds,draws-binds);
        std::printf("Opaque %u VP %u FP %u material uploads %u\n",draws-glass,vp,fp,uploads);
        CHECK(vp <= fp && fp <= uploads && uploads <= binds-glass);
        const auto& v = variants[filter];
        std::printf("Linear %u/%u sRGB %u/%u vertex %u/%u (sampled/Fresnel alpha)\n",
                    v[0][0], v[0][1], v[1][0], v[1][1], v[2][0], v[2][1]);
        CHECK_EQ(draws, v[0][0]+v[0][1]+v[1][0]+v[1][1]+v[2][0]+v[2][1]);
        if (!filter) CHECK_EQ(draws,eligible);
        CHECK(binds <= draws);
    }
    CHECK_EQ(loaded,file.levels.size());
    CHECK(loaded && eligible);
}
