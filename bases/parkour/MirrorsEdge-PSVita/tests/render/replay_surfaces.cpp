// Host probe for a private --shared-textures --streamed --mirrors cook.
// Usage: replay_surfaces FILE.vsc [x y z yaw_degrees pitch_degrees horizontal_fov]
// Count opaque and glass reflections, plus displacement fields before colour opacity
// rejection. No GXM, gameplay visibility, lamps, material replacements or NPCs.
// Timings cover just the opaque reflection selector on the same sorted list.
// Example build from the repository root with a release Ninja host build:
// c++ -O3 -std=c++17 -ffp-contract=off -DAMR_TEST_SWITCHES -DAMR_WORK_COUNTS -Isrc -Itools
//   tests/render/replay_surfaces.cpp build/CMakeFiles/amr_unit_tests.dir/src/vita/{scene_file,scene_lod,scene_lod_stream,scene_batch,camera}.cpp.o
//   build/libamr_core.a -llzo2 -llz4 -lz -lzstd -o build/replay_surfaces
// Mirror bind counts assume HSR and the specialized linear/sRGB programs.
#include "core/me_mirror.h"
#include "me_mirror_rows.h"
#include "vita/me_scene_material.h"
#include "me_path_view.h"
#include "vita/render_surfaces.h"
#include "vita/scene_materials.h"
#include "vita/decal.h"
#include <ctime>
#include <iostream>
#include <numeric>

using namespace amr;
using namespace amr::vita;
namespace fs = std::filesystem;

struct Entry { uint64_t key; const SceneDraw* draw; };
struct Counts {
    unsigned draws = 0, vp = 0, fp = 0, repeats = 0, fresnel = 0;
};

using Trace = std::vector<std::pair<const SceneDraw*, int>>;

template<bool fast, bool trace = false>
Counts replay(const SceneTables& tables, const std::vector<Entry>& opaque,
              const std::vector<const MirrorLook*>& looks, Trace* order = nullptr) {
    Counts counts;
    int vp = -1, fp = -1;
    for (auto it=opaque.begin(); it!=opaque.end();) {
        const auto& entry = *it++;
        const auto& d = *entry.draw;
        const auto* material = tables.picture(d).material;
        const auto* look = reflection_for(true, looks, d, d.binding_index);
        if (!material || !look || tables.materials().shown(d.material_index) != d.material_index) {
            vp = fp = -1;
            continue;
        }
        const bool vertex = material->flags & kMaterialVertexLight;
        const int mode = vertex ? 2 : int((entry.key >> 53) & 1);
        const int program = 2 * mode + int(look->opacity[2] > 0);
        counts.vp += vp != vertex;
        counts.fp += fp != program;
        vp = vertex;
        fp = program;
        counts.fresnel += fp & 1;
        ++counts.draws;
        if constexpr (trace) order->emplace_back(&d, fp);
        if (fast) {
            while (it != opaque.end() && repeat_reflection(d, *it->draw, it->draw->binding_index, it->key)) {
                if constexpr (trace) order->emplace_back(it->draw, fp);
                ++counts.repeats;
                ++counts.draws;
                counts.fresnel += fp & 1;
                ++it;
            }
        }
    }
    return counts;
}

// Check every rejected draw against its published index slice, independently
// of the stream's cluster bounds. Require a common outside clip plane.
void check_rejection(const SceneData& scene, const std::vector<uint16_t>& indices,
                     const SceneDraw& d, const float* wvp) {
    unsigned outside = 63;
    for (unsigned j = 0; j < d.index_count; ++j) {
        const auto& v = scene.vertices.at(d.first_vertex + indices.at(d.first_index + j));
        const auto clip = [&](int k) {
            return v.x*wvp[k] + v.y*wvp[k+4] + v.z*wvp[k+8] + wvp[k+12];
        };
        const float w = clip(3);
        unsigned mask = 0;
        for (int k = 0; k < 3; ++k) {
            if (clip(k) < -w) mask |= 1u << (k*2);
            if (clip(k) > w) mask |= 2u << (k*2);
        }
        outside &= mask;
    }
    if (!outside) throw std::runtime_error("rejected a potentially visible displacement field");
}

