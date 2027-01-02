#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>

#include "core/nav/movement_port.h"
#include "core/package.h"
#include "pkg_builder.h"
#include "test.h"

using namespace amr;
using namespace amr::nav;

namespace {
void le(std::vector<uint8_t>& data, size_t offset, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) data[offset + i] = uint8_t(value >> (i * 8));
}

void real(std::vector<uint8_t>& data, size_t offset, float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    le(data, offset, bits);
}

Reader little(const std::vector<uint8_t>& data) { return {data.data(), data.size(), false}; }

Vec3 p(float x, float z, float y = 0) { return {x, y, z}; }

Mesh rooms() {
    // Two floor contours share a portal. A stacked copy of the first room
    // has walls along the seam and its own altitude band.
    Mesh mesh;
    mesh.columns = 2;
    mesh.rows = 1;
    mesh.cells = {0, 2, 3};
    mesh.floors = {{-10, 10, 0, 3, 0, 1}, {30, 50, 3, 7, 1, 1}, {-10, 10, 7, 10, 1, 2}};
    mesh.portals = {{{p(10, 0), p(10, 10)}, 2}, {{p(10, 10), p(10, 0)}, 0}};
    mesh.obstacles = {
        {p(0, 0), p(10, 0)}, {p(10, 10), p(0, 10)}, {p(0, 10), p(0, 0)},
        {p(0, 0, 40), p(10, 0, 40)}, {p(10, 0, 40), p(10, 10, 40)},
        {p(10, 10, 40), p(0, 10, 40)}, {p(0, 10, 40), p(0, 0, 40)},
        {p(10, 0), p(20, 0)}, {p(20, 0), p(20, 10)}, {p(20, 10), p(10, 10)},
    };
    return mesh;
}

Graph chain() {
    Graph graph;
    graph.mesh = 0;
    graph.nodes = {p(2, 5), p(8, 5), p(14, 5), p(18, 5)};
    graph.offsets = {0, 1, 2, 3, 3};
    graph.targets = {1, 2, 3};
    return graph;
}
void check_resumed_path(const Graph& graph, const Mesh* mesh, uint32_t from, uint32_t to) {
    AStar single, sliced;
    single.begin(graph, from, to);
    sliced.begin(graph, from, to);
    const auto expected = single.advance(graph, mesh, UINT32_MAX);
    while (sliced.status() == SearchStatus::waiting) {
        const auto before = sliced.expansions();
        sliced.advance(graph, mesh, 2);
        CHECK(sliced.expansions() - before <= 2u);
    }
    CHECK(expected == SearchStatus::found);
    CHECK(sliced.status() == expected);
    CHECK(sliced.path() == single.path());
    CHECK_EQ(sliced.expansions(), single.expansions());
}

} // namespace

TEST(navigation_decodes_directed_graph_and_rejects_bad_sections) {
    // One eight-word edge row at 0x20 + the array pointer. Its reserved pair
    // and trailing word are zero, the ordinal is the row index.
    constexpr size_t vertices = 0x80, rows = vertices + 2 * 72 - 8;
    std::vector<uint8_t> data(rows + 32);
    le(data, 0, 0x12345678);
    constexpr char magic[] = "Kynapse FPD graph - in place";
    std::memcpy(data.data() + 4, magic, sizeof magic);
    le(data, 0x24, 1);
    le(data, 0x50, vertices - 0x28);
    le(data, 0x58, 2);
    le(data, 0x5c, 2);
    le(data, 0x60, rows - 0x20);
    le(data, 0x68, 1);
    le(data, 0x6c, 1);
    le(data, vertices + 72 + 4, 1);
    real(data, vertices + 12, 15.f);
    real(data, vertices + 16, -24.f);
    real(data, vertices + 20, -32.f);
    le(data, rows + 24, 1);

    Graph graph;
    std::string error;
    CHECK(decode_graph(little(data), graph, error));
    CHECK(graph.offsets == (std::vector<uint32_t>{0, 1, 1}));
    CHECK(graph.targets == (std::vector<uint32_t>{1}));
    if (!graph.nodes.empty()) {
        const auto ue = to_unreal(graph.nodes.front());
        CHECK_EQ(ue.x, 32.f);
        CHECK_EQ(ue.y, 15.f);
        CHECK_EQ(ue.z, -24.f);
    }
    le(data, rows + 24, 2);
    CHECK(!decode_graph(little(data), graph, error)); // Destination node ordinal.
    le(data, rows + 24, 1);
    le(data, rows + 8, 1);
    CHECK(!decode_graph(little(data), graph, error)); // Row ordinal.
    le(data, rows + 8, 0);
    le(data, rows + 28, 1);
    CHECK(!decode_graph(little(data), graph, error)); // Trailing word.
    le(data, rows + 28, 0);
    le(data, rows + 4, 1);
    CHECK(!decode_graph(little(data), graph, error)); // Reserved second word.
    le(data, rows + 4, 0);
    le(data, 0x60, UINT32_MAX);
    CHECK(!decode_graph(little(data), graph, error));
    le(data, 0x60, rows - 0x20);
    real(data, vertices + 12, std::numeric_limits<float>::infinity());
    CHECK(!decode_graph(little(data), graph, error));
    CHECK_EQ(graph.nodes.size(), size_t(2)); // Transactional failure
}

