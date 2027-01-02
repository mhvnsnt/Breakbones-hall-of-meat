// Usage: me_beam_cost --scenes <chapter dir> --cameras <tsv> [--threads 1] [--seconds 0] [--backs 1]
//
// What the beams of light (core/me_beam.h) cost at each camera of a path: how many pixels of the console their
// program runs for, in screens, how many of them lie over each other, and how many leave the 8-bit frame as it is.
// The geometry is the one that the console draws (me_path_view.h). The cameras are the ones of ME_ROUTE_TICKS=1.
//
// Rows: `draw` an additive surface of the zone, `camera` one camera, `beam` one material at one camera in pixels of
// 480 x 272: all, seen from the back, of these with light, side of the rim, behind a wall, other pixels without light,
// with light, of these under half a step of 8 bits, before a wall, close to the eye, then the most steps.
// `compare` puts all beams of all cameras of a zone on the 8-bit frame twice: with the first programs, in 32 bits and
// on both sides, and as the console does now (me_beam_half.h, two roundings). Pixels that a shaft covers, how many
// differ, mean and largest difference in steps, how many by more than one, then the same where the frame ends in its darkest quarter.
// --backs 1 also draws the backs that are known to be dark, as beam_backs.flag does.
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "me_path_view.h"
#include "me_beam_half.h"

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::me::path_view;
namespace beam = amr::me::beam;

namespace {
constexpr int kWidth = 480, kHeight = 272;  // half of the console each way

[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }

struct Fragment { int material; float depth, light, facing, eye, wall; bool back, drawn; float half[2]; };

struct Difference {
    size_t pixels = 0, other = 0, over = 0, dark = 0;
    double sum = 0, dark_sum = 0;
    int most = 0, dark_most = 0;
    void add(int before, int now) {
        const int d = std::abs(before - now);
        ++pixels; other += d > 0; over += d > 1; sum += d; most = std::max(most, d);
        if (before < 64) { ++dark; dark_sum += d; dark_most = std::max(dark_most, d); }
    }
};

struct Count {
    size_t pixels = 0, back = 0, back_lit = 0, side = 0, behind = 0, dark = 0, lit = 0, still = 0, near_wall = 0, near_eye = 0;
    float most = 0;  // steps of 8 bits
};

int run(int argc, char** argv) {
    std::map<std::string, std::string> arg;
    for (int i = 1; i + 1 < argc; i += 2) arg[argv[i]] = argv[i + 1];
    if (argc % 2 == 0 || !arg.count("--scenes") || !arg.count("--cameras"))
        fail("usage: me_beam_cost --scenes <chapter dir> --cameras <tsv> [--threads 1] [--seconds 0]");
    std::vector<View> views;
    std::ifstream in(arg["--cameras"]);
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        View v;
        if (!(row >> v.zone >> v.name >> v.eye[0] >> v.eye[1] >> v.eye[2] >> v.yaw >> v.pitch >> v.fov >> v.exposure >> v.gamma))
            fail("bad row: " + line);
        v.seconds = arg.count("--seconds") ? std::stod(arg["--seconds"]) : 0;
        v.beam_backs = true;  // seen here and counted out below
        views.push_back(v);
    }
    if (views.empty()) fail("no camera");
    const int threads = arg.count("--threads") ? std::stoi(arg["--threads"]) : 1;
    const bool backs = arg.count("--backs") && arg["--backs"] != "0";
    const fs::path root = arg["--scenes"];

