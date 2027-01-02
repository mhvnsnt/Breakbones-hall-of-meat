// Usage: me_texture_need --scenes <chapter dir> --cameras <tsv> --report <tsv> [--threads 4] [--width 480]
//                        [--against <chapter dir> --gain <tsv>]
//
// How large each picture of a cooked scene is on the screen of the console, from the cameras of a path
// (tools/image_check/README.md, "A camera that moves"). For each material of each zone: the pixels that show it, and
// their share for each size that the picture would need, in doublings of the size it has. A pixel needs a larger
// picture when the console steps over less than one texel of its largest level, along the longer side, which is the one
// that picks the level: past that a larger picture shows nothing more.
#include <array>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "me_path_view.h"

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::me::path_view;

namespace {
[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }

// Steps of a half doubling: need 0 is -3 doublings or less, the last one 5 or more.
constexpr int kSteps = 17;
struct Need {
    uint64_t pixels = 0;
    std::array<uint64_t, kSteps> longer{}, shorter{};
    std::set<size_t> views;
    static int step(float texels) { return std::clamp(int(std::floor(-std::log2(std::max(texels, 1e-6f)) * 2)) + 6, 0, kSteps - 1); }
    void add(const TextureFragment& f, size_t view) {
        ++pixels;
        ++longer[step(f.longer)];
        ++shorter[step(f.shorter)];
        views.insert(view);
    }
};

std::vector<View> read_views(const std::string& path) {
    std::ifstream in(path);
    if (!in) fail("cannot open " + path);
    std::vector<View> out;
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        View v;
        if (!(row >> v.zone >> v.name >> v.eye[0] >> v.eye[1] >> v.eye[2] >> v.yaw >> v.pitch >> v.fov >> v.exposure >> v.gamma))
            fail(path + ": bad row: " + line);
        out.push_back(v);
    }
    return out;
}

// A zone and its pictures. `alone` leaves the light pages out: they are the most of the memory.
struct Shown {
    Zone zone;
    std::vector<Chain> chains;
    std::map<int, std::string> patterns;  // by material
    Shown(const fs::path& root, const std::string& name, bool pictures_only) {
        const auto dir = root / name / "scene";
        fs::path file;
        for (const auto& e : fs::directory_iterator(dir)) if (e.path().extension() == ".vsc") file = e.path();
        std::string why;
        {
            vita::SceneData scene;
            vita::SceneLods lods;
            if (!load_scene_file(file.string(), &scene, &why) ||
                !load_scene_lods(file.string() + ".vsl", file.string(), scene, &lods, &why, false) ||
                !zone.open(std::move(scene), std::move(lods), &why)) fail(file.string() + ": " + why);
        }
        const auto& scene = zone.scene;
        chains.resize(scene.textures.size());
        std::vector<bool> page(scene.textures.size());
        for (const auto& l : scene.lightmaps) page[l.texture_index] = true;
        for (size_t i = 0; i < chains.size(); ++i) {
            TextureData tex;
            const auto own = dir / scene.textures[i], shared = root / "textures" / scene.textures[i];
            if (!read_vita_texture((fs::exists(own) ? own : shared).string(), &tex, &why)) fail(scene.textures[i] + ": " + why);
            if (page[i] && pictures_only) chains[i].levels.push_back({1, 1, {1, 1, 1, 1}});
            else if (!read_chain(tex, &chains[i], &why)) fail(scene.textures[i] + ": " + why);
        }
        std::ifstream list(dir / "patterns.tsv");
        for (std::string line; std::getline(list, line);) {
            const auto tab = line.find('\t');
            patterns[std::stoi(line.substr(0, tab))] = line.substr(tab + 1, line.find('\t', tab + 1) - tab - 1);
        }
    }
};

// `off`: how far the two cooks are apart. `before` and `after`: how far each is from the reference.
struct Gain { uint64_t pixels = 0; double off = 0, before = 0, after = 0; };