// A controlled stress view, 120 units in front of the authored plane.
// Only the static opaque part of the second view, before any NPC submission.
void mirror_probe(const me::Mirror& mirror, const me::path_view::Zone& zone, const std::vector<bool>& srgb) {
    Plane plane;
    float eye[3];
    for (int i=0; i<3; ++i) {
        plane.n[i] = mirror.normal[i];
        plane.d += plane.n[i]*mirror.place[i];
        eye[i] = mirror.place[i] + 120*plane.n[i];
    }
    constexpr float aspect = 960.f/544;
    Camera camera{eye[0], eye[1], eye[2]};
    camera.yaw = std::atan2(-plane.n[1], -plane.n[0]);
    camera.pitch = std::asin(-plane.n[2]);
    camera.fov_y = camera_vertical_fov(90, aspect);
    camera.zfar = 1000000;
    auto view = mirrored_view(camera,aspect,272,plane);
    view.reach = mirror.reach;
    SecondList list;
    const auto geometry = zone.look(view, mirror_index_capacity(0), zone.console_options().bias, &list);
    std::vector<Entry> order;
    for (const auto& d : geometry.draws) {
        if (d.material_index < 0 || scene_draw_moves(d)) continue;
        const auto& m = zone.scene.materials.at(d.material_index);
        if (m.flags & (kMaterialTranslucent|kMaterialAdditive|kMaterialModulate|kMaterialMasked)) continue;
        const bool vc = m.flags & kMaterialVertexLight;
        const int lm = vc || d.lightmap_index < 0 ? -1 : zone.scene.lightmaps.at(d.lightmap_index).texture_index;
        order.push_back({(uint64_t(vc)<<55) | (uint64_t(bool(m.flags & kMaterialTwoSided))<<54) |
                         (uint64_t(lm+1)<<20) | (uint64_t(m.texture_index+1)<<4), &d});
    }
    std::stable_sort(order.begin(), order.end(), [](auto a,auto b){ return a.key < b.key; });
    unsigned vp = 0, fp = 0;
    SecondPrograms state;
    int vertices[2], fragments[3];
    for (const auto& e : order) {
        const auto& m = zone.scene.materials[e.draw->material_index];
        const bool vc = m.flags & kMaterialVertexLight;
        vp += state.vertex(&vertices[vc]);
        fp += state.fragment(&fragments[vc ? 2 : int(m.texture_index>=0 && srgb.at(m.texture_index))]);
    }
    std::cout << "mirror120 static opaque=" << order.size() << " vp=" << vp << " fp=" << fp << '\n';
}

