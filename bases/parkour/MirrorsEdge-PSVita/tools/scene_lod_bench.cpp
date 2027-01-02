// Replay the camera pose samples from a Vita timing log, linearly interpolated
// between receipts. This measures CPU LOD work with a cached destination, not GXM.
#include "vita/scene_lod_stream.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>

using namespace amr::vita;
using Clock = std::chrono::steady_clock;

namespace {
double ms(Clock::time_point from, Clock::time_point to) {
    return std::chrono::duration<double, std::milli>(to-from).count();
}
double cpu_ms(std::clock_t from, std::clock_t to) {
    return 1000. * double(to-from)/CLOCKS_PER_SEC;
}
template<class T> void stats(const char* label, std::vector<T> values) {
    std::sort(values.begin(),values.end());
    if (values.empty()) return;
    auto q = [&](double p) { return double(values[size_t(std::ceil(p*values.size()))-1]); };
    std::printf("%-26s %.3f / %.3f / %.3f / %.3f\n",label,q(.5),q(.95),q(.99),q(1));
}

Camera lerp(const Camera& a, const Camera& b, float t) {
    Camera c = a;
    c.x += t*(b.x-a.x);
    c.y += t*(b.y-a.y);
    c.z += t*(b.z-a.z);
    c.yaw += t*std::remainder(b.yaw-a.yaw, 6.28318530718f);
    c.pitch += t*(b.pitch-a.pitch);
    c.fov_y += t*(b.fov_y-a.fov_y);
    return c;
}
}

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr,"usage: %s source.vsc vita-timing.log\n",argv[0]);
        return 2;
    }
    SceneData scene;
    SceneLods lods;
    std::string error;
    if (!load_scene_file(argv[1], &scene, &error) ||
        !load_scene_lods(std::string(argv[1])+".vsl", argv[1], scene, &lods, &error)) {
        std::fprintf(stderr,"%s\n",error.c_str());
        return 1;
    }
    std::map<int,Camera> poses;
    std::ifstream log(argv[2]);
    for (std::string line; std::getline(log,line);) {
        Camera c;
        int n;
        if (std::sscanf(line.c_str(),
                        "render pose f%d pawn (%*f %*f %*f) camera (%f %f %f) yaw/pitch (%f %f) fovy %f near/far %f/%f",
                        &n,&c.x,&c.y,&c.z,&c.yaw,&c.pitch,&c.fov_y,&c.znear,&c.zfar) == 9) poses[n]=c;
    }
    if (poses.size() < 2) { std::fprintf(stderr,"no camera route\n"); return 1; }

    std::vector<float> source_centers;
    for (const auto& d : scene.draws) {
        double x = 0, y = 0, z = 0;
        for (size_t j = d.first_vertex; j < size_t(d.first_vertex)+d.vertex_count; ++j) {
            x += scene.vertices[j].x;
            y += scene.vertices[j].y;
            z += scene.vertices[j].z;
        }
        source_centers.insert(source_centers.end(), {d.vertex_count ? float(x/d.vertex_count) : 0.f,
                                                    d.vertex_count ? float(y/d.vertex_count) : 0.f,
                                                    d.vertex_count ? float(z/d.vertex_count) : 0.f});
    }
    SceneLodOptions opt;
    opt.index16 = true;
    std::vector<uint16_t> before(scene.indices.size()), after(scene.indices.size());
    SceneLodStream stream;
    auto start = Clock::now();
    if (!stream.reset(lods,scene.draws,&source_centers,opt,after.data(),after.size()*2)) return 1;
    std::printf("%zu pose samples f%d..f%d, %zu clusters, %zu groups, seed %.3f ms\n",
                poses.size(),poses.begin()->first,poses.rbegin()->first,lods.clusters.size(),lods.groups.size(),ms(start,Clock::now()));
    std::printf("slices %zu B, largest %zu B, per-frame soft budget %zu B\n",
                stream.capacity_bytes(),stream.max_group_bytes(),SceneLodStream::kFrameBytes);

    std::vector<SceneDraw> draws;
    std::vector<float> centers;
    std::vector<uint32_t> indices;
    std::vector<int> selection;
    std::vector<double> old_ms, new_ms, select_ms, upload_ms;
    std::vector<size_t> old_bytes,new_bytes,pending;
    constexpr float aspect = 960.f/544.f;
    auto next = std::next(poses.begin());
    Camera cam;
    for (int f = poses.begin()->first; f <= poses.rbegin()->first; ++f) {
        if (f > next->first) ++next;
        const auto prev = std::prev(next);
        cam = lerp(prev->second,next->second,float(f-prev->first)/float(next->first-prev->first));
        const auto old_start = std::clock();
        size_t bytes = 0;
        if (scene_lod_plan(lods,scene.draws,cam,960,aspect,0,&selection,&draws,&indices,&centers,&source_centers,false,&opt)) {
            // Volatile to keep the legacy scalar stores scalar on host Release.
            for (const auto& d : draws) {
                volatile auto* dst = before.data()+d.first_index;
                for (uint32_t j = 0; j < d.index_count; ++j) dst[j] = uint16_t(indices[d.first_index+j]);
            }
            bytes = indices.size()*2;
        }
        const auto old_end = std::clock();
        stream.select(cam,960,aspect,0);
        const auto selected = std::clock();
        const auto update = stream.upload();
        const auto end = std::clock();
        if (!std::equal(selection.begin(),selection.end(),stream.selection().begin())) {
            std::fprintf(stderr,"selection mismatch f%d\n",f); return 1;
        }
        if (f >= 1531 && f <= 3902) {
            old_ms.push_back(cpu_ms(old_start,old_end));
            new_ms.push_back(cpu_ms(old_end,end));
            select_ms.push_back(cpu_ms(old_end,selected));
            upload_ms.push_back(cpu_ms(selected,end));
            old_bytes.push_back(bytes);
            new_bytes.push_back(update.bytes);
            pending.push_back(stream.pending());
        }
    }
    const size_t last_pending = stream.pending();
    size_t drain = 0;
    while (stream.pending() && drain < lods.groups.size()) { stream.upload(); ++drain; }
    if (stream.pending() || stream.draws().size()!=draws.size() || stream.centers()!=centers) return 1;
    for (size_t i = 0; i < draws.size(); ++i) {
        const auto& a = draws[i];
        const auto& b = stream.draws()[i];
        if (a.index_count!=b.index_count || a.first_vertex!=b.first_vertex ||
            a.vertex_count!=b.vertex_count || a.binding_index!=b.binding_index ||
            a.material_index!=b.material_index || a.lightmap_index!=b.lightmap_index || a.flags!=b.flags ||
            !std::equal(before.begin()+a.first_index,before.begin()+a.first_index+a.index_count,
                        after.begin()+b.first_index)) {
            std::fprintf(stderr,"draw mismatch after drain at %zu\n",i); return 1;
        }
    }
    std::printf("fight samples %zu, percentiles p50 / p95 / p99 / max; final drain %zu frames for %zu groups\n",
                old_ms.size(),drain,last_pending);
    stats("old copied bytes",old_bytes);
    stats("new copied bytes",new_bytes);
    stats("old total CPU ms",old_ms);
    stats("new total CPU ms",new_ms);
    stats("new select only CPU ms",select_ms);
    stats("new upload only CPU ms",upload_ms);
    stats("new pending groups",pending);
    std::puts("Selection matches every frame; final ordered draw payload matches full rebuild.");
}
