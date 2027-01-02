// Usage: me_mirror_view --scene <file.vsc> --cameras <tsv> --out <dir> [--lines 272] [--room indices]
//
// The mirror of a level as the console draws it, from cameras of the PC game: the picture of the PC beside ours without and with
// the mirror, how near each is on the surface that shows it, and what the second view costs. A row of <tsv>:
//   name  x y z  pitch yaw roll (65536 a turn)  fov  exposure  <32-bit BMP of the PC, 1280x720 or 640x360, or ->
// With --data <game data> --plain <packages> --levels <list>: the colours of the end picture too (core/me_post.h).
// docs/engine/rule-mirrors-of-a-level.md.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <numeric>
#include <sstream>

#include "core/me_mirror.h"
#include "core/me_post.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/world.h"
#include "me_path_view.h"
#include "vita/me_scene_material.h"
#include "vita/mirror_upload.h"
#include "vita/post_lut.h"

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::me::path_view;

namespace {
constexpr int kWidth = 640, kHeight = 360;

[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }

// 32-bit top-down BMP of the recorder, halved when it is twice as large.
std::vector<float> capture(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(in), {}};
    uint32_t start = 0;
    int32_t size[2]{};
    if (b.size() > 54) { std::memcpy(&start, &b[10], 4); std::memcpy(size, &b[18], 8); }
    const int times = size[0] / kWidth;
    if ((times != 1 && times != 2) || size[0] != kWidth * times || size[1] != -kHeight * times ||
        b.size() < start + size_t(size[0]) * size_t(-size[1]) * 4) fail(path.string() + ": not a capture of the recorder");
    std::vector<float> out(size_t(kWidth) * kHeight * 3);
    for (int y = 0; y < kHeight * times; ++y) for (int x = 0; x < kWidth * times; ++x) for (int k = 0; k < 3; ++k)
        out[(size_t(y / times) * kWidth + x / times) * 3 + k] +=
            uint8_t(b[start + (size_t(y) * size[0] + x) * 4 + 2 - k]) / (255.f * times * times);
    return out;
}

// Over the pixels of the surface: the mean distance of the colours, and how far light and dark lie at the same places.
// The colours that the volumes of the levels give to the end picture, at each camera.
struct Grades {
    MeRuntime rt;
    std::unique_ptr<World> world;
    MePostVolumeEvaluator at;
    Grades(const std::string& data, const std::string& plain, const std::string& list) {
        const auto levels = sp01::read_levels(list);
        sp01::boot(rt, data, plain, levels, "INT");
        MePost post;
        std::string why;
        if (!read_me_post(rt.linker, levels.front(), post, why)) fail(why);
        world = std::make_unique<World>(rt.linker, *rt.vm);
        if (!world->adopt_levels(levels, &why)) fail(why);
        world->capture_volume_model_bounds(world->actors());
        at.reset(post);
    }
    const MePostSettings& of(const View& v) {
        for (int n = 0; n < 2; ++n) at.update_camera(v.eye[0], v.eye[1], v.eye[2], 1000);
        return at.settings();
    }
};

struct Match { double off = 0, like = 0; };
Match match(const std::vector<float>& a, const std::vector<float>& b, const std::vector<uint8_t>& where) {
    double n = 0, off = 0, sa = 0, sb = 0, aa = 0, bb = 0, ab = 0;
    for (size_t i = 0; i < where.size(); ++i) if (where[i]) {
        double la = 0, lb = 0;
        for (int k = 0; k < 3; ++k) {
            off += std::abs(a[i*3+k] - b[i*3+k]) / 3;
            la += a[i*3+k] / 3, lb += b[i*3+k] / 3;
        }
        ++n, sa += la, sb += lb, aa += la*la, bb += lb*lb, ab += la*lb;
    }
    if (!n) return {};
    const double va = aa/n - sa/n*sa/n, vb = bb/n - sb/n*sb/n;
    return {off / n, va > 0 && vb > 0 ? (ab/n - sa/n*sb/n) / std::sqrt(va*vb) : 0};
}