    for (size_t first = 0; first < views.size();) {
        size_t last = first;
        while (last < views.size() && views[last].zone == views[first].zone) ++last;
        const auto dir = root / views[first].zone / "scene";
        fs::path file;
        for (const auto& e : fs::directory_iterator(dir)) if (e.path().extension() == ".vsc") file = e.path();
        std::string why;
        Zone zone;
        {
            vita::SceneData scene;
            vita::SceneLods lods;
            if (!load_scene_file(file.string(), &scene, &why) ||
                !load_scene_lods(file.string() + ".vsl", file.string(), scene, &lods, &why, false) ||
                !zone.open(std::move(scene), std::move(lods), &why)) fail(file.string() + ": " + why);
        }
        const auto& scene = zone.scene;
        std::vector<Chain> chains(scene.textures.size());
        for (size_t i = 0; i < chains.size(); ++i) {
            TextureData tex;
            const auto own = dir / scene.textures[i], shared = root / "textures" / scene.textures[i];
            if (!read_vita_texture((fs::exists(own) ? own : shared).string(), &tex, &why) || !read_chain(tex, &chains[i], &why))
                fail(scene.textures[i] + ": " + why);
        }
        const Textures texture = [&](int i) -> const Chain& { return chains[i]; };

        for (size_t d = 0; d < scene.draws.size(); ++d) {
            const auto& draw = scene.draws[d];
            if (draw.material_index < 0 || !scene.materials[draw.material_index].has_added_light()) continue;
            const auto& m = scene.materials[draw.material_index];
            const auto l = beam::unpack(m.flags);
            float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
            std::set<std::array<int, 4>> turned;
            for (uint32_t i = 0; i < draw.vertex_count; ++i) {
                const auto& v = scene.vertices[draw.first_vertex + i];
                const float p[3] = {v.x, v.y, v.z};
                for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
                const auto* b = reinterpret_cast<const uint8_t*>(&v) + 12;
                turned.insert({b[4], b[5], b[6], b[7]});
            }
            // Largest angle between the side that a triangle shows and the normals of its corners.
            float turn = 1;
            for (uint32_t t = 0; m.is_beam() && t + 2 < draw.index_count; t += 3) {
                beam::V3 p[3], n[3];
                for (int j = 0; j < 3; ++j) {
                    const auto& q = scene.vertices[draw.first_vertex + scene.indices[draw.first_index + t + j]];
                    p[j] = {q.x, q.y, q.z};
                    n[j] = beam::unpack(reinterpret_cast<const uint8_t*>(&q) + 12).normal;
                }
                const beam::V3 e{p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]}, f{p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
                const beam::V3 g{e[2] * f[1] - e[1] * f[2], e[0] * f[2] - e[2] * f[0], e[1] * f[0] - e[0] * f[1]};
                const float size = std::sqrt(beam::dot(g, g));
                if (size > 0) for (const auto& corner : n) turn = std::min(turn, beam::dot(g, corner) / size);
            }
            std::printf("draw\t%s\t%zu\t%s\tbeam %d kind %d wall %.0f eye %.0f strength %.0f\tcolour %.3f %.3f %.3f\t%u vertices %u triangles %zu frames"
                        "\t%.0f %.0f %.0f to %.0f %.0f %.0f\t%s\tactor %d\tturned %.0f\ttexture %dx%d\n", views[first].zone.c_str(), d, m.name.c_str(), m.is_beam(),
                        int(l.kind), l.wall, l.eye, l.strength, m.loi_color[0], m.loi_color[1], m.loi_color[2], draw.vertex_count,
                        draw.index_count / 3, turned.size(), lo[0], lo[1], lo[2], hi[0], hi[1], hi[2],
                        !(m.flags & vita::kMaterialTwoSided) ? "one side" : (draw.flags & vita::kSceneDarkBehind) ? "dark behind" : "two sides",
                        draw.binding_index, std::acos(std::clamp(turn, -1.f, 1.f)) * 57.2958f,
                        m.texture_index < 0 ? 0 : chains[m.texture_index].levels[0].w, m.texture_index < 0 ? 0 : chains[m.texture_index].levels[0].h);
        }

        std::mutex order;
        size_t next = first;
        std::map<size_t, std::string> lines;
        Difference difference[2];
        const auto work = [&] {
            for (;;) {
                size_t at;
                Geometry geometry;
                {
                    std::lock_guard<std::mutex> lock(order);
                    if (next == last) return;
                    at = next++;
                    geometry = zone.move(views[at], at == first ? 60 : 2);
                }
                const auto& view = views[at];
                std::vector<std::vector<Fragment>> seen(size_t(kWidth) * kHeight);
                const auto picture = draw(scene, geometry, texture, view, kWidth, kHeight, 960, [&](const BeamFragment& f) {
                    const auto l = beam::unpack(f.material.flags);
                    beam::Pixel p;
                    p.view = {};
                    beam::V3 ray{}, room{};
                    for (int j = 0; j < 3; ++j) {
                        const auto& q = scene.vertices[f.corner[j]];
                        const auto c = beam::unpack(reinterpret_cast<const uint8_t*>(&q) + 12);
                        const beam::V3 d{q.x - view.eye[0], q.y - view.eye[1], q.z - view.eye[2]};
                        const auto e = beam::in_frame(c, d), ahead = beam::room_ahead(c, d);
                        for (int k = 0; k < 3; ++k) {
                            p.view[k] += f.weight[j] * e[k]; ray[k] += f.weight[j] * d[k]; room[k] += f.weight[j] * ahead[k];
                        }
                        p.u += f.weight[j] * c.u; p.v += f.weight[j] * c.v;
                    }
                    const float z = p.view[2] / std::sqrt(beam::dot(p.view, p.view));
                    Fragment one{f.draw.material_index, f.depth, f.light, z, (f.depth - beam::near_plane) / l.eye,
                                 beam::plane(l.kind) ? 1.f : beam::gap(room, ray, f.depth) / l.wall, f.back,
                                 backs || !f.back || !(f.draw.flags & vita::kSceneDarkBehind), {f.light, f.light}};
                    if (beam::shaft(l.kind)) for (int cut = 0; cut < 2; ++cut) {
                        p.depth = f.depth;
                        one.half[cut] = beam::shade_half(l, p, ray, room, f.sample[0], f.sample[1], {cut == 1});
                    }
                    seen[f.pixel].push_back(one);
                });
                std::map<int, Count> by;
                Difference local[2];
                size_t covered = 0, all = 0, layers[9]{}, useful = 0;
                for (size_t i = 0; i < seen.size(); ++i) {
                    auto& list = seen[i];
                    const auto drawn = std::count_if(list.begin(), list.end(), [](const Fragment& f) { return f.drawn; });
                    ++layers[std::min<size_t>(drawn, 8)];
                    covered += drawn > 0;
                    if (list.empty()) continue;
                    std::sort(list.begin(), list.end(), [](const Fragment& a, const Fragment& b) { return a.depth < b.depth; });
                    float frame[3];  // the last layer is the nearest one: take them off from the front
                    for (int k = 0; k < 3; ++k) frame[k] = beam::encode(picture.rgb[i * 3 + k] * view.exposure);
                    for (const auto& f : list) {
                        const auto& m = scene.materials[f.material];
                        auto& c = by[f.material];
                        if (f.drawn) { ++c.pixels; ++all; }
                        float step = 0;
                        for (int k = 0; k < 3; ++k) {
                            const float before = beam::add(frame[k], -std::max(f.light, 0.f) * m.loi_color[k] * view.exposure);
                            step = std::max(step, (frame[k] - before) * 255);
                            frame[k] = before;
                        }
                        if (!f.drawn) continue;
                        c.most = std::max(c.most, step);
                        const auto kind = beam::unpack(m.flags).kind;
                        c.back += f.back;
                        c.back_lit += f.back && f.light > 0;
                        if (f.light > 0) { ++c.lit; c.still += step < .5f; c.near_wall += f.wall < 1; c.near_eye += f.eye < 1; }
                        else if (kind != beam::Kind::Cone && f.facing <= (beam::plane(kind) ? 1-std::pow(.5f,1.25f) : .5f)) c.side += !f.back;
                        else if (f.wall <= 0) ++c.behind;
                        else ++c.dark;
                        useful += step >= .5f;
                    }
                    const auto shaft = [&](const Fragment& f) { return beam::shaft(beam::unpack(scene.materials[f.material].flags).kind); };
                    if (std::none_of(list.begin(), list.end(), shaft)) continue;
                    for (int cut = 0; cut < 2; ++cut) for (int k = 0; k < 3; ++k) {
                        int before = int(frame[k] * 255 + .5f), now = before;
                        for (size_t n = list.size(); n--;) {  // the farthest first
                            const auto& f = list[n];
                            const float colour = scene.materials[f.material].loi_color[k] * view.exposure;
                            before = beam::add_full(before, colour, std::max(f.light, 0.f));
                            if (!f.drawn) continue;
                            now = shaft(f) ? f.half[cut] > 0 ? beam::add_half(now, colour, f.half[cut], {cut == 1}) : now
                                           : beam::add_full(now, colour, std::max(f.light, 0.f));
                        }
                        local[cut].add(before, now);
                    }
                }
                const double screen = double(kWidth) * kHeight;
                std::ostringstream text;
                char b[400];
                std::snprintf(b, sizeof b, "camera\t%s\t%s\tcovered %.3f\tscreens %.3f\tuseful %.3f\tlayers", view.zone.c_str(), view.name.c_str(),
                              covered / screen, all / screen, useful / screen);
                text << b;
                for (int i = 1; i < 9; ++i) { std::snprintf(b, sizeof b, " %.3f", layers[i] / screen); text << b; }
                text << '\n';
                for (const auto& [m, c] : by) {
                    std::snprintf(b, sizeof b, "beam\t%s\t%s\t%s\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%.0f\n",
                                  view.zone.c_str(), view.name.c_str(), scene.materials[m].name.c_str(), c.pixels, c.back, c.back_lit, c.side, c.behind,
                                  c.dark, c.lit, c.still, c.near_wall, c.near_eye, c.most);
                    text << b;
                }
                std::lock_guard<std::mutex> lock(order);
                lines[at] = text.str();
                for (int cut = 0; cut < 2; ++cut) {
                    auto& a = difference[cut]; const auto& b = local[cut];
                    a.pixels += b.pixels; a.other += b.other; a.over += b.over; a.sum += b.sum; a.most = std::max(a.most, b.most);
                    a.dark += b.dark; a.dark_sum += b.dark_sum; a.dark_most = std::max(a.dark_most, b.dark_most);
                }
            }
        };
        std::vector<std::thread> pool;
        for (int t = 0; t < threads; ++t) pool.emplace_back(work);
        for (auto& t : pool) t.join();
        for (const auto& [i, text] : lines) std::cout << text;
        std::cout.flush();
        for (int cut = 0; cut < 2; ++cut) if (const auto& d = difference[cut]; d.pixels)
            std::printf("compare\t%s\t%s\t%zu values\t%.2f %% differ\tmean %.4f\tmost %d\tover one step %zu\tdarkest quarter: %zu values\tmean %.4f\tmost %d\n",
                        views[first].zone.c_str(), cut ? "round to zero" : "round to nearest", d.pixels, 100. * d.other / d.pixels,
                        d.sum / d.pixels, d.most, d.over, d.dark, d.dark ? d.dark_sum / d.dark : 0, d.dark_most);
        std::fflush(stdout);
        first = last;
    }
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "me_beam_cost: " << e.what() << '\n';
        return 2;
    }
}
