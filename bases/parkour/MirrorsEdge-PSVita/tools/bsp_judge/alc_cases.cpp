// alc_cases MODELS ALC_DIR COUNT OUT SEED [PLACES] : boxes near the faces of the level models (or at PLACES, one move each),
// answered by bsp_box from the cooked levels, for emu.py. Moves up, down, level and free, .1 to 100 units.
#include "core/collision_solids.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
using namespace amr;
struct Level {
    std::string name;
    std::vector<Vec3> corners;  // of the triangles
    std::vector<uint64_t> image;
    alc3::View view;
    std::vector<alc3::Part> parts;
    bool open(const std::string& path) {
        std::ifstream f(path, std::ios::binary);
        std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
        if (b.size() < 160) return false;
        image.resize(b.size() / 8 + 1);
        std::memcpy(image.data(), b.data(), b.size());
        const auto* d = reinterpret_cast<const uint8_t*>(image.data());
        const auto word = [&](size_t o) { uint32_t v; std::memcpy(&v, d + o, 4); return size_t(v); };
        if (word(4) != alc3::kSolidsVersion) return false;
        size_t at = alc3::kHeader + word(12) + sizeof(alc3::Front), behind = word(at - 8);
        const size_t shared = word(at - 4), front = behind;
        view.meshes = reinterpret_cast<const alc3::Mesh*>(d + at);
        at += word(136) * sizeof(alc3::Mesh) + shared * 8;
        view.instances = reinterpret_cast<const alc3::Instance*>(d + at);
        view.instance_count = uint32_t(word(148));
        at += word(148) * (sizeof(alc3::Instance) + 4) + word(152) * sizeof(alc3::Node);
        at = (at + word(20) * 3 + 3) & ~size_t(3);
        for (size_t m = 0; m < word(136); ++m) {
            const size_t size = alc3::mesh_bytes(view.meshes[m]);
            auto& from = size < alc3::kSharedBytes ? at : behind;
            parts.emplace_back(d + from, view.meshes[m]);
            from += size;
        }
        view.parts = parts.data();
        bool terrain;
        std::string why;
        if (alc3::prepare_solids(view, at, front - word(24) * 20, d, uint32_t(word(20)), &terrain, &why)) return true;
        std::fprintf(stderr, "%s: %s\n", path.c_str(), why.c_str());
        return false;
    }
};
int main(int argc, char** argv) {
    std::vector<Level> levels;
    std::ifstream f(argv[1], std::ios::binary);
    char name[64];
    uint32_t c[4];
    while (f.read(name, 64) && f.read(reinterpret_cast<char*>(c), 16)) {
        auto& l = levels.emplace_back();
        l.name = name;
        f.seekg(std::streamoff(c[0]) * 64 + std::streamoff(c[1]) * 4, std::ios::cur);
        l.corners.resize(size_t(c[2]) * 3);
        f.read(reinterpret_cast<char*>(l.corners.data()), std::streamsize(c[2]) * 36);
        if (!l.open(std::string(argv[2]) + "/" + name + ".alc")) return std::fprintf(stderr, "no solids for %s\n", name), 1;
        if (l.view.solids->nodes != c[0]) return std::fprintf(stderr, "%s: %u nodes, not %u\n", name, l.view.solids->nodes, c[0]), 1;
    }
    std::vector<Vec3> places;
    if (argc > 6) { std::ifstream p(argv[6]); for (Vec3 v; p >> v.x >> v.y >> v.z;) places.push_back(v); }
    std::ofstream out(argv[4], std::ios::binary);
    std::mt19937 rng(uint32_t(std::atoi(argv[5])));
    std::uniform_real_distribution<float> u(-1, 1);
    long hits = 0, zero = 0, sides = 0;
    const int count = std::atoi(argv[3]);
    for (int i = 0; i < count; ++i) {
        const int which = int(rng() % levels.size());
        const auto& l = levels[size_t(which)];
        Vec3 h{30, 30, i % 3 == 0 ? 90.f : i % 3 == 1 ? 61.f : 30.f}, s, d{u(rng), u(rng), u(rng)};
        if (i % 7 == 0) h = {2, 2, 2};
        if (i % 11 == 0) h = {48, 48, 60};
        if (places.empty()) {
            const auto* t = &l.corners[rng() % (l.corners.size() / 3) * 3];
            const float a = std::fabs(u(rng)), b = std::fabs(u(rng)) * (1 - a);
            for (int k = 0; k < 3; ++k) (&s.x)[k] = (&t[0].x)[k] * (1 - a - b) + (&t[1].x)[k] * a + (&t[2].x)[k] * b + 1.2f * (&h.x)[k] * u(rng);
        } else s = places[rng() % places.size()];
        const int kind = i % 5;
        if (kind == 0) d = {0, 0, 1};
        if (kind == 1) d = {0, 0, -1};
        if (kind == 2) d.z = 0;
        const float want = std::pow(10.f, -1.f + 3.f * std::fabs(u(rng))) / std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        const Vec3 e{s.x + d.x * want, s.y + d.y * want, s.z + d.z * want}, motion{e.x - s.x, e.y - s.y, e.z - s.z};
        // The end that bsp_box works out from the move, so that the PC gets the same.
        const Vec3 end{s.x + motion.x, s.y + motion.y, s.z + motion.z};
        const auto got = alc3::bsp_box(l.view, s, motion, h, true);
        const Vec3 m{end.x - s.x, end.y - s.y, end.z - s.z};
        const float time = got.hit ? box_bsp_time(got.time, std::sqrt(m.x * m.x + m.y * m.y + m.z * m.z)) : 2.f;
        const int hit = got.hit;
        hits += hit; zero += hit && time == 0.f; sides += got.triangle >= 0;
        out.write(reinterpret_cast<const char*>(&which), 4); out.write(reinterpret_cast<const char*>(&s), 12);
        out.write(reinterpret_cast<const char*>(&end), 12); out.write(reinterpret_cast<const char*>(&h), 12);
        out.write(reinterpret_cast<const char*>(&hit), 4); out.write(reinterpret_cast<const char*>(&time), 4);
        out.write(reinterpret_cast<const char*>(&got.normal), 12);
    }
    std::printf("%d cases, %ld hits, %ld at time 0, %ld with a triangle\n", count, hits, zero, sides);
}
