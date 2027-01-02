// Split a shared-texture campaign cook into independently resident sublevels.
#include "chapter_argument.h"
#include "me_scene_writer.h"
#include "scene_chunk_cook.h"
#include "scene_lod_cook.h"
#include "vita/draw_reach.h"
#include "vita/mirror_file.h"

#include <fstream>
#include <iostream>
#include <sstream>

namespace {
using namespace amr;
using namespace amr::vita;
using namespace amr::vita::chunk;
using Chunks = std::map<std::string, Chunk>;

Sha256Digest digest(const fs::path& path) {
    Sha256Digest hash;
    uint64_t size;
    require(sha256_file(path.string(), &size, &hash), "cannot read " + path.string());
    return hash;
}

void bounds(SceneData& scene) {
    for (const auto& d : scene.draws) {
        auto b = scene_draw_bounds(scene, d);
        for (int k = 0; k < 3; ++k) {
            scene.bounds_min[k] = d.first_vertex ? std::min(b.lo[k], scene.bounds_min[k]) : b.lo[k];
            scene.bounds_max[k] = d.first_vertex ? std::max(b.hi[k], scene.bounds_max[k]) : b.hi[k];
        }
    }
}

void extract(const fs::path& root, const fs::path& out, const std::string& zone,
             const Levels& restore, const Levels& levels, Chunks& chunks, DrawReaches& reaches) {
    auto dir = root / zone;
    require(campaign::holds_levels((dir / "zone.levels").string(), restore), zone + " restore set mismatch");
    // The scene of a zone also holds the levels that Kismet brings later. In the pack each stands on its own.
    dir /= "scene";
    SceneData src;
    std::string error, line;
    if (!load_scene_file((dir / (levels.front() + ".vsc")).string(), &src, &error))
        throw std::runtime_error(error);
    std::vector<MirrorFrame> frames;
    std::map<std::string,std::vector<MirrorFrame>> by_level;
    if (fs::exists(dir / "mirrors.tsv")) {
        std::ifstream file(dir / "mirror.frames", std::ios::binary);
        frames.resize(src.vertices.size());
        require(file.read(reinterpret_cast<char*>(frames.data()), frames.size()*sizeof(MirrorFrame)) && file.peek() == EOF,
                zone + " bad reflection frames");
    }
    std::ifstream csv(dir / "source-map.csv");
    require(std::getline(csv, line) && line == "first_index,index_count,level", "bad source map");
    std::map<std::string, Extract> parts;
    for (const auto& level : levels) parts.try_emplace(level);
    std::map<std::string, DrawReaches::Level> reach;
    std::vector<std::pair<std::string, uint32_t>> places;  // each draw of the zone, in its level
    for (const auto& d : src.draws) {
        require(bool(std::getline(csv, line)), zone + " missing draw owner");
        std::istringstream row(line);
        std::string level;
        char a, b;
        unsigned first, count;
        require((row >> first >> a >> count >> b) && a == ',' && b == ',' &&
                first == d.first_index && count == d.index_count &&
                std::getline(row, level) && parts.count(level), zone + " invalid owner " + line);
        parts.at(level).append(src, on_its_own(d));
        if (!frames.empty()) {
            auto& dst = by_level[level];
            const auto first_frame = frames.begin() + d.first_vertex;
            dst.insert(dst.end(),first_frame,first_frame+d.vertex_count);
        }
        places.emplace_back(level, reach[level].draws++);
    }
    require(!std::getline(csv, line) && csv.eof(), zone + " bad source map length");

    std::ifstream rows(dir / "reach.tsv");
    require(std::getline(rows, line) && line == "draw\tx\ty\tz\tdistance", zone + " has no draw distances: cook it again");
    while (std::getline(rows, line)) {
        std::istringstream row(line);
        DrawReach r;
        require(bool(row >> r.draw >> r.centre[0] >> r.centre[1] >> r.centre[2] >> r.distance) &&
                r.draw < places.size(), zone + " bad draw distance " + line);
        const auto& [level, draw] = places[r.draw];
        r.draw = draw;
        reach.at(level).rows.push_back(r);
    }
    for (auto& [level, mine] : reach) {
        const auto [old, fresh] = reaches.levels.emplace(level, mine);
        require(fresh || (old->second.draws == mine.draws && old->second.rows.size() == mine.rows.size() &&
                (mine.rows.empty() || !std::memcmp(old->second.rows.data(), mine.rows.data(),
                                                   mine.rows.size() * sizeof(DrawReach)))),
                zone + " changed the draw distances of " + level);
    }

    std::map<int, TextureData> images;
    for (auto& pair : parts) {
        const auto& level = pair.first;
        auto& chunk = pair.second.chunk;
        auto& scene = chunk.scene;
        const auto file = out / (level + ".vsc");
        if (auto it = by_level.find(level); it != by_level.end()) {
            const auto& group = it->second;
            std::ofstream out_frames(out / (level + ".frames"), std::ios::binary);
            require(group.size() == scene.vertices.size() &&
                    bool(out_frames.write(reinterpret_cast<const char*>(group.data()),group.size()*sizeof(MirrorFrame))),
                    "cannot write reflection frames for " + level);
        }
        if (!scene.draws.empty()) {
            bounds(scene);
            repack(chunk, src, root / "textures", out / "textures", images);
        }
        // Every occurrence must yield the same local draw order, geometry,
        // bindings, materials and chart data, including content-addressed names.
        auto old = chunks.find(level);
        if (old != chunks.end()) {
            require(old->second.scene.draws.empty() == scene.draws.empty(), zone + " changed " + level);
            if (scene.draws.empty()) continue;
            const auto temp = out / "compare.tmp";
            me::write_scene(temp, scene);
            require(digest(file) == digest(temp), zone + " changed " + level);
            fs::remove(temp);
        } else {
            if (!scene.draws.empty()) me::write_scene(file, scene);
            chunks.emplace(level, std::move(chunk));
        }
    }
}

fs::path find_package(const fs::path& root, const campaign::ChapterSpec& spec, const std::string& level) {
    for (size_t i = 0; i < spec.provider_count(); ++i) {
        const auto file = root / spec.provider_dir(i) / "plain" / (level + ".upk");
        if (fs::exists(file)) return file;
    }
    throw std::runtime_error(level + " is in no scene, and its package is not here");
}

void finish(const fs::path& root, const fs::path& out, const std::string& level, Chunk& c,
            std::map<std::string, size_t>& sizes) {
    auto& scene = c.scene;
    if (scene.draws.empty()) return;
    const auto file = (out / (level + ".vsc")).string();
    SceneData checked;
    std::string why;
    if (!load_scene_file(file, &checked, &why)) throw std::runtime_error(why);
    SceneLods lods, reread;
    lods.levels.push_back(level);
    cook_scene_lods(scene, std::vector<uint32_t>(scene.indices.size() / 3), 2048.f, lods, c.seams);
    if (!write_scene_lods(file + ".vsl", file, lods, &why, &scene.draws) ||
        !load_scene_lods(file + ".vsl", file, checked, &reread, &why))
        throw std::runtime_error(why);
    if (lods.indices != reread.indices) throw std::runtime_error("sidecar changed LOD triangles");
    c.lod_bytes = reread.file_bytes;
    for (const auto& name : scene.textures) {
        if (sizes.count(name)) continue;
        require(name.size() == 69 && name.substr(64) == ".vtex" &&
                name.find_first_not_of("0123456789abcdef") == 64, "expected shared texture");
        auto path = out / "textures" / name;
        if (!c.lights.count(name)) fs::copy_file(root / "textures" / name, path);
        require(sha256_hex(digest(path)) + ".vtex" == name, "bad texture " + name);
        VitaTextureChain chain;
        if (!scan_vita_texture_chain(path.string(), &chain, &why)) throw std::runtime_error(why);
        sizes[name] = vita_texture_scene_arena_bytes(chain, true);
    }
}

// Re-run the zone simplifier twice. Its only changed input is the extra
// vertex locks. Compare all three index streams and geometric errors, not
// group numbers or atlas slots, which are local to the new files.
void verify_lods(const fs::path& root, const fs::path& out, const std::string& zone,
                 const Levels& levels, const Chunks& chunks) {
    auto dir = root / zone / "scene";
    auto file = (dir / (levels.front() + ".vsc")).string();
    SceneData scene;
    SceneLods source;
    std::string why;
    if (!load_scene_file(file, &scene, &why) || !load_scene_lods(file + ".vsl", file, scene, &source, &why))
        throw std::runtime_error(why);
    std::vector<uint32_t> ids(scene.indices.size() / 3);
    std::vector<uint8_t> seams(scene.vertices.size());
    std::ifstream csv(dir / "source-map.csv");
    std::string line;
    std::getline(csv, line);
    std::map<std::string, std::vector<size_t>> owners;
    for (size_t i = 0; i < scene.draws.size(); ++i) {
        require(bool(std::getline(csv, line)), "missing source draw");
        auto level = line.substr(line.rfind(',') + 1);
        auto& draws = owners[level];
        const auto& chunk = chunks.at(level);
        const auto& local = chunk.scene.draws.at(draws.size());
        const auto& d = scene.draws.at(i);
        std::copy_n(chunk.seams.begin() + local.first_vertex, d.vertex_count, seams.begin() + d.first_vertex);
        draws.push_back(i);
    }
    auto same = [](const SceneLods& a, const SceneLods& b, size_t i, size_t j, uint32_t av, uint32_t bv) {
        const auto& x = a.clusters.at(i);
        const auto& y = b.clusters.at(j);
        for (int k = 0; k < 3; ++k) {
            if (x.error[k] != y.error[k] || x.count[k] != y.count[k]) return false;
            for (unsigned p = 0; p < x.count[k]; ++p)
                if (a.indices.at(x.first[k]+p) - av != b.indices.at(y.first[k]+p) - bv) return false;
        }
        return true;
    };
    SceneLods original, locked;
    cook_scene_lods(scene, ids, 2048.f, original);
    cook_scene_lods(scene, ids, 2048.f, locked, seams);
    require(original.clusters.size() == source.clusters.size() &&
            locked.clusters.size() == source.clusters.size(), zone + " changed cluster count");
    std::vector<std::vector<size_t>> clusters(scene.draws.size());
    for (size_t i = 0; i < source.clusters.size(); ++i) {
        require(same(source, original, i, i, 0, 0), zone + " source LOD not reproducible");
        clusters.at(source.clusters[i].draw).push_back(i);
    }
    for (const auto& pair : owners) {
        const auto& c = chunks.at(pair.first);
        const auto path = (out / (pair.first + ".vsc")).string();
        SceneLods part;
        if (!load_scene_lods(path + ".vsl", path, c.scene, &part, &why)) throw std::runtime_error(why);
        size_t local = 0;
        for (size_t draw = 0; draw < pair.second.size(); ++draw) {
            size_t src = pair.second[draw];
            for (size_t i : clusters[src]) {
                require(part.clusters.at(local).draw == draw &&
                        same(locked, part, i, local, scene.draws[src].first_vertex,
                             c.scene.draws[draw].first_vertex), zone + " unexplained LOD " + std::to_string(src));
                ++local;
            }
        }
        require(local == part.clusters.size(), "extra cluster");
    }
}

void print(std::ostream& out, const std::string& name, const Cost& c) {
    auto block = [](size_t bytes) { return (bytes + 262143) / 262144 * 262144; };
    const size_t aligned = block(c.indices) + block(c.textures) + block(c.lightmaps);
    out << name << '\t' << c.vertices << '\t' << c.indices << '\t' << c.textures << '\t'
        << c.lightmaps << '\t' << c.cdram() << '\t' << aligned << '\t' << c.lod << '\n';
}
} // namespace

