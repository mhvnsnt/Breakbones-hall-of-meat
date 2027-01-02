// Host census tool: which Chapter1_W1 sublevels the game's own streaming rules
// want, along a walk of the playable space.
//
//   amr_streamwalk <dir> [--level Pkg]... [--coalesced FILE] [--eye Z]
//                          [--max-edge UU] [--json OUT]
//
// It runs the real scenario startup (link, instantiate, adopt, BeginPlay,
// streaming initialize/level_start) with every level package given as a
// startup level, so the world holds all PathNodes and the Streaming object can
// answer volume coverage. At the first frame it walks PlayerStart -> the
// nearest unvisited PathNode/NavigationPoint, samples the edge at quarter
// points and prints the streamed set each sample asks for. Nothing is loaded or
// unloaded by the walk; the sets are the streaming rules' answers, not a run.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/package.h"
#include "core/scenario.h"
#include "core/streaming.h"
#include "core/world.h"

using namespace amr;

namespace {

class HostPlatform : public ScenarioHost {
public:
    double now_ms() override {
        using clock = std::chrono::steady_clock;
        static const clock::time_point origin = clock::now();
        return std::chrono::duration<double, std::milli>(clock::now() - origin).count();
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool stream,
                                          std::string* error) override {
        return stream ? Package::load_file(path, Package::Mode::kStream, error)
                      : Package::load_file(path, error);
    }
    bool file_exists(const std::string& path) override {
        if (std::FILE* f = std::fopen(path.c_str(), "rb")) {
            std::fclose(f);
            return true;
        }
        return false;
    }
    void log(const std::string& line) override {
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fputc('\n', stdout);
    }
    void error(const std::string& text) override {
        std::fprintf(stderr, "%s\n", text.c_str());
    }
};

bool class_is(const Object* o, const char* name) {
    if (!o || !o->cls) return false;
    const std::string want = std::string("Engine.") + name;
    for (const Class* c = o->cls; c; c = c->super_class())
        if (c->path() == want) return true;
    return false;
}

bool class_contains(const Object* o, const char* text) {
    if (!o || !o->cls) return false;
    for (const Class* c = o->cls; c; c = c->super_class())
        if (c->path().find(text) != std::string::npos) return true;
    return false;
}

struct Sample {
    Vec3 p{0.f, 0.f, 0.f};
    char kind = 'e';  // p = PlayerStart, n = node, e = edge sample, c = checkpoint
    int segment = 0;
    int from = -1;
};

std::string join(const std::vector<std::string>& v) {
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) s += ",";
        s += v[i];
    }
    return s;
}

double dist(const Vec3& a, const Vec3& b) {
    const double dx = double(a.x) - b.x, dy = double(a.y) - b.y, dz = double(a.z) - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

Property* find_prop(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}

std::string prop_name(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Name || !o->props) return std::string();
    Name n;
    std::memcpy(&n, o->props + p->offset, sizeof n);
    return names().str(n);
}

Object* prop_object(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Object || !o->props) return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

std::string level_package_name(Object* level) {
    return level ? prop_name(level, "PackageName") : std::string();
}

