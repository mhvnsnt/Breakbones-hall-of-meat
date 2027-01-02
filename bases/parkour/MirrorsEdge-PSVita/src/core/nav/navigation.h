#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/stream.h"
#include "core/vm.h"

namespace amr {
class Package;

namespace nav {

constexpr uint32_t kInvalid = UINT32_MAX;

// Public positions are Unreal world units. The baked arrays use Y, Z, -X.
inline Vec3 to_kynapse(Vec3 p) { return {p.y, p.z, -p.x}; }
inline Vec3 to_unreal(Vec3 p) { return {-p.z, p.x, p.y}; }

struct Graph {
    uint32_t export_id = 0;
    uint32_t mesh = kInvalid;
    std::vector<Vec3> nodes;                  // Kynapse axes
    std::vector<uint32_t> offsets, targets;   // Directed CSR adjacency
};

struct Segment { Vec3 a, b; };
struct Portal { Segment segment; uint32_t floor; };
struct Floor {
    float low, high;
    uint32_t obstacle_begin, obstacle_end, portal_begin, portal_end;
};
struct Mesh {
    uint32_t export_id = 0;
    uint32_t columns = 0, rows = 0;
    // Raw serialized flag word. Retail clears bit 1 in its working copy after
    // the endian conversion, so the decoder keeps the value it read.
    uint16_t flags = 0;
    std::vector<uint32_t> cells;               // CSR offsets into floors
    std::vector<Floor> floors;
    std::vector<Portal> portals;
    std::vector<Segment> obstacles;
};

struct Database {
    uint32_t export_id;
    std::string name;
};
struct Layer {
    uint32_t builder_export, graph, mesh, udg_export;
    int32_t data_tag;                          // Signed package-local UE index
};
struct Level {
    std::vector<Graph> graphs;
    std::vector<Mesh> meshes;
    std::vector<Layer> layers;
    std::vector<Database> databases;
    std::vector<uint32_t> empty_udgs;

    // Resident navigation storage. Excludes allocator headers, owner index,
    // serialized UE properties and per-query scratch. Empty levels cost zero.
    size_t resident_bytes() const;
};

bool decode_graph(Reader little_endian_data, Graph& out, std::string& error);
bool decode_mesh(Reader little_endian_data, Mesh& out, std::string& error);
// Start at the first UE tag, after the optional state frame and NetIndex.
bool decode_udg(Reader properties, const Package& package, std::string& error);
bool decode_database(Reader properties, const Package& package, Database& out, std::string& error);
// Uses the package loader's tagged export prefixes. Publishes all or nothing.
bool decode_level(const Package& package, Level& out, std::string& error);
// Reads the cooked Location tag of an actor by one-based export ID.
bool export_location(const Package& package, uint32_t id, Vec3& out);

// Obstacle-only audit of a baked edge in Kynapse axes (midpoint altitude).
bool crosses_obstacle(const Mesh& mesh, Vec3 a, Vec3 b);
// Walking point-segment through a connected strip of floors and portals.
bool can_go(const Mesh& mesh, Vec3 from, Vec3 to);
enum class Endpoint { start, goal };
uint32_t nearest_reachable(const Graph& graph, const Mesh& mesh, Vec3 position,
                           Endpoint endpoint = Endpoint::start);
double distance(Vec3 a, Vec3 b);

enum class SearchStatus { idle, waiting, found, unreachable };
class AStar {
public:
    // The same immutable graph and mesh must be passed throughout a search.
    // A null mesh runs a graph-only search without walking geometry checks.
    void begin(const Graph& graph, uint32_t from, uint32_t to);
    SearchStatus advance(const Graph& graph, const Mesh* mesh, uint32_t budget);
    SearchStatus status() const { return status_; }
    uint32_t expansions() const { return expansions_; }
    const std::vector<uint32_t>& path() const { return path_; }

private:
    struct Visit { uint64_t cost; uint32_t parent; };
    struct Candidate {
        uint64_t priority, cost;
        uint32_t node;
        bool operator<(const Candidate& other) const;
    };
    void push(uint32_t node, uint64_t cost, uint64_t estimate);

    SearchStatus status_ = SearchStatus::idle;
    uint32_t goal_ = kInvalid, expansions_ = 0;
    std::vector<Visit> visits_;
    std::vector<Candidate> frontier_;
    std::vector<uint32_t> path_;
};

// Greedily takes the farthest visible waypoint from each retained point.
// The input is a verified route including both requested endpoints.
std::vector<Vec3> shortcuts(const Mesh& mesh, const std::vector<Vec3>& route);

} // namespace nav
} // namespace amr
