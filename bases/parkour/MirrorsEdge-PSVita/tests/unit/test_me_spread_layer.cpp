// A pattern that repeats apart from what lies once over the surface: docs/engine/rule-pattern-apart.md.
#include <filesystem>
#include <functional>

#include "synthetic_package.h"
#include "temp_dir.h"
#include "test.h"
#include "../../tools/me_spread_layer.h"

namespace {
using namespace amr;
using namespace amr::me;
using namespace amr::me::graph;

TextureData picture(int side, const std::function<std::array<uint8_t, 3>(int, int)>& colour) {
    TextureData data;
    data.format = TextureFormat::A8R8G8B8;
    data.width = data.height = side;
    auto& mip = data.mips.emplace_back();
    mip.width = mip.height = side;
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        const auto c = colour(x, y);
        for (uint8_t v : {c[2], c[1], c[0], uint8_t(255)}) mip.data.push_back(v);
    }
    return data;
}

// A floor: UV0 is its light map, UV1 repeats the tiles 8 times, UV2 lies once over it.
RenderMesh a_floor() {
    RenderMesh mesh;
    mesh.num_tex_coords = 3;
    mesh.lightmap_channel = 0;
    mesh.vertices.resize(4);
    mesh.more_uvs[0].resize(4);
    for (int i = 0; i < 4; ++i) {
        auto& v = mesh.vertices[i];
        const float x = float(i & 1), y = float(i >> 1);
        v.pos = {x * 800, y * 800, 0};
        v.u = x; v.v = y;
        v.u2 = x * 8; v.v2 = y * 8;
        mesh.more_uvs[0][i] = {x, y};
    }
    mesh.indices = {0, 1, 2, 2, 1, 3};
    return mesh;
}

struct TwoLayers {
    Object tiles, mask;
    Program p;
    int tile, choice;
    bool plain_mask = false;
    TwoLayers(const TwoLayers&) = delete;  // the textures are known by their address
    TwoLayers() {
        p.textures = {&tiles, &mask};
        tile = p.select(p.emit({Op::Sample, p.emit({Op::Coord, 1, 0, 0, {1, 1}}), 0}), 7);
        Node once{Op::Sample, p.emit({Op::Coord, 2, 0, 0, {1, 1}}), 1};
        once.nearest = true;
        choice = p.select(p.emit(once), 1);
    }
    TextureData operator()(Object* t) const {
        if (t == &tiles) return picture(8, [](int x, int) { return x ? std::array<uint8_t, 3>{230, 230, 230} : std::array<uint8_t, 3>{40, 40, 40}; });
        return picture(4, [&](int x, int y) {
            const uint8_t v = plain_mask || (x == 1 && y == 2) ? 255 : 0;
            return std::array<uint8_t, 3>{v, v, v};
        });
    }
};
}  // namespace

TEST(me_spread_layer_a_tile_mask_leaves_the_pattern) {
    TwoLayers two;
    auto& p = two.p;
    const int white = p.emit({Op::Constant, 0, 0, 0, {1, 1, 1, 1}, 3}), yellow = p.emit({Op::Constant, 0, 0, 0, {1, .8f, .1f, 1}, 3});
    p.color = p.emit({Op::Multiply, two.tile, p.emit({Op::Lerp, white, yellow, two.choice})});
    const auto mesh = a_floor();
    // One image for the whole floor: 8 repeats of 8 texels do not fit in 16.
    CHECK_EQ(bake(p, std::ref(two), 16, &mesh, 0, 6).uv.channel, 0);
    const auto apart = spread(p, std::ref(two), mesh, 0, 6);
    CHECK(apart.has_value());
    if (!apart) return;
    CHECK(apart->error < .01f);
    CHECK_EQ(streams(apart->pattern, 3), 1u << 1);
    CHECK_EQ(apart->pattern.textures.size(), size_t(1));
    // Four texels for each one of a picture that is not filtered.
    CHECK_NEAR(apart->stain.density[0], 16, .01);
    CHECK_NEAR(apart->stain.density[1], 16, .01);
    CHECK(bool(apart->stain.paint));
    if (!apart->stain.paint) return;
    const auto paint = apart->stain.paint(16, 16, {0, 0}, {1, 1});
    CHECK_EQ(paint.size(), size_t(256));
    const auto image = bake(apart->pattern, std::ref(two), 256, &mesh, 0, 6);
    CHECK(image.valid && !image.averaged);
    CHECK_EQ(image.uv.channel, 1);
    for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
        const bool is_yellow = x / 4 == 1 && y / 4 == 2;
        const auto& c = paint[y * 16 + x];
        CHECK_NEAR(c[1] / c[0], is_yellow ? .8 : 1, .01);
        CHECK_NEAR(c[2] / c[0], is_yellow ? .1 : 1, .01);
    }
    // The product is the colour of the graph.
    std::vector<ads::Plane> images{ads::Plane(two(&two.tiles)), ads::Plane(two(&two.mask))}, one{images[0]};
    std::vector<Vec> reg;
    for (int i = 0; i < 64; ++i) {
        const float x = (i % 16 + .5f) / 16, y = std::fmod(i * .618f, 1.f);
        Streams uv{};
        uv[0] = uv[2] = {x, y};
        uv[1] = {x * 8, y * 8};
        p.evaluate(uv, images, reg);
        const auto truth = reg[p.color];
        apart->pattern.evaluate(uv, one, reg);
        const auto shown = reg[apart->pattern.color];
        const auto& rest = paint[int(y * 16) * 16 + int(x * 16)];
        for (int k = 0; k < 3; ++k) CHECK_NEAR(shown[k] * rest[k], truth[k], .01);
    }
}