// The names a Kismet streaming action requests (kismet.cpp reads the same
// cooked fields: LevelStreamingNameCombo.LevelName / Level, LevelName, Level).
std::vector<std::string> action_level_names(Object* op) {
    std::vector<std::string> out;
    if (!op || !op->props) return out;
    Property* p = find_prop(op, "Levels");
    if (p && p->pk == PropKind::Array) {
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        Struct* st = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
        auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
        for (int32_t i = 0; st && es > 0 && arr->data && i < arr->num; ++i) {
            uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
            std::string name;
            if (Property* np = st->find_prop(names().make("LevelName"))) {
                if (np->pk == PropKind::Name) {
                    Name n;
                    std::memcpy(&n, e + np->offset, sizeof n);
                    name = names().str(n);
                }
            }
            if (name.empty()) {
                Object* level = nullptr;
                if (Property* lp = st->find_prop(names().make("Level")))
                    if (lp->pk == PropKind::Object)
                        std::memcpy(&level, e + lp->offset, sizeof level);
                name = level_package_name(level);
            }
            if (!name.empty()) out.push_back(name);
        }
    }
    std::string single = prop_name(op, "LevelName");
    if (single.empty()) single = level_package_name(prop_object(op, "Level"));
    if (!single.empty()) out.push_back(single);
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr,
                     "usage: %s <dir> [--level Pkg]... [--coalesced FILE] [--eye Z] "
                     "[--max-edge UU] [--json FILE]\n",
                     argv[0]);
        return 2;
    }
    ScenarioOptions opt;
    opt.package_dir = argv[1];
    opt.ticks = 2;
    opt.start = "playerstart";
    float eye = 50.f;
    float max_edge = 3000.f;
    std::string json_path;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--level") && i + 1 < argc) opt.levels.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--coalesced") && i + 1 < argc) opt.coalesced = argv[++i];
        else if (!std::strcmp(argv[i], "--eye") && i + 1 < argc) eye = float(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--max-edge") && i + 1 < argc)
            max_edge = float(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--json") && i + 1 < argc) json_path = argv[++i];
        else if (!std::strcmp(argv[i], "--errors") && i + 1 < argc)
            opt.max_errors = std::stoul(argv[++i]);
        else {
            std::fprintf(stderr, "unknown option %s\n", argv[i]);
            return 2;
        }
    }
    if (opt.levels.empty()) {
        std::fprintf(stderr, "--level is required\n");
        return 2;
    }

    Streaming* streaming = nullptr;
    bool sampled = false;
    std::vector<Vec3> nodes;
    std::vector<char> node_kind;
    std::vector<Vec3> volume_points;
    std::vector<Sample> samples;
    std::vector<std::vector<Streaming::Coverage>> sample_sets;
    std::vector<std::string> base_kismet;
    std::vector<std::pair<std::string, Vec3>> checkpoints;
    std::string player_start_note;
    std::map<std::string, std::vector<int>> set_samples;
    std::map<std::string, std::vector<std::string>> set_levels;
    std::map<std::string, bool> set_visible_all;
    std::map<std::string, int> actor_count;
    int node_segments = 0;

    opt.frames.begin = [&](const ScenarioFrame& f, float*) -> bool {
        if (f.frame < 1) return true;  // let the start action's Kismet request run
        streaming = streaming_instance();
        if (!streaming || sampled) return false;
        sampled = true;
        World& world = *f.world;

        std::printf("streaming levels %zu\n", streaming->state().levels().size());
        for (const StreamingState::Level& l : streaming->state().levels()) {
            std::error_code ec;
            const auto sz = std::filesystem::file_size(opt.package_dir + "/" + l.package + ".upk", ec);
            std::printf("level %-32s package %-32s initial %d loaded %d bytes %llu %s\n",
                        l.name.c_str(), l.package.c_str(), int(l.initial), int(l.loaded),
                        ec ? 0ull : static_cast<unsigned long long>(sz),
                        ec ? "(absent)" : "");
        }

        // Kismet-requested levels: the start action's SetShouldBeLoaded calls
        // are in the state by frame 1 and are the map-wide base of every set.
        for (const StreamingState::Level& l : streaming->state().levels()) {
            if (l.kismet_load) base_kismet.push_back(l.name);
        }
        std::printf("kismet base %zu levels: %s\n", base_kismet.size(),
                    join(base_kismet).c_str());

        Vec3 start{0.f, 0.f, 0.f};
        bool have_start = false;
        for (Object* a : world.actors()) {
            if (!a || !a->cls) continue;
            ++actor_count[a->package ? a->package->name() : std::string()];
            if (class_is(a, "PlayerStart")) {
                Vec3 p = world.get_vec(a, "Location");
                if (!have_start) start = p;
                have_start = true;
                player_start_note = a->path();
            }
            if (class_contains(a, "Checkpoint")) {
                checkpoints.emplace_back(a->path(), world.get_vec(a, "Location"));
            }
            if (class_is(a, "LevelStreamingVolume")) {
                volume_points.push_back(world.get_vec(a, "Location"));
            }
            const bool nav = class_is(a, "PathNode") || class_is(a, "NavigationPoint") ||
                             class_is(a, "PlayerStart");
            if (nav) {
                Vec3 p = world.get_vec(a, "Location");
                nodes.push_back(p);
                node_kind.push_back(class_is(a, "PlayerStart") ? 'p' : 'n');
            }
        }
        std::printf("playerstart %s at %.2f %.2f %.2f\n", player_start_note.c_str(),
                    double(start.x), double(start.y), double(start.z));
        std::printf("navigation points %zu, checkpoint actors %zu\n", nodes.size(),
                    checkpoints.size());
        // Kismet streaming actions: the levels named by script, which the
        // volume walk cannot request until the script runs on the spot.
        std::set<std::string> kismet_named;
        int kismet_actions = 0;
        for (Object* o : f.linker->objects()) {
            if (!o || !o->cls) continue;
            const std::string c = o->cls->path();
            if (c != "Engine.SeqAct_MultiLevelStreaming" && c != "Engine.SeqAct_LevelStreaming")
                continue;
            ++kismet_actions;
            for (const std::string& n : action_level_names(o)) kismet_named.insert(n);
        }
        std::printf("kismet streaming actions %d, naming %zu levels: %s\n", kismet_actions,
                    kismet_named.size(), join(std::vector<std::string>(kismet_named.begin(),
                                                                       kismet_named.end())).c_str());
        for (const auto& cp : checkpoints)
            std::printf("checkpoint %s at %.1f %.1f %.1f\n", cp.first.c_str(), double(cp.second.x),
                        double(cp.second.y), double(cp.second.z));

        // Nearest-neighbour walk: PlayerStart first (eye height), then the
        // closest unvisited point; when the nearest is farther than max_edge,
        // start a new segment at the unvisited point closest to anything
        // already visited, so detached areas are still covered.
        std::vector<char> visited(nodes.size(), 0);
        int segment = -1;
        Vec3 cursor = start;
        int cursor_node = -1;
        bool first = true;
        for (size_t done = 0; done < nodes.size();) {
            size_t best = size_t(-1);
            double best_d = 1e30;
            for (size_t i = 0; i < nodes.size(); ++i) {
                if (visited[i]) continue;
                const double d = dist(cursor, nodes[i]);
                if (d < best_d) {
                    best_d = d;
                    best = i;
                }
            }
            if (best == size_t(-1)) break;
            if (first) {
                ++segment;
                samples.push_back(Sample{start, 'p', segment, -1});
                cursor = start;
            }
            if (best_d > double(max_edge)) {
                ++segment;
                samples.push_back(Sample{nodes[best], 'n', segment, int(best)});
            } else {
                // Quarter-point samples along the walked edge.
                for (int k = 1; k <= 3; ++k) {
                    const float t = 0.25f * float(k);
                    Vec3 q{cursor.x + (nodes[best].x - cursor.x) * t,
                           cursor.y + (nodes[best].y - cursor.y) * t,
                           cursor.z + (nodes[best].z - cursor.z) * t};
                    samples.push_back(Sample{q, 'e', segment, int(best)});
                }
                samples.push_back(Sample{nodes[best], 'n', segment, int(best)});
            }
            visited[best] = 1;
            cursor = nodes[best];
            cursor_node = int(best);
            (void)cursor_node;
            first = false;
            ++done;
        }
        node_segments = segment + 1;

        // Volume centres: areas without a navigation point (cinematic rooms,
        // gates) are still part of the space the volume rules cover. They are
        // marked 'v' so the report can separate them from the walked path.
        for (const Vec3& v : volume_points)
            samples.push_back(Sample{v, 'v', node_segments, -1});
        std::printf("volume centres %zu\n", volume_points.size());

        // Coverage at eye height; the walker's camera, not its feet.
        for (const Sample& s : samples) {
            Vec3 p{s.p.x, s.p.y, s.p.z + eye};
            std::vector<Streaming::Coverage> cov = streaming->coverage_at(p);
            std::vector<std::string> names;
            bool all_visible = true;
            std::string key;
            std::set<std::string> with_base(base_kismet.begin(), base_kismet.end());
            for (const Streaming::Coverage& c : cov) {
                names.push_back(c.name);
                with_base.insert(c.name);
                if (!c.visible) all_visible = false;
            }
            std::vector<std::string> full(with_base.begin(), with_base.end());
            std::sort(full.begin(), full.end());
            key = join(full);
            set_samples[key].push_back(int(sample_sets.size()));
            set_levels[key] = full;
            set_visible_all[key] = all_visible;
            sample_sets.push_back(std::move(cov));
            std::printf("sample %4zu %c seg %2d %.1f %.1f %.1f volume %zu set %s\n",
                        sample_sets.size() - 1, s.kind, s.segment, double(p.x), double(p.y),
                        double(p.z), cov.size(), key.empty() ? "-" : key.c_str());
        }

        // Rank the distinct sets by package bytes.
        std::printf("\ndistinct sets %zu over %zu samples\n", set_levels.size(),
                    sample_sets.size());
        struct SetRow {
            std::string key;
            size_t levels = 0;
            unsigned long long bytes = 0;
            unsigned long long actors = 0;
            size_t samples = 0;
            bool all_visible = true;
        };
        std::vector<SetRow> rows;
        for (const auto& kv : set_levels) {
            SetRow r;
            r.key = kv.first;
            r.levels = kv.second.size();
            r.all_visible = set_visible_all[kv.first];
            r.samples = set_samples[kv.first].size();
            for (const std::string& name : kv.second) {
                const std::string path = opt.package_dir + "/" + name + ".upk";
                std::error_code ec;
                const auto sz = std::filesystem::file_size(path, ec);
                if (!ec) r.bytes += sz;
                r.actors += actor_count[name];
            }
            rows.push_back(r);
        }
        std::sort(rows.begin(), rows.end(),
                  [](const SetRow& a, const SetRow& b) { return a.bytes > b.bytes; });
        for (const SetRow& r : rows) {
            std::printf("set bytes %10llu levels %2zu samples %3zu visible_all %d %s\n",
                        r.bytes, r.levels, r.samples, int(r.all_visible), r.key.c_str());
        }

        if (!json_path.empty()) {
            std::FILE* fj = std::fopen(json_path.c_str(), "wb");
            if (fj) {
                std::fprintf(fj, "{\"eye\":%.2f,\"nodes\":%zu,\"segments\":%d,\"sets\":[",
                             double(eye), nodes.size(), node_segments);
                for (size_t i = 0; i < rows.size(); ++i) {
                    std::fprintf(fj, "%s{\"bytes\":%llu,\"levels\":%zu,\"samples\":%zu,"
                                     "\"all_visible\":%d,\"members\":[",
                                 i ? "," : "", rows[i].bytes, rows[i].levels, rows[i].samples,
                                 int(rows[i].all_visible));
                    const std::vector<std::string>& m = set_levels[rows[i].key];
                    for (size_t k = 0; k < m.size(); ++k)
                        std::fprintf(fj, "%s\"%s\"", k ? "," : "", m[k].c_str());
                    std::fprintf(fj, "]}");
                }
                std::fprintf(fj, "]}\n");
                std::fclose(fj);
            }
        }
        return false;
    };

    HostPlatform platform;
    ScenarioStats stats;
    const int rc = run_scenario(platform, opt, &stats);
    if (rc != 0 && !sampled) {
        std::fprintf(stderr, "scenario failed: %s\n", stats.error.c_str());
        return 1;
    }
    return 0;
}
