#include "core/vfs.h"
#include "vita/alice_file.h"
#include "vita/sp00_celeste_fallback.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::vita;
#define CHECK(expr) do { if (!(expr)) { std::cerr << __LINE__ << ": " #expr "\n"; return 1; } } while (0)

static std::string van(char name) {
    // One track, one frame, one second. Include binary padding past a copy buffer.
    std::string data(70001, '\0');
    data.replace(0, 4, "VAN1");
    data[4] = data[8] = data[12] = data[24] = data[52] = 1;
    data[6] = 48;
    data[18] = char(0x80);
    data[19] = 0x3f;
    data[28] = 88;
    data[32] = 2;
    data[88] = name;
    data.back() = char(0xff);
    return data;
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const std::string scenario = argv[1];
    const auto root = fs::temp_directory_path() /
        ("celeste-" + scenario + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    CHECK(fs::create_directory(root));
    struct Cleanup {
        fs::path root;
        ~Cleanup() { fs::remove_all(root); }
    } cleanup{root};
    const auto dir = root / "sp00/characters";
    const auto first = root / "sp01_z0/scene/characters";
    const auto second = root / "sp01b/characters";
    for (auto& folder : {dir, first, second}) fs::create_directories(folder);
    const char* leaf = "celeste-stand.van";
    const auto target = (dir / leaf).string();
    const bool local = scenario == "local";
    const bool missing = scenario == "missing";
    const bool invalid = scenario == "invalid";
    const bool packed = scenario == "packed";
    if (local) std::ofstream(dir / leaf, std::ios::binary) << van('L');
    if (!missing && scenario != "secondary")
        std::ofstream(first / leaf, std::ios::binary) << (invalid ? "bad" : van('A'));
    if (!missing && !packed) std::ofstream(second / leaf, std::ios::binary) << van('B');
    if (!local) CHECK(!vfs::open_stdio(target));
    const auto archive = root / "source.mpk";
    std::string temporary;
    if (packed) {
        // Reuse a raw MPK1 as the only source, like a mounted base.mepak.
        {
            Sp00CelesteFallback seed(dir.string());
            auto file = vfs::File::open(target);
            uint64_t base = 0;
            CHECK(file && file->backing_slice(&temporary, &base) && base == 4096);
            CHECK(fs::copy_file(temporary, archive));
        }
        CHECK(!fs::exists(temporary) && !vfs::exists(target));
        CHECK(fs::remove(first / leaf));
        CHECK(vfs::mount_pack(archive.string(), first.string()));
    }
    auto load = [&]() -> int {
        Sp00CelesteFallback fallback(dir.string());
        FileVersion version{};
        CHECK(vfs::packed_version(target, version) == (!missing && !local));
        CHECK(fs::exists(target) == local);
        if (!missing && !local) {
            auto file = vfs::File::open(target);
            uint64_t base = 0;
            CHECK(file && file->backing_slice(&temporary, &base) && base == 4096);
            CHECK(fs::is_regular_file(temporary) && temporary != archive.string());
        }
        AliceAnim anim;
        std::string why;
        if (missing || invalid) {
            CHECK(!load_alice_anim(target, &anim, &why));
            CHECK(!why.empty());
            return 0;
        }
        const char expected = local ? 'L' : scenario == "secondary" ? 'B' : 'A';
        FILE* file = vfs::open_stdio(target);
        CHECK(file);
        std::string bytes(70001, '\0');
        const auto count = std::fread(bytes.data(), 1, bytes.size(), file);
        const int end = std::fgetc(file);
        std::fclose(file);
        CHECK(count == bytes.size() && end == EOF && bytes == van(expected));
        CHECK(load_alice_anim(target, &anim, &why) && anim.name == std::string(1, expected));
        if (packed) {
            // A nested load must leave the existing VFS entry mounted.
            const auto before = version;
            { Sp00CelesteFallback nested(dir.string()); }
            CHECK(vfs::packed_version(target, version) && version == before);
        }
        return 0;
    };
    CHECK(load() == 0);
    if (packed) {
        vfs::unmount_pack(archive.string());
        CHECK(fs::remove(archive));
    }
    CHECK(temporary.empty() || !fs::exists(temporary));
    CHECK(vfs::exists(target) == local);
    CHECK(fs::is_empty(dir) == !local);
    CHECK(std::distance(fs::directory_iterator(root), fs::directory_iterator{}) == 3);
    return 0;
}
