// The 52-byte and the 32-byte skin kernels on the same poses, byte for byte.
//   skin_kernel_proof CHARACTERS_DIR [POSES|- [PART PARTS]]
// POSES is what me_auto_player writes with ME_ROUTE_POSES: every palette of a
// played route. Meshes and clips the route does not show are then covered with
// every clip of the folder that fits their skeleton, at 30 poses a second.
// PART PARTS takes one pose in PARTS, so that several runs share the work.
// Built for x86, arm64 and the console's ARMv7: docs/engine/perf-skin-lines.md.
#include "vita/me_skin.h"
#include "vita/skin_kernel.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace amr;
using namespace amr::vita;

namespace {
struct Mesh {
    std::string name;
    AliceMesh split, lines;
    size_t rigid = 0, route = 0, clips = 0, different = 0, irregular = 0;
    std::vector<AliceDrawVertex> old, now;
    std::vector<float> normals;
    SkinPalette bones;

    void load(const std::string& dir) {
        std::string error;
        if (!load_alice_mesh(dir + "/" + name, &split, &error, BindNormals::Authored, SkinLayout::Split) ||
            !load_alice_mesh(dir + "/" + name, &lines, &error, BindNormals::Authored, SkinLayout::Lines)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            std::exit(2);
        }
        for (const auto& line : lines.lines) rigid += line.influences == 1;
        // The buffers of render.cpp start as zero bytes, never as defaults.
        old.resize(split.vertices.size());
        now.resize(split.vertices.size());
        std::memset(static_cast<void*>(old.data()), 0, old.size() * sizeof old[0]);
    }
    void compare(const std::vector<Mat4>& palette) {
        me_skin::normal_palette(palette, normals);
        bones.build(palette);
        irregular += !bones.regular;
        const size_t count = old.size();
        std::memset(static_cast<void*>(now.data()), 0xa5, count * sizeof now[0]);
        for (size_t at = 0; at < count; at += 256) {  // Sp01SkinBatch::run_lane
            const size_t end = std::min(count, at + 256);
            me_skin::skin_split_range(split, palette, normals, old.data(), at, end);
            skin_lines_range(lines, bones, now.data(), at, end);
        }
        if (std::memcmp(old.data(), now.data(), count * sizeof old[0]) == 0) return;
        for (size_t i = 0; i < count; ++i) {
            if (std::memcmp(&old[i], &now[i], sizeof old[i]) == 0) continue;
            if (!different++)
                std::printf("%s vertex %zu: %a %a %a %02x%02x%02x, now %a %a %a %02x%02x%02x\n", name.c_str(), i,
                            old[i].x, old[i].y, old[i].z, old[i].nx, old[i].ny, old[i].nz, now[i].x, now[i].y,
                            now[i].z, now[i].nx, now[i].ny, now[i].nz);
        }
    }
};

bool number(std::FILE* f, uint32_t* v) { return std::fread(v, sizeof *v, 1, f) == 1; }
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const std::string dir = argv[1];
    set_skin_impl(SkinImpl::Neon);
    std::map<std::string, Mesh> meshes;
    std::vector<std::pair<std::string, AliceAnim>> clips;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        const auto name = entry.path().filename().string();
        if (entry.path().extension() == ".vsk") {
            auto& mesh = meshes[name];
            mesh.name = name;
            mesh.load(dir);
        } else if (entry.path().extension() == ".van") {
            std::string error;
            auto& clip = clips.emplace_back(name, AliceAnim{}).second;
            if (!load_alice_anim(entry.path().string(), &clip, &error)) return 2;
        }
    }
    const uint64_t parts = argc > 4 ? std::max(1, std::atoi(argv[4])) : 1, part = argc > 4 ? std::atoi(argv[3]) : 0;
    uint64_t turn = 0;
    const auto mine = [&] { return turn++ % parts == part; };
    std::vector<Mat4> palette;
    if (argc > 2 && std::strcmp(argv[2], "-")) {
        std::FILE* in = std::fopen(argv[2], "rb");
        char magic[4];
        uint32_t count = 0, length = 0, bones = 0, id = 0;
        if (!in || std::fread(magic, 4, 1, in) != 1 || std::memcmp(magic, "ASP1", 4) || !number(in, &count)) return 2;
        std::vector<Mesh*> named;
        for (uint32_t i = 0; i < count; ++i) {
            if (!number(in, &length) || length > 255) return 2;
            std::string name(length, 0);
            if (std::fread(&name[0], length, 1, in) != 1 || !meshes.count(name)) {
                std::fprintf(stderr, "no mesh %s\n", name.c_str());
                return 2;
            }
            named.push_back(&meshes[name]);
        }
        while (number(in, &id)) {
            if (id >= named.size() || !number(in, &bones) || bones != named[id]->split.bones.size()) return 2;
            palette.resize(bones);
            if (std::fread(palette.data(), sizeof(Mat4), bones, in) != bones) return 2;
            if (!mine()) continue;
            named[id]->compare(palette);
            ++named[id]->route;
        }
        std::fclose(in);
    }
    std::vector<BoneXform> pose;
    for (auto& entry : meshes) {
        auto& mesh = entry.second;
        std::vector<BoneXform> bind;
        for (const auto& bone : mesh.split.bones) bind.push_back(bone.ref);
        const auto at = [&](const std::vector<BoneXform>& local, int step) {
            if (!mine()) return;
            const Mat4 world = alice_actor_matrix_scaled({float(step * 37 - 5000), float(9000 - step * 11), 12000.f},
                                                         step * 1777, step % 3 ? 1.f : 1.25f);
            alice_skin_palette(mesh.split, local, world, &palette);
            mesh.compare(palette);
            ++mesh.clips;
        };
        at(bind, 0);
        for (const auto& clip : clips) {
            if (clip.second.tracks.size() != mesh.split.bones.size()) continue;
            const int steps = std::max(1, int(clip.second.duration * 30.f));
            for (int step = 0; step < steps; ++step) {
                alice_pose(mesh.split, clip.second, float(step) / 30.f, true, false, &pose);
                at(pose, step);
            }
        }
    }
    size_t compared = 0, different = 0, unseen = 0;
    std::printf("mesh\tvertices\trigid\tunit\troute poses\tclip poses\tirregular palettes\tdifferent\n");
    for (const auto& entry : meshes) {
        const auto& m = entry.second;
        std::printf("%s\t%zu\t%zu\t%d\t%zu\t%zu\t%zu\t%zu\n", m.name.c_str(), m.old.size(), m.rigid,
                    int(m.lines.unit_normals), m.route, m.clips, m.irregular, m.different);
        compared += m.old.size() * (m.route + m.clips);
        different += m.different;
        unseen += !m.route;
    }
    std::printf("%zu meshes, %zu not on the route, %zu vertices compared, %zu different\n", meshes.size(), unseen,
                compared, different);
    return different ? 1 : 0;
}
