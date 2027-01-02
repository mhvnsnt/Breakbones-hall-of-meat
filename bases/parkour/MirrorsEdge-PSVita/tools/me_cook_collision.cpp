// Validate PC static geometry and trigger hulls through the runtime ALC3 reader.
#include <cstdio>
#include <filesystem>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/collision.h"
#include "core/level_collision.h"
#include "core/me_placement.h"
#include "core/me_runtime.h"
#include "core/me_title.h"
#include "core/me_world.h"

namespace fs = std::filesystem;
namespace {
using namespace amr;

size_t verify(const fs::path& path, Linker& lk, const LevelCollisionIdentity& id,
              const CollisionGeometry& source) {
    CollisionGeometry loaded;
    std::string why;
    uint64_t stored = 0, computed = 0;
    bool enclosed = false;
    if (!loaded.load_level_cooked(path.string(), lk, id.key, id.sources, &why, 3) ||
        !loaded.instanced_corner_hash(stored, computed, enclosed, &why) ||
        !enclosed || stored != computed || !source.same_triangles(loaded, &why))
        throw std::runtime_error(path.string() + ": ALC3 geometry mismatch " + why);
    return fs::file_size(path);
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc == 5 && std::string(argv[1]) == "title") {
        std::vector<std::string> folders;
        std::istringstream list(argv[3]);
        for (std::string one; std::getline(list, one, ':');) folders.push_back(one);
        MeTitle::cook_collision(argv[2], folders, argv[4]);
        return 0;
    }
    if (argc != 3) {
        std::fprintf(stderr, "usage: me_cook_collision <data root> <new output dir>\n"
                             "       me_cook_collision title <data root> <folder:folder> <output dir>\n");
        return 2;
    }
    const fs::path dst(argv[2]);
    if (!fs::create_directory(dst)) throw std::runtime_error("expected new external destination");
    MeRuntime runtime;
    if (!runtime.boot(argv[1], "INT", [](const auto& s) { std::puts(s.c_str()); },
                      MeRuntime::Use::OfflineCook)) return 1;
    auto& lk = runtime.linker;
    World placements(lk, *runtime.vm);
    instance_me_meshes(placements);
    LevelCollisionSourceHashes hashes;
    size_t maps = 0, bytes = 0, bsp = 0, blockers = 0, moves = 0, instances = 0;
    for (const auto& pkg : lk.packages()) {
        const auto& level = pkg->name();
        if (level.compare(0, 9, "Tutorial_")) continue;
        LevelCollisionIdentity id;
        std::string why;
        if (!level_collision_identity(lk, level, "", &id, &why, &hashes, 3))
            throw std::runtime_error(level + ": " + why);
        const auto file = dst / (level + ".alc");
        CollisionGeometry world;
        if (!world.cook_level_instanced(file.string(), lk, level, id.key, id.sources, &why))
            throw std::runtime_error(level + ": " + why);
        const auto& s = world.stats();
        std::printf("%s BSP=%zu blockers=%zu/%zu meshes=%zu kdop=%zu hulls=%zu boxes=%zu "
                    "spheres=%zu bad=%zu missing=%zu\n", level.c_str(), s.bsp_triangles,
                    s.brush_models, s.brush_triangles, s.mesh_instances, s.mesh_triangles,
                    s.convex_hulls, s.boxes, s.spheres, s.bad_exports, s.missing_meshes);
        if (s.bad_exports || s.missing_meshes) throw std::runtime_error(level + ": incomplete collision");
        bytes += verify(file, lk, id, world);
        ++maps;
        bsp += s.bsp_triangles;
        blockers += s.brush_models;
        instances += s.mesh_instances;
        CollisionGeometry triggers;
        if (!triggers.build_me_volumes(lk, level, &why)) throw std::runtime_error(why);
        if (!triggers.triangle_count()) continue;
        // Identical source packages, different use. A trigger-only cache
        // must never satisfy a request for the blocking collision image.
        me_volume_key(id.key);
        const auto volume_file = dst / (level + ".volumes.alc");
        if (!triggers.save_level_instanced(volume_file.string(), lk, id.key, id.sources, &why))
            throw std::runtime_error(level + ": " + why);
        bytes += verify(volume_file, lk, id, triggers);
        moves += triggers.stats().brush_models;
        std::printf("%s triggers=%zu triangles=%zu\n", level.c_str(), triggers.stats().brush_models,
                    triggers.triangle_count());
    }
    std::printf("SP00 ALC3 maps=%zu BSP=%zu blockers=%zu meshes=%zu triggers=%zu bytes=%zu\n",
                maps, bsp, blockers, instances, moves, bytes);
    return maps == 7 && bsp == 113 && blockers == 73 && instances == 2411 && moves == 62 ? 0 : 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_cook_collision: %s\n", e.what());
    return 1;
}