int run(std::map<std::string, std::string>& arg) {
    const fs::path file = arg.at("--scene"), out = arg.at("--out");
    const unsigned lines = arg.count("--lines") ? unsigned(std::stoul(arg["--lines"])) : 272, width = lines > 272 ? 640 : 480;
    size_t room = 0;
    fs::create_directories(out);
    std::string why;
    Zone zone;
    {
        vita::SceneData scene;
        vita::SceneLods lods;
        if (!vita::load_scene_file(file.string(), &scene, &why) ||
            !vita::load_scene_lods(file.string() + ".vsl", file.string(), scene, &lods, &why, false)) fail(file.string() + ": " + why);
        room = arg.count("--room") ? std::stoul(arg["--room"]) : vita::mirror_index_capacity(scene.draws);
        if (!zone.open(std::move(scene), std::move(lods), &why)) fail(file.string() + ": " + why);
    }
    auto& scene = zone.scene;
    std::map<int, std::unique_ptr<Chain>> chains;
    const Textures texture = [&](int i) -> const Chain& {
        auto& chain = chains[i];
        if (!chain) {
            TextureData data;
            chain = std::make_unique<Chain>();
            if (!read_vita_texture((file.parent_path() / scene.textures.at(size_t(i))).string(), &data, &why) ||
                !read_chain(data, chain.get(), &why)) fail(scene.textures[size_t(i)] + ": " + why);
        }
        return *chain;
    };
    struct Known { me::Mirror mirror; std::vector<int> factor; };
    std::vector<Known> known;
    std::vector<std::pair<size_t, size_t>> under;
    for (size_t i = 0; i < scene.materials.size(); ++i) {
        vita::MeMaterialLook look;
        std::string path;
        size_t base = 0;
        if (!look.parse(scene.materials[i].name, &path, &base) || look.mirror.empty() || base >= i) continue;
        if (look.mirror == "UNDER") { under.push_back({base, i}); continue; }
        const auto mirror = me::Mirror::read(look.mirror);
        if (!mirror || scene.materials[base].name != path) fail("bad mirror: " + scene.materials[i].name);
        known.push_back({*mirror, std::vector<int>(scene.materials.size(), -1)});
        known.back().factor[base] = int(i);
        std::printf("mirror %s on material %zu, image %d, light %.4g %.4g %.4g lit %d\n", look.mirror.c_str(), base,
                    scene.materials[i].texture_index, scene.materials[i].loi_color[0], scene.materials[i].loi_color[1],
                    scene.materials[i].loi_color[2], mirror->lit);
    }
    if (known.empty()) fail("no mirror in this scene");

    std::unique_ptr<Grades> grades;
    if (arg.count("--data")) grades = std::make_unique<Grades>(arg["--data"], arg.at("--plain"), arg.at("--levels"));
    std::ifstream in(arg.at("--cameras"));
    std::ofstream table(out / "mirror.tsv");
    table << "camera\tsurface_pixels\tdraws\ttriangles\tindices\tblended_pixels\tmain_draws\tmain_triangles\toff_without\toff_with\tlike_without\tlike_with\n";
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        View v;
        std::string pc;
        int turn[3];
        if (!(row >> v.name >> v.eye[0] >> v.eye[1] >> v.eye[2] >> turn[0] >> turn[1] >> turn[2] >> v.fov >> v.exposure >> pc)) fail("bad row: " + line);
        constexpr float unit = 6.28318531f / 65536;
        v.pitch = turn[0] * unit, v.yaw = turn[1] * unit, v.roll = turn[2] * unit;
        const auto geometry = zone.move(v, 60);
        size_t main_triangles = 0;
        for (const auto& d : geometry.draws) main_triangles += d.index_count / 3;

        const Known* shown = nullptr;
        for (const auto& k : known) {
            const bool worn = std::any_of(geometry.draws.begin(), geometry.draws.end(), [&](const auto& d) {
                return d.material_index >= 0 && k.factor[size_t(d.material_index)] >= 0;
            });
            if (worn && k.mirror.shows(v.eye)) { shown = &k; break; }
        }
        const auto without = draw(scene, geometry, texture, v, kWidth, kHeight);
        std::vector<uint8_t> worn(size_t(kWidth) * kHeight);
        Picture with = without, glass;
        vita::SecondList list;
        size_t triangles = 0, blended = 0;
        if (shown) {
            vita::Camera camera;
            camera.x = v.eye[0], camera.y = v.eye[1], camera.z = v.eye[2];
            camera.yaw = v.yaw, camera.pitch = v.pitch, camera.roll = v.roll;
            camera.fov_y = vita::camera_vertical_fov(v.fov, 960.f / 544.f);
            camera.zfar = 1000000.f;
            const auto& m = shown->mirror;
            vita::Plane plane;
            std::copy_n(m.normal, 3, plane.n);
            for (int k = 0; k < 3; ++k) plane.d += m.normal[k] * m.place[k];
            auto second = vita::mirrored_view(camera, 960.f / 544.f, lines, plane);
            second.reach = m.reach;
            auto other = zone.look(second, room, Zone::console_options().bias, &list);
            for (auto d : geometry.draws) if (vita::scene_draw_moves(d)) {
                const auto first = geometry.indices.begin() + d.first_index;
                d.first_index = uint32_t(other.indices.size());
                other.indices.insert(other.indices.end(), first, first + d.index_count);
                other.draws.push_back(d);
            }
            list.draws = other.draws;
            for (const auto& d : other.draws) triangles += d.index_count / 3;
            auto behind = v;
            behind.mirrored = true;
            std::copy_n(plane.n, 3, behind.mirror_n);
            behind.mirror_d = plane.d;
            // The console draws with the shape of its screen; the PC here has 16 by 9.
            for (const auto& [base, look] : under) std::swap(scene.materials[base], scene.materials[look]);
            glass = draw(scene, other, texture, behind, int(width), int(width) * kHeight / kWidth, 960, {}, [&](const TextureFragment& f) { blended += f.blended; });
            Reflection reflection{glass, shown->factor, m.lit, &worn};
            with = draw(scene, geometry, texture, v, kWidth, kHeight, 960, {}, {}, &reflection);
            for (const auto& [base, look] : under) std::swap(scene.materials[base], scene.materials[look]);
        }
        const auto display = [&](const Picture& p) {
            std::vector<float> rgb(p.rgb.size());
            if (!grades) {
                for (size_t i = 0; i < rgb.size(); ++i) rgb[i] = p.at(v, i / 3, int(i % 3));
                return rgb;
            }
            const auto& settings = grades->of(v);
            for (size_t i = 0; i < rgb.size(); i += 3) {
                float x[3];
                for (int k = 0; k < 3; ++k) x[k] = std::max(0.f, p.rgb[i + k]) * v.exposure;
                vita::me_grade(settings, x, &rgb[i], v.gamma);
            }
            return rgb;
        };
        const auto a = display(without), b = display(with);
        const auto theirs = pc == "-" ? std::vector<float>(a.size()) : capture(pc);
        const auto before = match(theirs, a, worn), after = match(theirs, b, worn);
        const auto pixels = std::accumulate(worn.begin(), worn.end(), size_t(0));
        char text[400];
        std::snprintf(text, sizeof text, "%s\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%.4f\t%.4f\t%.3f\t%.3f\n", v.name.c_str(), pixels,
                      list.draws.size(), triangles, list.wanted, blended, geometry.draws.size(), main_triangles, before.off, after.off,
                      before.like, after.like);
        table << text;
        std::cout << text << std::flush;
        if (arg.count("--raw")) {  // floats, three for each pixel: light without, light with, shown with, the PC
            std::ofstream raw(out / (v.name + ".f32"), std::ios::binary);
            for (const auto* p : std::initializer_list<const std::vector<float>*>{&without.rgb, &with.rgb, &b, &theirs})
                raw.write(reinterpret_cast<const char*>(p->data()), std::streamsize(p->size() * sizeof(float)));
        }
        // The PC, ours without, ours with the mirror.
        std::vector<uint8_t> bytes(size_t(kWidth) * 3 * kHeight * 3);
        for (int y = 0; y < kHeight; ++y) for (int x = 0; x < kWidth * 3; ++x) for (int k = 0; k < 3; ++k) {
            const auto& from = x < kWidth ? theirs : x < kWidth * 2 ? a : b;
            bytes[(size_t(y) * kWidth * 3 + x) * 3 + k] =
                uint8_t(std::clamp(from[(size_t(y) * kWidth + x % kWidth) * 3 + k], 0.f, 1.f) * 255 + .5f);
        }
        std::ofstream picture(out / (v.name + ".ppm"), std::ios::binary);
        picture << "P6 " << kWidth * 3 << ' ' << kHeight << " 255\n";
        picture.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        if (!picture) fail("cannot write " + v.name);
    }
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        std::map<std::string, std::string> arg;
        for (int i = 1; i + 1 < argc; i += 2) arg[argv[i]] = argv[i + 1];
        if (argc % 2 == 0 || !arg.count("--scene") || !arg.count("--cameras") || !arg.count("--out"))
            fail("me_mirror_view --scene <file.vsc> --cameras <tsv> --out <dir> [--lines 272] [--room indices]");
        return run(arg);
    } catch (const std::exception& e) {
        std::cerr << "me_mirror_view: " << e.what() << '\n';
        return 1;
    }
}