TEST(navigation_decodes_mesh_cells_floors_and_obstacle_record) {
    constexpr size_t cell = 0x58, floor = cell + 20, end = floor + 112;
    std::vector<uint8_t> data(end + 4);
    constexpr char magic[] = "KynogonRuntimeMesh";
    std::memcpy(data.data(), magic, sizeof magic);
    le(data, 0x14, 2);
    le(data, 0x38, 1);
    le(data, 0x3c, 1);
    le(data, 0x44, 0x50);
    le(data, 0x50, cell);
    le(data, 0x54, end);
    le(data, cell, 1);
    le(data, cell + 4, floor);
    real(data, cell + 8, 10);
    real(data, cell + 12, -10);
    le(data, cell + 16, end);
    le(data, floor + 64, 1);
    le(data, floor + 68, 80);
    le(data, floor + 80, 88);
    le(data, floor + 84, 112);
    real(data, floor + 100, 15);

    Mesh mesh;
    std::string error;
    CHECK(decode_mesh(little(data), mesh, error));
    CHECK(mesh.cells == (std::vector<uint32_t>{0, 1}));
    CHECK_EQ(mesh.floors.size(), size_t(1));
    CHECK_EQ(mesh.obstacles.size(), size_t(1));
    CHECK_EQ(mesh.flags, 0u);
    if (!mesh.floors.empty()) CHECK_EQ(mesh.floors.front().low, -10.f);
    if (!mesh.obstacles.empty()) CHECK_EQ(mesh.obstacles.front().b.x, 15.f);
    // Version and flag word are separate u16 fields, so a flag bit does not
    // invalidate the payload and the raw value is retained.
    le(data, 0x16, 0x0002);
    CHECK(decode_mesh(little(data), mesh, error));
    CHECK_EQ(mesh.flags, 2u);
    le(data, 0x16, 0x0000);
    le(data, 0x14, 3);
    CHECK(!decode_mesh(little(data), mesh, error));
    le(data, 0x14, 2);
    le(data, floor + 84, 113);
    CHECK(!decode_mesh(little(data), mesh, error));
    le(data, floor + 84, 112);
    le(data, floor + 64, UINT32_MAX);
    CHECK(!decode_mesh(little(data), mesh, error));
    le(data, floor + 64, 1);
    le(data, 0x54, cell - 1);
    CHECK(!decode_mesh(little(data), mesh, error));
}

TEST(navigation_decodes_empty_udg_and_fpd_database_tags) {
    amrtest::PkgBuilder build;
    const int32_t udg_class = build.import("Core", "Class", 0, "KynapseUDG");
    const int32_t database_class = build.import("Core", "Class", 0, "KynapseFpdDatabase");
    const int32_t udg = build.add_export(udg_class, 0, 0, "UDG");
    const int32_t database = build.add_export(database_class, 0, 0, "DB");
    auto& empty = build.body(udg);
    empty.i32(0);
    build.put_name(empty, "None");
    auto& db = build.body(database);
    db.i32(0);
    build.put_name(db, "Settings");
    build.put_name(db, "StructProperty");
    db.i32(40).i32(0);
    build.put_name(db, "FpdDatabase");
    build.put_name(db, "DatabaseName");
    build.put_name(db, "StrProperty");
    db.i32(8).i32(0).i32(4).u8('a').u8('b').u8('c').u8(0);
    build.put_name(db, "None");
    build.put_name(db, "None");

    std::string error;
    const auto package = Package::load("NavFixture", build.build(), &error);
    CHECK(package);
    if (!package) return;
    Level level;
    CHECK(decode_level(*package, level, error));
    CHECK(level.empty_udgs == (std::vector<uint32_t>{1}));
    CHECK_EQ(level.databases.size(), size_t(1));
    if (!level.databases.empty()) CHECK(level.databases.front().name == "abc");
    const auto udg_reader = package->export_reader(udg - 1);
    const auto db_reader = package->export_reader(database - 1);
    CHECK(!decode_udg(udg_reader, *package, error)); // Body header still present.
    Database result{};
    CHECK(!decode_database(Reader(db_reader.data() + 4, db_reader.size() - 13), *package, result, error));
}

