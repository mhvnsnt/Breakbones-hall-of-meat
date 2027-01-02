#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "core/nav/movement_port.h"
#include "core/package.h"

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::nav;

namespace {
constexpr char kFight[] = "Chapter1_W1_VoT_05_NPC";
constexpr char kPersistent[] = "Chapter1_W1_P";

std::unique_ptr<Package> load(const fs::path& path) {
    std::string error;
    auto package = Package::load_file(path.string(), Package::Mode::kStream, &error);
    if (!package) std::fprintf(stderr, "%s: %s\n", path.string().c_str(), error.c_str());
    return package;
}

bool decode(const Package& package, Level& level) {
    std::string error;
    if (decode_level(package, level, error)) return true;
    std::fprintf(stderr, "%s\n", error.c_str());
    return false;
}

int census(const fs::path& directory) {
    std::vector<fs::path> paths;
    for (const auto& entry : fs::directory_iterator(directory))
        if (entry.path().filename().string().find("Chapter1_W1") == 0 &&
            entry.path().extension() == ".upk") paths.push_back(entry.path());
    std::sort(paths.begin(), paths.end());
    if (paths.empty()) return 1;
    size_t bytes = 0, walk_edges = 0, clear_edges = 0, can_go_edges = 0;
    for (const auto& path : paths) {
        const auto package = load(path);
        Level level;
        if (!package || !decode(*package, level)) return 1;
        bytes += level.resident_bytes();
        std::printf("%s bytes=%zu graphs=%zu meshes=%zu layers=%zu udg=%zu databases=%zu\n",
                    package->name().c_str(), level.resident_bytes(), level.graphs.size(),
                    level.meshes.size(), level.layers.size(), level.empty_udgs.size(), level.databases.size());
        for (const Graph& g : level.graphs) {
            if (g.mesh >= level.meshes.size()) continue;
            const Mesh& mesh = level.meshes[g.mesh];
            for (size_t i = 0; i < g.nodes.size(); ++i)
                for (uint32_t e = g.offsets[i]; e < g.offsets[i + 1]; ++e) {
                    const Vec3 a = g.nodes[i], b = g.nodes[g.targets[e]];
                    ++walk_edges;
                    clear_edges += !crosses_obstacle(mesh, a, b);
                    can_go_edges += can_go(mesh, to_unreal(a), to_unreal(b));
                }
        }
    }
    std::printf("W1 total packages=%zu bytes=%zu obstacle-clear=%zu/%zu can-go=%zu/%zu\n",
                paths.size(), bytes, clear_edges, walk_edges, can_go_edges, walk_edges);
    return 0;
}

int routes(const fs::path& directory) {
    const auto package = load(directory / (std::string(kFight) + ".upk"));
    const auto persistent = load(directory / (std::string(kPersistent) + ".upk"));
    auto level = std::make_shared<Level>();
    Vec3 checkpoint{};
    if (!package || !persistent || !decode(*package, *level) || level->layers.size() != 1 ||
        !export_location(*persistent, 373, checkpoint)) {
        std::fprintf(stderr, "Could not read the first-fight navigation layer or checkpoint target\n");
        return 1;
    }
    const auto layer = level->layers.front();
    std::printf("checkpoint PathNode_13 #373 (%.3f, %.3f, %.3f), graph #%u, mesh #%u\n",
                checkpoint.x, checkpoint.y, checkpoint.z, level->graphs[layer.graph].export_id,
                level->meshes[layer.mesh].export_id);
    bool ok = true;
    for (uint32_t id : {1518u, 1514u, 1516u}) {
        Vec3 start{};
        if (!export_location(*package, id, start)) {
            std::fprintf(stderr, "Could not read spawn #%u\n", id);
            return 1;
        }
        MovementPort move;
        move.request_destination(level, layer.graph, start, checkpoint, {});
        while (move.status() == MoveStatus::planning) move.tick(start, 1.f / 30.f, false, 2);
        const auto& route = move.route();
        const auto& path = move.search().path();
        double length = 0;
        for (size_t i = 1; i < route.size(); ++i) length += distance(route[i - 1], route[i]);
        std::printf("%s #%u (%.3f, %.3f, %.3f)", names().str(package->exports()[id - 1].name).c_str(),
                    id, start.x, start.y, start.z);
        if (move.status() != MoveStatus::moving) {
            std::printf(": route failure (status=%d, expansions=%u)\n",
                        int(move.status()), move.search().expansions());
            ok = false;
            continue;
        }
        std::printf(": %.3f uu, %u expansions, graph nodes", length, move.search().expansions());
        for (uint32_t node : path) std::printf(" %u", node);
        std::puts("");
        for (Vec3 point : route)
            std::printf("  (%.3f, %.3f, %.3f)\n", point.x, point.y, point.z);
    }
    return ok ? 0 : 1;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 3 || (std::string(argv[2]) != "w1" && std::string(argv[2]) != "routes")) {
        std::fprintf(stderr, "usage: amr_nav <unpacked-package-dir> w1|routes\n");
        return 2;
    }
    try {
        return std::string(argv[2]) == "w1" ? census(argv[1]) : routes(argv[1]);
    } catch (const fs::filesystem_error& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