int main(int argc, char** argv) try {
    if (argc != 2 && argc != 8) throw std::runtime_error("expected a scene and optionally six camera values");
    const fs::path file(argv[1]), dir = file.parent_path();
    SceneData input;
    SceneLods lods;
    std::string why;
    if (!load_scene_file(file.string(), &input, &why) ||
        !load_scene_lods(file.string()+".vsl", file.string(), input, &lods, &why, false)) throw std::runtime_error(why);
    me::mirror::Rows rows;
    rows.read(dir);
    if (rows.materials.empty()) throw std::runtime_error("missing reflection table");
    me::path_view::Zone zone;
    if (!zone.open(std::move(input), std::move(lods), &why)) throw std::runtime_error(why);
    const auto& scene = zone.scene;
    std::string pose;
    if (argc == 2) std::getline(std::ifstream(file.string()+".views"), pose);
    else for (int i=2; i<8; ++i) pose += std::string(argv[i]) + ' ';
    ScenePose p;
    if (!parse_scene_pose(pose, p)) throw std::runtime_error("bad pose");
    constexpr float aspect = 960.f/544;
    Camera camera{p.x, p.y, p.z, p.yaw*.01745329252f, p.pitch*.01745329252f};
    camera.fov_y = camera_vertical_fov(p.hfov,aspect);
    camera.zfar = 1000000;
    float wvp[16];
    camera_view_projection(camera,aspect,wvp);
    const auto options = zone.console_options();
    SceneLodStream stream;
    std::vector<uint16_t> indices(scene.indices.size());
    std::vector<float> centers;
    for (const auto& d : scene.draws) {
        double x = 0, y = 0, z = 0;
        for (unsigned j = 0; j < d.vertex_count; ++j) {
            const auto& v = scene.vertices.at(d.first_vertex + j);
            x += v.x; y += v.y; z += v.z;
        }
        const auto n = std::max(1u, d.vertex_count);
        centers.insert(centers.end(), {float(x/n), float(y/n), float(z/n)});
    }
    if (!stream.reset(zone.lods,scene.draws,&centers,options,indices.data(),indices.size()*2))
        throw std::runtime_error("invalid LOD stream");
    stream.select(camera,960,aspect,options.bias);
    stream.upload(SIZE_MAX);
    SceneTables tables;
    std::vector<int> slots(scene.textures.size());
    std::iota(slots.begin(), slots.end(), 0);
    tables.publish(scene, scene.textures, slots);
    std::vector<bool> srgb;
    for (const auto& name : scene.textures) {
        auto path = dir / name;
        if (!fs::exists(path)) path = dir.parent_path().parent_path() / "textures" / name;
        char h[8];
        if (!std::ifstream(path,std::ios::binary).read(h,8) || std::memcmp(h,"VTX1",4))
            throw std::runtime_error("missing VTX1 " + path.string());
        srgb.push_back(h[7] & 1);
    }
    std::vector<const MirrorLook*> all(scene.materials.size()), strong(all);
    unsigned planar = 0;
    for (const auto& m : scene.materials) {
        MeMaterialLook look;
        std::string path;
        size_t slot = 0;
        if (look.parse(m.name, &path, &slot) && !look.mirror.empty() && look.mirror != "UNDER") {
            const auto mirror = me::Mirror::read(look.mirror);
            if (!mirror) throw std::runtime_error("invalid mirror");
            ++planar;
            mirror_probe(*mirror,zone,srgb);
        }
    }
    for (const auto& d : scene.draws) if (const auto* row = rows.of(scene,d)) {
        const auto i = size_t(d.material_index);
        all[i] = &row->second.look;
        if (strong_reflection(*all[i], scene.materials[i].flags)) strong[i] = all[i];
    }
    for (const auto* list : {&scene.draws, &stream.draws()}) {
        std::vector<Entry> opaque;
        const auto& positions = list == &scene.draws ? centers : stream.centers();
        std::vector<std::pair<float, size_t>> blended;
        unsigned moving = 0, fields = 0, runs = 0, matrices = 0;
        std::vector<size_t> panes;
        int mover = -2;
        const SurfaceEffect* bound = nullptr;
        for (const auto& d : *list) {
            if (!d.index_count || tables.off(d)) continue;
            const auto [m, slot, lm] = tables.picture(d);
            if (!m) continue;
            const unsigned flags = m->flags;
            const bool blend = flags & (kMaterialTranslucent | kMaterialAdditive | kMaterialModulate);
            if (m->surface) {
                moving += m->surface->motion.active();
                if (blend && m->surface->bends()) {
                    ++fields;
                    panes.push_back(size_t(&d-list->data()));
                    runs += !same_field(bound, *m->surface, list->size());
                    bound = m->surface.get();
                    matrices += mover != d.binding_index;
                    mover = d.binding_index;
                }
            }
            if (blend && m->opacity() != 0.f) {
                const auto i = size_t(&d-list->data());
                const auto* c = &positions[3*((d.flags & kSceneDecalOnGlass) ? glass_under(*list,i) : i)];
                const float x = c[0]-p.x, y = c[1]-p.y, z = c[2]-p.z;
                const bool wall = (d.flags & (kSceneDecal | kSceneDecalOnGlass)) == kSceneDecal;
                blended.emplace_back(wall ? -INFINITY : -(x*x+y*y+z*z), i);
            }
            if (blend || (flags & kMaterialMasked)) continue;
            const uint64_t key = (uint64_t(bool(flags & kMaterialVertexLight)) << 55) |
                (uint64_t(bool(flags & kMaterialTwoSided)) << 54) | (uint64_t(slot >= 0 && srgb.at(slot)) << 53) |
                (uint64_t(m->vision_amount(false)>0) << 52) | (uint64_t(flags >> 16) << 36) |
                (uint64_t(lm+1) << 20) | (uint64_t(slot+1) << 4);
            opaque.push_back({key,&d});
        }
        // Every intervening non-reflective draw breaks the program run.
        // Particle draws are absent in this scene-only replay.
        std::sort(blended.begin(),blended.end());
        Counts glass;
        int vp = -1, fp = -1;
        for (const auto& item : blended) {
            const auto& d = list->at(item.second);
            const auto [m, slot, lm] = tables.picture(d);
            const auto* look = reflection_for(true, all, d, d.binding_index);
            if (!look || m->has_depth_gain() || m->has_added_light() || (d.flags & kSceneDecalBrightens)) {
                vp = fp = -1;
                continue;
            }
            if (reflection_for(true, strong, d, d.binding_index) != look)
                throw std::runtime_error("strong dropped reflective glass");
            const bool vertex = m->flags & kMaterialVertexLight;
            const int mode = vertex ? 2 : int(slot >= 0 && srgb.at(slot));
            const int program = 2*mode + int(look->opacity[2] > 0);
            glass.vp += vp != vertex;
            glass.fp += fp != program;
            vp = vertex;
            fp = program;
            ++glass.draws;
            glass.fresnel += fp & 1;
        }
        // A bound draw stays at its baked transform for this probe.
        if (list == &stream.draws()) {
            trim_distortion(panes, [&](size_t i) {
                const bool keep = scene_bounds_visible(stream.group_box(i), wvp);
                if (!keep) check_rejection(scene, indices, list->at(i), wvp);
                return keep;
            });
            runs = matrices = 0;
            bound = nullptr;
            mover = -2;
            for (auto i : panes) {
                const auto& d = list->at(i);
                const auto* effect = tables.picture(d).material->surface.get();
                runs += !same_field(bound, *effect, panes.size());
                bound = effect;
                matrices += mover != d.binding_index;
                mover = d.binding_index;
            }
        }
        std::stable_sort(opaque.begin(),opaque.end(),[](auto a,auto b){ return a.key < b.key; });
        std::cout << (list == &scene.draws ? "source" : "LOD") << " draws=" << list->size()
                  << " planar=" << planar << " motion=" << moving << " fields=" << fields
                  << " kept=" << panes.size() << " runs=" << runs << " matrices=" << matrices << " opaque=" << opaque.size()
                  << " glass=" << glass.draws << " glass_vp=" << glass.vp << " glass_fp=" << glass.fp
                  << " glass_fresnel=" << glass.fresnel << '\n';
        for (const auto* looks : {&all,&strong}) {
            Trace before, after;
            const auto old = replay<false,true>(tables,opaque,*looks,&before);
            const auto now = replay<true,true>(tables,opaque,*looks,&after);
            if (before != after || old.draws != now.draws || old.vp != now.vp || old.fp != now.fp || old.fresnel != now.fresnel)
                throw std::runtime_error("changed reflection submissions");
            std::cout << (looks == &all ? "all" : "strong") << " draws=" << now.draws << " vp=" << now.vp
                      << " fp=" << now.fp << " fresnel=" << now.fresnel << " repeated=" << now.repeats;
            if (list == &stream.draws()) {
                std::vector<double> times[2];
                volatile unsigned sink = 0;
                for (int i=0; i<18; ++i) {
                    const bool fast = (i ^ (i/2)) & 1;
                    const auto start = std::clock();
                    for (int n=0; n<2000; ++n) {
                        auto c = fast ? replay<true>(tables,opaque,*looks) : replay<false>(tables,opaque,*looks);
                        sink += c.draws + c.vp + c.fp + c.fresnel;
                    }
                    times[fast].push_back((std::clock()-start)*1e6/CLOCKS_PER_SEC/2000);
                }
                for (auto& t : times) {
                    std::sort(t.begin(),t.end());
                    std::cout << (&t == times ? " before_us=" : " after_us=") << t[t.size()/2];
                }
            }
            std::cout << '\n';
        }
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