// The dirt of a flower bed in Flight: the tiles have the other UV and repeat too often for a chart. Their mean took their
// place, the split found no error, and the tiles were gone.
TEST(me_spread_layer_a_lost_layer_counts_as_a_worse_picture) {
    const auto mesh = a_floor();
    const auto gap = [&](const Program& p, const auto& load, const Program& shown, int limit, const Stain* stain = nullptr) {
        std::vector<float> linear;
        const auto image = bake(shown, load, limit, &mesh, 0, 6, scalar(1), false, true, 0, .5f, &linear);
        return distance(p, load, mesh, 0, 6, image, linear, stain);
    };
    Object grain, tiles;
    Program p;
    p.textures = {&grain, &tiles};
    const int fine = p.select(p.emit({Op::Sample, p.emit({Op::Coord, 1, 0, 0, {4, 4}}), 0}), 7),
              tile = p.select(p.emit({Op::Sample, p.emit({Op::Coord, 2, 0, 0, {6, 6}}), 1}), 7);
    p.color = p.emit({Op::Multiply, fine, tile});
    const auto load = [&](Object* t) {
        if (t == &grain) return picture(8, [](int x, int) { const uint8_t v = x & 1 ? 200 : 198; return std::array<uint8_t, 3>{v, v, v}; });
        return picture(256, [](int x, int y) { const uint8_t v = x < 40 || y < 40 ? 150 : 230; return std::array<uint8_t, 3>{v, v, v}; });
    };
    const auto lost = spread(p, load, mesh, 0, 6);
    CHECK(lost.has_value());
    if (!lost) return;
    CHECK_EQ(streams(lost->pattern, 3), 1u << 1);
    CHECK(lost->error > .05f);
    CHECK(gap(p, load, lost->pattern, 128, &lost->stain) > 1.5f * gap(p, load, p, 128));

    TwoLayers two;
    two.p.color = two.p.emit({Op::Multiply, two.tile, two.choice});
    const auto kept = spread(two.p, std::ref(two), mesh, 0, 6);
    CHECK(kept.has_value());
    if (kept) CHECK(gap(two.p, std::ref(two), kept->pattern, 16, &kept->stain) < .5f * gap(two.p, std::ref(two), two.p, 16));
}

TEST(me_spread_layer_says_when_a_colour_is_no_product) {
    TwoLayers two;
    auto& p = two.p;
    // One tile shows the pattern, all others its negative.
    p.color = p.emit({Op::Lerp, p.emit({Op::Invert, two.tile}), two.tile, two.choice});
    const auto mesh = a_floor();
    const auto apart = spread(p, std::ref(two), mesh, 0, 6);
    CHECK(apart.has_value());
    if (apart) CHECK_NEAR(apart->error, .6, .4);
}