int main(int argc, char** argv) try {
    using namespace amr::vita::chunk;
    amr::campaign::take_chapter_table(argc, argv);
    if (argc < 5) {
        std::cerr << "usage: me_stream_cook [--chapters FILE] <chapter> <stage> <new directory> <overlap>... [--verify]\n"
                     "Include one overlap per transition, e.g. 0+2 2+3, or the names of levels held together. Restores are automatic.\n";
        return 2;
    }
    const auto* spec = amr::campaign::chapter_for_id(argv[1]);
    require(spec, "unknown chapter");
    const fs::path root(argv[2]), out(argv[3]);
    require(fs::create_directories(out), "output must be a new directory");
    fs::create_directory(out / "textures");
    std::vector<Levels> sets;
    for (const auto& zone : spec->zones) sets.push_back(campaign::scene_levels(*spec, zone));
    Levels names;
    Chunks chunks;
    DrawReaches reaches;
    auto& sources = reaches.sources;
    for (size_t i = 0; i < spec->zones.size(); ++i) {
        names.push_back("E" + std::to_string(i));
        sources.push_back(digest(root / names.back() / "scene" / (sets[i].front()+".vsc")));
        extract(root, out, names.back(), spec->zones[i], sets[i], chunks, reaches);
    }
    // A level that only a live set brings has its picture in the scene of that set.
    const auto drawn_class = [&](const std::string& level) { return campaign::drawn_class(find_package(root, *spec, level)); };
    const auto drawn_level = [&](const std::string& level) { return !drawn_class(level).empty(); };
    for (const size_t i : campaign::live_sets_with_new_pictures(*spec, drawn_level)) {
        const auto& levels = spec->live_sets[i];
        const auto name = spec->provider_dir(spec->zones.size() + i);
        require(fs::exists(root / name / "scene" / (levels.front() + ".vsc")), name + " brings a level of its own: cook its scene too");
        extract(root, out, name, levels, levels, chunks, reaches);
        names.push_back(name);
        sets.push_back(levels);
    }
    const size_t scenes = names.size();
    // A level that no scene holds takes no room on the screen. Its package must say so.
    for (const auto& level : spec->sublevels) {
        if (chunks.count(level)) continue;
        if (campaign::left_out(*spec, level, drawn_class)) std::cerr << level << ": nothing loads it, left out\n";
        chunks.emplace(level, Chunk{});
    }
    const bool verify = std::string(argv[argc-1]) == "--verify";
    for (int i = 4; i < argc - int(verify); ++i) {
        std::istringstream row(argv[i]);
        std::set<std::string> levels;
        std::string label;
        for (;;) {
            std::string part;
            require(bool(std::getline(row, part, '+')) && !part.empty(), "invalid overlap");
            if (spec->sublevel(part) && *spec->sublevel(part) == part) {
                levels.insert(part);
                label += (label.empty() ? "" : "+") + part;
            } else {
                size_t read = 0;
                const auto id = std::isdigit(static_cast<unsigned char>(part[0])) ? std::stoul(part, &read) : spec->zones.size();
                require(read == part.size() && id < spec->zones.size(), "invalid overlap " + part);
                levels.insert(sets[id].begin(), sets[id].end());
                label += (label.empty() ? "" : "+") + names[id];
            }
            if (row.eof()) break;
        }
        sets.emplace_back(levels.begin(), levels.end());
        names.push_back(label);
    }
    lock_seams(chunks, sets);
    std::ofstream report(out / "bytes.tsv");
    report.exceptions(std::ios::failbit | std::ios::badbit);
    const char* header = "set\tvertices\tindices\ttextures\tlightmaps\tcdram\tcdram_aligned\tlod_file\n";
    report << header;
    std::cout << header;
    std::map<std::string, size_t> sizes;
    auto emit = [&](const std::string& name, const Cost& c) {
        print(report, name, c);
        print(std::cout, name, c);
    };
    for (auto& pair : chunks) {
        finish(root, out, pair.first, pair.second, sizes);
        emit(pair.first, cost({pair.first}, chunks, sizes));
    }
    Cost peaks;
    for (size_t i = 0; i < sets.size(); ++i) {
        const auto c = cost(sets[i], chunks, sizes);
        emit(names[i], c);
        peaks.vertices = std::max(peaks.vertices, c.vertices);
        peaks.indices = std::max(peaks.indices, c.indices);
        peaks.textures = std::max(peaks.textures, c.textures);
        peaks.lightmaps = std::max(peaks.lightmaps, c.lightmaps);
        peaks.lod = std::max(peaks.lod, c.lod);
    }
    emit("pool_max", peaks);
    report.close();
    if (verify)
        for (size_t i = 0; i < scenes; ++i) {
            verify_lods(root, out, names[i], sets[i], chunks);
            std::cerr << names[i] << " LOD verified with and without neighbour locks\n";
        }
    std::ofstream id(out / "cook.id", std::ios::binary);
    id.exceptions(std::ios::badbit | std::ios::failbit);
    id.write(reinterpret_cast<const char*>(sources.data()), sources.size()*sizeof(Sha256Digest));
    id.close();
    require(reaches.write((out / "levels.reach").string()), "cannot write the draw distances");
    return 0;
} catch (const std::exception& e) {
    std::cerr << "me_stream_cook: " << e.what() << '\n';
    return 1;
}