TEST(navigation_can_go_respects_walls_portals_and_stacked_floors) {
    auto mesh = rooms();
    const auto a = to_unreal(p(2, 5)), b = to_unreal(p(18, 5));
    CHECK(can_go(mesh, a, b));
    CHECK(can_go(mesh, b, a));
    CHECK(can_go(mesh, a, a));
    CHECK(!can_go(mesh, a, to_unreal(p(18, -1))));
    CHECK(!can_go(mesh, a, to_unreal(p(0, 5))));
    CHECK(!can_go(mesh, to_unreal(p(2, 5, 40)), b));
    CHECK(!can_go(mesh, a, to_unreal(p(2, 5, 40))));
    mesh.floors[0].portal_end = 0;
    CHECK(!can_go(mesh, a, b));
}

TEST(navigation_astar_resumes_and_preserves_directed_shortest_path) {
    const auto graph = chain();
    const auto mesh = rooms();
    AStar budgeted, whole;
    budgeted.begin(graph, 0, 3);
    CHECK(budgeted.advance(graph, &mesh, 0) == SearchStatus::waiting);
    CHECK_EQ(budgeted.expansions(), 0u);
    for (uint32_t i = 1; i < 4; ++i) {
        CHECK(budgeted.advance(graph, &mesh, 1) == SearchStatus::waiting);
        CHECK_EQ(budgeted.expansions(), i);
    }
    CHECK(budgeted.advance(graph, &mesh, 1) == SearchStatus::found);
    CHECK(budgeted.path() == (std::vector<uint32_t>{0, 1, 2, 3}));
    whole.begin(graph, 0, 3);
    CHECK(whole.advance(graph, &mesh, UINT32_MAX) == SearchStatus::found);
    CHECK(whole.path() == budgeted.path());
    whole.begin(graph, 3, 0);
    CHECK(whole.advance(graph, &mesh, 1) == SearchStatus::unreachable);

    auto choice = graph;
    choice.nodes[1] = p(8, 9);
    choice.offsets = {0, 2, 3, 4, 4};
    choice.targets = {1, 2, 3, 3};
    whole.begin(choice, 0, 3);
    CHECK(whole.advance(choice, &mesh, UINT32_MAX) == SearchStatus::found);
    CHECK(whole.path() == (std::vector<uint32_t>{0, 2, 3}));
    choice.nodes[1] = choice.nodes[2];
    choice.targets = {2, 1, 3, 3};
    whole.begin(choice, 0, 3);
    CHECK(whole.advance(choice, &mesh, UINT32_MAX) == SearchStatus::found);
    CHECK(whole.path() == (std::vector<uint32_t>{0, 1, 3}));

    auto blocked = mesh;
    blocked.floors[2].low = 20;
    CHECK_EQ(nearest_reachable(graph, blocked, to_unreal(p(7, 5))), 1u);
    whole.begin(graph, 0, 3);
    CHECK(whole.advance(graph, &blocked, UINT32_MAX) == SearchStatus::unreachable);
    CHECK_EQ(shortcuts(mesh, {to_unreal(p(2, 5)), to_unreal(p(8, 5)),
                              to_unreal(p(18, 5))}).size(), size_t(2));
}

TEST(navigation_movement_port_reports_outcomes_and_handles_unload) {
    auto level = std::make_shared<Level>();
    level->graphs.push_back(chain());
    level->meshes.push_back(rooms());
    const auto start = to_unreal(p(2, 5)), goal = to_unreal(p(18, 5));
    MoveOptions options;
    options.arrival_radius = .2f;
    options.timeout_ticks = 2;
    MovementPort port;
    port.request_destination(level, 0, start, goal, options);
    CHECK(port.tick(start, .1f, false, 0).status == MoveStatus::planning);
    CHECK(port.tick(start, .1f, false, 8).status == MoveStatus::moving);
    CHECK(port.tick(goal, .1f, false, 8).status == MoveStatus::arrived);
    port.request_destination(level, 0, start, goal, options);
    CHECK(port.tick(start, .1f, true, 8).status == MoveStatus::collision_stop);
    options.timeout_ticks = 1;
    port.request_destination(level, 0, start, goal, options);
    CHECK(port.tick(start, .1f, false, 0).status == MoveStatus::planning);
    CHECK(port.tick(start, .1f, false, 0).status == MoveStatus::timeout);
    port.request_distance(level, 0, start, goal, .04f, 100, options);
    const MoveStep step = port.tick(start, .1f, false, 8);
    CHECK(step.status == MoveStatus::moving);
    CHECK_NEAR(step.velocity.y, 120.f, .001f);
    CHECK_EQ(step.velocity.z, 0.f);
    CHECK(!port.route().empty());
    if (!port.route().empty()) CHECK_NEAR(port.route().back().y, 14.f, .001f);
    port.request_destination(level, 0, start, goal, options);
    level.reset();
    CHECK(port.tick(start, .1f, false, 8).status == MoveStatus::route_failure);
    port.cancel();
    CHECK(port.status() == MoveStatus::idle);
}