TEST(me_spread_layer_without_a_change_needs_no_chart) {
    TwoLayers two;
    two.plain_mask = true;
    two.p.color = two.p.emit({Op::Multiply, two.tile, two.choice});
    const auto mesh = a_floor();
    const auto apart = spread(two.p, std::ref(two), mesh, 0, 6);
    CHECK(apart && !apart->stain.paint);
    // One UV alone, a cutout or a surface without a light map stay as they were.
    auto plain = two.p;
    plain.color = two.tile;
    CHECK(!spread(plain, std::ref(two), mesh, 0, 6));
    auto cut = two.p;
    cut.masked = true;
    cut.alpha = two.choice;
    CHECK(!spread(cut, std::ref(two), mesh, 0, 6));
    auto dark = mesh;
    dark.lightmap_channel = -1;
    CHECK(!spread(two.p, std::ref(two), dark, 0, 6));
}

// The question of the level cook, scene_chunk_cook.h: in which texel is this vertex?
TEST(me_light_pages_a_vertex_keeps_its_texel_at_any_place_of_the_page) {
    size_t unsure = 0, moved_far = 0, differ = 0;
    for (int texels : {6, 8, 14, 16, 78, 209, 551, 640, 1000}) for (uint16_t uv = 0; half_to_float(uv) <= 1; ++uv) {
        const auto texel = [&](uint16_t at, int left) {
            return int(std::floor((half_to_float(at) * (float(texels) / 1024) + float(left) / 1024) * 1024 - .5f)) - left;
        };
        const uint16_t safe = off_texel_centre(uv, texels);
        const int here = texel(safe, 0), raw = texel(uv, 0);
        if (std::abs(half_to_float(safe) - half_to_float(uv)) * texels > 1.f / 30) ++moved_far;
        for (int left = 1; left <= 1024 - texels; left += 1 + left / 5) {
            differ += texel(safe, left) != here;
            unsure += texel(uv, left) != raw;
        }
    }
    CHECK(unsure > 0);  // the trap is there
    CHECK_EQ(differ, size_t(0));
    CHECK_EQ(moved_far, size_t(0));
}

TEST(me_light_pages_keep_the_only_column_of_a_thin_surface) {
    using namespace amrtest;
    PkgBuilder b;
    const auto cls = b.import("Core", "Class", b.import("Core", "Package", 0, "Core"), "Object");
    for (const char* name : {"A", "B", "C"}) b.add_export(cls, 0, 0, name);
    std::string why;
    const auto package = Package::load("Strip", b.build(), &why);
    CHECK(bool(package));
    if (!package) return;
    TempDir dir("me-light-strip-XXXXXX");
    Object planes[3];
    MeLightMap lm;
    lm.type = MeLightMap::Type::Atlas;
    lm.uv_scale[0] = lm.uv_scale[1] = 1;
    auto light = picture(32, [](int x, int y) {
        // Both caps are shaded, including the neighbour. Only the
        // interior of the adjacent face receives full sunlight.
        const bool cap = x == 12 || y == 12 || x == 27 || y == 27;
        const uint8_t c = x == 9 || y == 9 || cap ? 0 : 255;
        return std::array<uint8_t, 3>{c, c, c};
    });
    light.mips.push_back(picture(16, [](int, int) { return std::array<uint8_t, 3>{192,192,192}; }).mips.front());
    for (int p = 0; p < 3; ++p) {
        planes[p].package = package.get();
        planes[p].export_index = p;
        lm.planes[p] = &planes[p];
        CHECK(write_vita_texture(light, dir.path + "/" + asset_name(&planes[p]), &why));
    }
    for (bool horizontal : {false,true}) for (float centre : {9.f,9.5f}) for (float scale : {.25f,2.f}) {
        for (auto& plane : lm.scales) for (auto& s : plane) s = scale;
        vita::SceneData scene;
        for (int i = 0; i < 4; ++i) {
            vita::SceneVertex v{};
            v.u2 = float_to_half((centre + ((i & 1) ? .25f : -.25f)) / 32);
            v.v2 = float_to_half(i < 2 ? .375f : .875f);
            if (horizontal) std::swap(v.u2,v.v2);
            scene.vertices.push_back(v);
        }
        for (int i : {0,1,2,2,1,3}) scene.indices.push_back(uint16_t(i));
        auto& draw = scene.draws.emplace_back();
        draw.material_index = 0;
        draw.vertex_count = 4;
        draw.index_count = 6;
        LightPages pages(dir.path);
        const std::vector<vita::SceneVertex> before(scene.vertices.begin(), scene.vertices.end());
        pages.bind_mesh(scene, lm, "strip", 0, 0, {0.f});
        const bool kept = centre == 9.5f && scale == 2;
        const auto& binding = scene.lightmaps.at(0);
        CHECK_EQ(binding.uv_scale[0] * 1024, 16.f);  // the rest of the chart has not grown
        const auto width = [&](const vita::SceneVertex& v) { return half_to_float(horizontal ? v.v2 : v.u2); };
        const auto& a = scene.vertices[0];
        const auto& b = scene.vertices[3];
        CHECK_NEAR((width(b) - width(a)) * 16, kept ? .5f : .25f, .001f);
        if (kept) {
            pages.bake(scene, dir.path);
            TextureData page;
            CHECK(read_vita_texture(dir.path + "/" + scene.textures.at(binding.texture_index), &page, &why));
            const int x = int(((half_to_float(a.u2) + half_to_float(b.u2)) * .5f * binding.uv_scale[0] + binding.uv_bias[0]) * page.width);
            const int y = int(((half_to_float(a.v2) + half_to_float(b.v2)) * .5f * binding.uv_scale[1] + binding.uv_bias[1]) * page.height);
            uint32_t word;
            std::memcpy(&word, &page.mips.at(0).data.at(4 * (y * page.width + x)), sizeof word);
            float rgb[3];
            decode_rgb9e5(word, rgb);
            CHECK_EQ(rgb[0], 0);
        }
        std::copy(before.begin(), before.end(), scene.vertices.begin());
        // A second triangle extends the same island past the adjacent column.
        auto end = scene.vertices[0];
        end.u2 = end.v2 = float_to_half(.875f);
        scene.vertices.push_back(end);
        for (int i : {1,4,3}) scene.indices.push_back(uint16_t(i));
        draw.vertex_count = 5;
        draw.index_count = 9;
        LightPages broad(dir.path);
        broad.bind_mesh(scene, lm, "panel", 0, 0, {0.f});
        CHECK_EQ(width(scene.vertices[0]), width(before[0]));
        CHECK_EQ(width(scene.vertices[3]), width(before[3]));
    }
}

