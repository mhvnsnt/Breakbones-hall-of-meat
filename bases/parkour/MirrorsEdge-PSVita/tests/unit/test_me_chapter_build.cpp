// A chapter of another build, or half of one, is not offered (docs/engine/platform-chapter-of-another-build.md). No game data.
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

#include "temp_dir.h"
#include "test.h"
#include "vita/me_chapter_build.h"

namespace {
using namespace amr;
namespace fs = std::filesystem;

std::string read(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

// Two zones and one live set, with the scenes that the level pack names.
void cook(const fs::path& folder) {
    const auto package = folder / "Dock.upk";
    write(package, "a package of the PC game");
    for (const char* zone : {"E0", "E1", "L0"}) {
        write(folder / zone / "zone.levels", "BuildDock_p\n");
        for (int i = 0; i < 3; ++i) {
            write(package, "package " + std::to_string(i));
            CHECK(LevelCollisionSourceHashes::append_sample((folder / zone / "alc3.sources").string(), package.string(), Sha256Digest{}));
        }
    }
    fs::remove(package);
    vita::levels::Directory d;
    d.header.version = '3';
    d.header.levels = 1;
    d.levels.resize(1);
    std::strcpy(d.levels[0].name, "Dock_A");
    for (int i = 0; i < 2; ++i) {
        Sha256Digest scene;
        scene.fill(uint8_t(i + 1));
        d.sources.push_back(scene);
        std::string sidecar("VSL1\1\0\0\0", 8);
        sidecar.append(reinterpret_cast<const char*>(scene.data()), scene.size());
        sidecar.resize(56);
        write(folder / ("E" + std::to_string(i)) / "scene/BuildDock_p.vsc", "scene");
        write(folder / ("E" + std::to_string(i)) / "scene/BuildDock_p.vsc.vsl", sidecar);
    }
    d.header.bytes = uint32_t(sizeof d.header + sizeof d.levels[0] + d.source_bytes());
    d.header.checksum = d.checksum();
    const uint32_t zones = 2;
    std::string pack(reinterpret_cast<const char*>(&d.header), sizeof d.header);
    pack.append(reinterpret_cast<const char*>(d.levels.data()), sizeof d.levels[0]);
    pack.append(reinterpret_cast<const char*>(&zones), sizeof zones);
    pack.append(reinterpret_cast<const char*>(d.sources.data()), zones * sizeof(Sha256Digest));
    write(folder / "levels.vlp", pack);
}
}  // namespace

TEST(me_a_chapter_of_another_build_is_not_offered) {
    // The chapter registry is process-wide. SP81 already owns Dock_p in the campaign tests.
    std::istringstream table("chapter\tSP85\tTest\tBuildDock_p\t2\nlevel\tDock_A\t0\nlevel\tDock_B\t1\ncheckpoint\tStart\t0\t0\ndefault\tStart\n"
                             "live\t0\tDock_B\n");
    campaign::add_chapters(table);
    const auto* spec = campaign::chapter_for_id("SP85");
    CHECK(spec);
    if (!spec) return;
    CHECK_EQ(spec->provider_count(), 3u);
    amrtest::TempDir root("me-chapter-build-XXXXXX");
    const fs::path base = root.path, folder = base / "sp85";
    const auto problem = [&] { return chapter_build_problem(*spec, folder.string()); };
    const auto starts = [&](const std::string& text) {
        const auto said = problem();
        if (said.rfind(text, 0)) std::printf("  said: %s\n", said.c_str());
        return said.rfind(text, 0) == 0;
    };
    const auto fresh = [&] { fs::remove_all(folder); cook(folder); };
    const std::string f = folder.string();

    fresh();
    CHECK(problem() == "");

    // Of another build: each zone and each live set, with the revision that cooked it.
    const std::string other(64, 'a');
    for (const char* zone : {"/E0", "/E1", "/L0"}) {
        fresh();
        write(f + zone + "/alc3.sources", "@" + other + "\n" + read(f + zone + "/alc3.sources"));
        CHECK(problem() == "stale or cut " + f + zone + "/alc3.sources, cooked by " + other);
    }
    // The scenes of one cook and the pack of another.
    fresh();
    auto sidecar = read(folder / "E1/scene/BuildDock_p.vsc.vsl");
    sidecar[8] ^= 1;
    write(folder / "E1/scene/BuildDock_p.vsc.vsl", sidecar);
    CHECK(starts("level pack cook mismatch at " + f + "/E1/"));

    // Missing. A zone that only a restore needs can be absent as a whole.
    for (const char* zone : {"/E0", "/E1", "/L0"}) {
        fresh();
        fs::remove(f + zone + "/alc3.sources");
        CHECK(problem() == "no " + f + zone + "/alc3.sources");
    }
    fresh();
    fs::remove(folder / "levels.vlp");
    CHECK(starts("invalid level pack"));
    fresh();
    fs::remove_all(folder / "E1");
    CHECK(problem() == "");
    fs::remove_all(folder);
    CHECK(!problem().empty());

    // Cut at any byte of the index, except between two rows, and at any byte of the pack.
    fresh();
    const auto index = read(folder / "E0/alc3.sources"), pack = read(folder / "levels.vlp");
    CHECK_EQ(index.size(), 3u * 193);
    for (size_t n = 0; n < index.size(); ++n) {
        write(folder / "E0/alc3.sources", index.substr(0, n));
        CHECK(n && n % 193 == 0 ? problem().empty() : starts("stale or cut"));
    }
    write(folder / "E0/alc3.sources", index);
    for (size_t n = 0; n < pack.size(); ++n) {
        write(folder / "levels.vlp", pack.substr(0, n));
        CHECK(starts("invalid level pack"));
    }
    write(folder / "levels.vlp", pack);
    CHECK(problem() == "");

    // The installer: no receipt while it writes.
    write(f + ".manifest", "hash  sp85/levels.vlp\n");
    CHECK(problem() == "its install was cut");
    write(f + ".receipt", "{}");
    CHECK(problem() == "");
}