int run(int argc, char** argv) {
    std::map<std::string, std::string> arg;
    for (int i = 1; i + 1 < argc; i += 2) arg[argv[i]] = argv[i + 1];
    if (argc % 2 == 0 || !arg.count("--scenes") || !arg.count("--cameras") || !arg.count("--report"))
        fail("usage: me_texture_need --scenes <chapter dir> --cameras <tsv> --report <tsv> [--threads 4] [--width 480] "
             "[--against <chapter dir> --gain <tsv> [--reference <chapter dir>]]");
    const auto views = read_views(arg["--cameras"]);
    const int threads = arg.count("--threads") ? std::stoi(arg["--threads"]) : 4;
    const int width = arg.count("--width") ? std::stoi(arg["--width"]) : 480, height = width * 544 / 960;
    const fs::path root = arg["--scenes"];
    std::ofstream report(arg["--report"]);
    report << "zone\tmaterial_index\tmaterial\ttexture\twidth\theight\tflags\tpixels\tviews";
    for (const char* side : {"longer", "shorter"}) for (int i = 0; i < kSteps; ++i) report << '\t' << side << (i - 6) / 2.;
    report << '\n';
    const fs::path other = arg.count("--against") ? arg["--against"] : "";
    std::ofstream gain;
    if (arg.count("--against")) {
        gain.open(arg.at("--gain"));
        gain << "zone\tpattern\tview\tpixels\toff" << (arg.count("--reference") ? "\tbefore\tafter\n" : "\n");
    }
    for (size_t first = 0; first < views.size();) {
        size_t last = first;
        while (last < views.size() && views[last].zone == views[first].zone) ++last;
        Shown now(root, views[first].zone, !gain.is_open());
        auto& zone = now.zone;
        auto& chains = now.chains;
        const auto& scene = zone.scene;
        const Textures texture = [&](int i) -> const Chain& { return chains[i]; };
        std::unique_ptr<Shown> apart;
        if (gain.is_open()) apart = std::make_unique<Shown>(other, views[first].zone, false);
        std::unique_ptr<Shown> reference;  // the same zone with larger pictures, from the code that the patterns do not use
        if (apart && arg.count("--reference")) reference = std::make_unique<Shown>(arg.at("--reference"), views[first].zone, false);
        std::map<int, std::map<size_t, Gain>> gains;  // -1: everything without a pattern
        std::map<int, Need> needs;
        std::mutex order;
        size_t next = first;
        std::atomic<bool> bad{false};
        const auto work = [&] {
            for (;;) {
                Geometry geometry, again, third;
                size_t view;
                {
                    std::lock_guard<std::mutex> lock(order);
                    if (next == last) return;
                    view = next++;
                    geometry = zone.move(views[view], view == first ? 60 : 2);
                    if (apart) again = apart->zone.move(views[view], view == first ? 60 : 2);
                    if (reference) third = reference->zone.move(views[view], view == first ? 60 : 2);
                }
                std::map<int, Need> mine;
                const auto picture = draw(scene, geometry, texture, views[view], width, height, 960, {}, [&](const TextureFragment& f) {
                    const int m = geometry.draws[f.draw].material_index;
                    if (scene.materials[m].texture_index >= 0) mine[m].add(f, view);
                });
                std::map<int, Gain> off;
                if (apart) {
                    const auto theirs = draw(apart->zone.scene, again, [&](int i) -> const Chain& { return apart->chains[i]; }, views[view], width, height);
                    decltype(draw(scene, geometry, texture, views[view], width, height)) best;
                    if (reference) best = draw(reference->zone.scene, third, [&](int i) -> const Chain& { return reference->chains[i]; }, views[view], width, height);
                    const auto same_place = [&](const auto& a, const auto& b, size_t i) {
                        return a.vertex[i] >= 0 && b.vertex[i] >= 0 && std::abs(a.depth[i] - b.depth[i]) <= .01f * a.depth[i];
                    };
                    for (size_t i = 0; i < theirs.vertex.size(); ++i) {
                        if (!same_place(theirs, picture, i) || (reference && !same_place(theirs, best, i))) continue;
                        int m = apart->zone.scene.draws[apart->zone.owner[theirs.vertex[i]]].material_index;
                        if (!apart->patterns.count(m)) {
                            if (!reference) continue;
                            m = -1;
                        }
                        auto& g = off[m];
                        ++g.pixels;
                        for (int k = 0; k < 3; ++k) {
                            const float a = picture.at(views[view], i, k), b = theirs.at(views[view], i, k);
                            g.off += std::abs(b - a) / 3;
                            if (!reference) continue;
                            const float c = best.at(views[view], i, k);
                            g.before += std::abs(a - c) / 3;
                            g.after += std::abs(b - c) / 3;
                        }
                    }
                }
                std::lock_guard<std::mutex> lock(order);
                for (const auto& [m, g] : off) gains[m][view] = g;
                for (auto& [m, n] : mine) {
                    auto& to = needs[m];
                    to.pixels += n.pixels;
                    for (int i = 0; i < kSteps; ++i) { to.longer[i] += n.longer[i]; to.shorter[i] += n.shorter[i]; }
                    to.views.insert(n.views.begin(), n.views.end());
                }
                if (arg.count("--middle")) {  // what each of 5 points of the picture shows
                    for (float at : {.5f, .6f, .7f, .8f, .9f}) {
                        const size_t i = size_t(at * height) * width + width / 2;
                        if (picture.vertex[i] < 0) continue;
                        const int d = zone.owner[picture.vertex[i]];
                        std::printf("%s\t%.1f\tdraw %d\tmaterial %d\t%s\tdepth %.0f\n", views[view].name.c_str(), at, d,
                                    scene.draws[d].material_index, scene.materials[scene.draws[d].material_index].name.c_str(), picture.depth[i]);
                    }
                }
            }
        };
        std::vector<std::thread> pool;
        for (int t = 0; t < threads; ++t) pool.emplace_back(work);
        for (auto& t : pool) t.join();
        for (const auto& [m, seen] : gains) for (const auto& [view, g] : seen) {
            gain << views[first].zone << '\t' << (m < 0 ? "-" : apart->patterns.at(m)) << '\t' << views[view].name << '\t' << g.pixels << '\t' << g.off;
            if (reference) gain << '\t' << g.before << '\t' << g.after;
            gain << '\n';
        }
        for (const auto& [m, n] : needs) {
            const auto& mat = scene.materials[m];
            const auto& top = chains[mat.texture_index].levels.front();
            report << views[first].zone << '\t' << m << '\t' << mat.name << '\t' << scene.textures[mat.texture_index] << '\t' << top.w << '\t' << top.h
                   << '\t' << mat.flags << '\t' << n.pixels << '\t' << n.views.size();
            for (auto* side : {&n.longer, &n.shorter}) for (auto c : *side) report << '\t' << c;
            report << '\n';
        }
        std::fprintf(stderr, "%s: %zu views, %zu materials seen\n", views[first].zone.c_str(), last - first, needs.size());
        first = last;
    }
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "me_texture_need: " << e.what() << '\n';
        return 2;
    }
}