TEST(navigation_real_w1_counts_and_baked_edge_audit) {
    const char* dir = std::getenv("AMR_NAV_PACKAGE_DIR");
    if (!dir) {
        amrtest::skip("set AMR_NAV_PACKAGE_DIR to the unpacked package directory");
        return;
    }
    size_t graphs = 0, vertices = 0, edges = 0, meshes = 0, floors = 0, portals = 0, obstacles = 0;
    size_t layers = 0, udgs = 0, databases = 0, walking = 0, clear = 0, traversable = 0;
    size_t cells = 0, occupied = 0, walled = 0, flagged = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        const std::string stem = entry.path().stem().string();
        if (stem.find("Chapter1_W1") != 0 || entry.path().extension() != ".upk") continue;
        std::string error;
        const auto package = Package::load_file(entry.path().string(), Package::Mode::kStream, &error);
        Level level;
        const bool ok = package && decode_level(*package, level, error);
        if (!ok) std::puts(error.c_str());
        CHECK(ok);
        if (!ok) continue;
        package->release_bytes();
        graphs += level.graphs.size();
        meshes += level.meshes.size();
        layers += level.layers.size();
        udgs += level.empty_udgs.size();
        databases += level.databases.size();
        for (const auto& mesh : level.meshes) {
            cells += mesh.cells.size() - 1;
            flagged += mesh.flags != 0;
            for (size_t c = 0; c + 1 < mesh.cells.size(); ++c)
                occupied += mesh.cells[c + 1] > mesh.cells[c];
            for (const Floor& f : mesh.floors) walled += f.obstacle_end > f.obstacle_begin;
            floors += mesh.floors.size();
            portals += mesh.portals.size();
            obstacles += mesh.obstacles.size();
        }
        for (const Graph& g : level.graphs) {
            vertices += g.nodes.size();
            edges += g.targets.size();
            const Mesh* mesh = g.mesh < level.meshes.size() ? &level.meshes[g.mesh] : nullptr;
            // Each W1 graph supplies a witnessed reachable route. Flight layers
            // exercise directed graph search without requiring a walking mesh.
            CHECK(!g.targets.empty());
            if (!g.targets.empty()) {
                uint32_t source = 0;
                while (g.offsets[source + 1] == 0) ++source;
                check_resumed_path(g, mesh, source, g.targets.front());
            }
            if (!mesh) continue;
            for (size_t i = 0; i < g.nodes.size(); ++i)
                for (uint32_t edge = g.offsets[i]; edge < g.offsets[i + 1]; ++edge) {
                    ++walking;
                    const Vec3 a = g.nodes[i], b = g.nodes[g.targets[edge]];
                    clear += !crosses_obstacle(*mesh, a, b);
                    traversable += can_go(*mesh, to_unreal(a), to_unreal(b));
                }
        }
        if (stem != "Chapter1_W1_VoT_05_NPC" || level.graphs.size() != 1) continue;
        const Graph& g = level.graphs.front();
        CHECK_EQ(g.export_id, 395u);
        CHECK_EQ(g.nodes.size(), size_t(30));
        CHECK_EQ(g.targets.size(), size_t(138));
        CHECK(g.mesh < level.meshes.size());
        if (g.mesh >= level.meshes.size()) continue;
        const Mesh& mesh = level.meshes[g.mesh];
        CHECK_EQ(mesh.export_id, 399u);
        CHECK_EQ(mesh.columns, 4u);
        CHECK_EQ(mesh.rows, 5u);
        for (uint32_t a = 0; a < g.nodes.size(); ++a)
            for (uint32_t b = 0; b < g.nodes.size(); ++b)
                check_resumed_path(g, &mesh, a, b);
    }
    CHECK(!ec);
    CHECK_EQ(graphs, size_t(16));
    CHECK_EQ(vertices, size_t(2034));
    CHECK_EQ(edges, size_t(8465));
    CHECK_EQ(meshes, size_t(12));
    CHECK_EQ(cells, size_t(927));
    CHECK_EQ(occupied, size_t(314));
    CHECK_EQ(walled, size_t(353));
    CHECK_EQ(flagged, size_t(0));
    CHECK_EQ(floors, size_t(361));
    CHECK_EQ(portals, size_t(931));
    CHECK_EQ(obstacles, size_t(3146));
    CHECK_EQ(layers, size_t(12));
    CHECK_EQ(udgs, size_t(12));
    CHECK_EQ(databases, size_t(4));
    CHECK_EQ(walking, size_t(5657));
    CHECK_EQ(clear, size_t(5655));
    CHECK_EQ(traversable, size_t(5657));
}