TEST(me_light_pages_a_stain_multiplies_the_light_of_its_draw) {
    using namespace amrtest;
    std::string why;
    PkgBuilder b;
    const auto cls = b.import("Core", "Class", b.import("Core", "Package", 0, "Core"), "Object");
    for (const char* name : {"A", "B", "C"}) b.add_export(cls, 0, 0, name);
    const auto package = Package::load("Room", b.build(), &why);
    CHECK(bool(package));
    if (!package) return;
    TempDir dir("me-stain-XXXXXX");
    Object planes[3];
    MeLightMap lm;
    lm.type = MeLightMap::Type::Atlas;
    for (int p = 0; p < 3; ++p) {
        planes[p].package = package.get();
        planes[p].export_index = p;
        lm.planes[p] = &planes[p];
        for (auto& s : lm.scales[p]) s = 2;
        const auto light = picture(32, [](int x, int y) { return std::array<uint8_t, 3>{uint8_t(60 + 5 * x), uint8_t(200 - 4 * y), 128}; });
        CHECK(write_vita_texture(light, dir.path + "/" + asset_name(&planes[p]), &why));
    }
    lm.uv_scale[0] = lm.uv_scale[1] = 1;

    // Two pieces that are far from each other in the light map, and one draw beside them that has no stain.
    vita::SceneData scene;
    const float corners[3][2] = {{.05f, .05f}, {.75f, .7f}, {.3f, .3f}};
    for (int q = 0; q < 3; ++q) for (int i = 0; i < 4; ++i) {
        vita::SceneVertex v{};
        v.u2 = float_to_half(corners[q][0] + (i & 1) * .2f);
        v.v2 = float_to_half(corners[q][1] + (i >> 1) * .125f);
        scene.vertices.push_back(v);
    }
    for (int d = 0; d < 2; ++d) {
        vita::SceneDraw draw;
        draw.first_vertex = d * 8;
        draw.vertex_count = d ? 4 : 8;
        draw.first_index = uint32_t(scene.indices.size());
        draw.index_count = d ? 6 : 12;
        draw.material_index = d;
        for (int q = 0; q < 2 - d; ++q) for (int i : {0, 1, 2, 2, 1, 3}) scene.indices.push_back(uint16_t(q * 4 + i));
        scene.draws.push_back(draw);
    }
    std::vector<vita::SceneVertex> before(scene.vertices.begin(), scene.vertices.end());
    const auto colour = [](float u, float v) { return std::array<float, 3>{1, .25f + .5f * u, .2f + .7f * v}; };
    Stain stain;
    stain.density[0] = 200;
    stain.density[1] = 120;
    stain.paint = [&](int w, int h, std::array<float, 2> origin, std::array<float, 2> size) {
        std::vector<std::array<float, 3>> out;
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x)
            out.push_back(colour(origin[0] + (x + .5f) / w * size[0], origin[1] + (y + .5f) / h * size[1]));
        return out;
    };
    LightPages pages{dir.path};
    pages.bind_mesh(scene, lm, "floor", 0, 0, {0.f, 0.f}, {{0, stain}});
    CHECK(pages.stained_bytes(size_t(scene.draws[0].lightmap_index)) > 0);
    CHECK_EQ(pages.stained_bytes(size_t(scene.draws[1].lightmap_index)), size_t(0));
    // Both pieces side by side, and not the empty space between them.
    CHECK(pages.stained_bytes(size_t(scene.draws[0].lightmap_index)) < size_t(2 * 46 * 20 * 4));
    for (int i = 0; i < 8; ++i) {
        const auto& at = scene.lightmaps[scene.draws[0].lightmap_index];
        CHECK_EQ(scene.vertices[i].u2, off_texel_centre(scene.vertices[i].u2, int(at.uv_scale[0] * 1024)));
        CHECK_EQ(scene.vertices[i].v2, off_texel_centre(scene.vertices[i].v2, int(at.uv_scale[1] * 1024)));
        // What the level cook copies for this vertex is all in the chart: a texel before and three after.
        for (int k = 0; k < 2; ++k) {
            const float texels = at.uv_scale[k] * 1024;
            const int low = int(std::floor(half_to_float(k ? scene.vertices[i].v2 : scene.vertices[i].u2) * texels - .5f));
            CHECK(low >= 1);
            CHECK(low + 3 <= int(texels));
        }
    }
    pages.bake(scene, dir.path);
    CHECK_EQ(scene.textures.size(), size_t(1));
    TextureData page;
    CHECK(read_vita_texture(dir.path + "/" + scene.textures[0], &page, &why));
    const auto texel = [&](int x, int y, float out[3]) {
        uint32_t code;
        std::memcpy(&code, page.mips[0].data.data() + 4 * (size_t(y) * page.width + x), 4);
        decode_rgb9e5(code, out);
    };
    for (int d = 0; d < 2; ++d) {
        const auto& draw = scene.draws[d];
        const auto& at = scene.lightmaps[draw.lightmap_index];
        for (int q = 0; q < 2 - d; ++q) for (float s : {.02f, .3f, .77f, .98f}) for (float t : {.02f, .5f, .98f}) {
            const auto place = [&](const auto& vertices, int k) {
                const auto* v = &vertices[draw.first_vertex + q * 4];
                const auto of = [&](int i) { return half_to_float(k ? v[i].v2 : v[i].u2); };
                return of(0) + (of(1) - of(0)) * (k ? 0 : s) + (of(2) - of(0)) * (k ? t : 0);
            };
            const float x = (place(scene.vertices, 0) * at.uv_scale[0] + at.uv_bias[0]) * page.width - .5f,
                        y = (place(scene.vertices, 1) * at.uv_scale[1] + at.uv_bias[1]) * page.height - .5f;
            const float u = place(before, 0), v = place(before, 1);
            const auto paint = d ? std::array<float, 3>{1, 1, 1} : colour(u, v);
            const auto shown = [&](int k) {
                float sum = 0;
                for (int j = 0; j < 2; ++j) for (int i = 0; i < 2; ++i) {
                    float c[3];
                    const int px = int(std::floor(x)) + i, py = int(std::floor(y)) + j;
                    texel(px, py, c);
                    sum += c[k] * (i ? x - std::floor(x) : 1 - x + std::floor(x)) * (j ? y - std::floor(y) : 1 - y + std::floor(y));
                }
                return sum;
            };
            const float light[3] = {60 + 5 * (u * 32 - .5f), 200 - 4 * (v * 32 - .5f), 128};
            for (int k = 0; k < 3; ++k) {
                const float code = light[k] / 255, linear = 2 * std::pow((code + .055f) / 1.055f, 2.4f);
                CHECK_NEAR(shown(k), linear * paint[k], .02 * linear);
            }
        }
    }
}
