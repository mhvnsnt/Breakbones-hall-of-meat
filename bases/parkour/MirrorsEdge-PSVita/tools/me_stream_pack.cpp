// Lay out the restore sets and the allowed prefetch pairs once, on the host.
// A span never moves at runtime, even after an interrupted load or a restore.
#include "chapter_argument.h"
#include "me_animation_pack.h"
#include "core/level_collision.h"
#include "core/native_retention.h"
#include "packed_image.h"
#include "me_lightmaps.h"
#include "scene_weld.h"
#include "level_budget.h"
#include "diffuse_budget.h"
#include "vita/level_pack.h"
#include "vita/scene_batch.h"
#include "vita/scene_lod.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <set>
#include <sstream>

namespace {
namespace fs = std::filesystem;
using namespace amr;
using namespace amr::vita;
using namespace amr::vita::levels;

// Use the runtime's merged index. An obsolete index leaves the geometry
// usable but makes every new arrival hash its entire package on the owner.
void check_collision_sources(const campaign::ChapterSpec& spec, const std::string& stage) {
    std::vector<std::string> dirs(spec.zones.size());
    for (size_t i = 0; i < dirs.size(); ++i) {
        const auto dir = stage + "/E" + std::to_string(i);
        if (i && !fs::exists(dir + "/zone.levels") && !fs::exists(dir + "/scene/" + spec.persistent + ".vsc"))
            continue;
        dirs[i] = dir;
    }
    LevelCollisionSourceHashes hashes;
    const auto warning = hashes.open_me_zones(dirs, read_pack_stamp(dirs.at(0) + "/plain/me-boot.id"));
    if (!warning.empty()) throw std::runtime_error(warning);
    for (size_t i = 0; i < dirs.size(); ++i) {
        if (dirs[i].empty()) continue;
        for (const auto& level : spec.zones[i]) {
            const auto file = dirs[i] + "/plain/" + level + ".upk";
            LevelCollisionIdentity::Cost cost;
            uint64_t size = 0;
            Sha256Digest digest;
            if (!hashes.hash(file, &size, &digest, cost, false) || !cost.sample_hits)
                throw std::runtime_error("alc3.sources misses " + file + " (slow reads)");
            const auto base = dirs[i] + "/collision/" + level;
            if (!fs::is_regular_file(base + ".alc") ||
                (std::find(spec.volume_levels.begin(), spec.volume_levels.end(), level) != spec.volume_levels.end() &&
                 !fs::is_regular_file(base + ".volumes.alc")))
                throw std::runtime_error("missing collision for " + base);
        }
    }
}

struct Placement {
    uint64_t sets;
    Span* span;
};

uint32_t place(std::vector<Placement>& spans, unsigned pool) {
    std::stable_sort(spans.begin(), spans.end(), [&](const Placement& a, const Placement& b) {
        if (pool != Light && a.sets != b.sets) return a.sets > b.sets;
        return a.span->bytes > b.span->bytes;
    });
    std::multimap<uint32_t, Placement> used;
    uint32_t peak = 0;
    for (auto item : spans) {
        auto& s = *item.span;
        const auto align = pool == Light ? s.bytes : 64u;
        if (!item.sets || !s.bytes || (align & (align-1)) || (pool == Light && align > page_size))
            throw std::runtime_error("invalid pool request");
        auto move = [&](uint32_t start) {
            s.start = pool == Vertex ? (start + 191)/192*192 : (start + align-1) & ~(align-1);
            if (pool == Lod && s.start < lod_split && s.end() > lod_split) s.start = lod_split;
        };
        move(0);
        for (auto& pair : used) {
            if (pair.first >= s.end()) break;
            if (pair.second.sets & item.sets) move(std::max(s.start, pair.second.span->end()));
        }
        used.emplace(s.start, item);
        peak = std::max(peak, s.end());
    }
    return peak;
}

// Replay measured residency and marginal image errors through the real pack layout.
// A plan contains only promotions. Unseen materials retain their original cap.
void diffuse_plan(const char* layout, const char* measurements, bool fog) {
    using amr::diffuse::Step;
    Header h{};
    LevelBudget profile;
    profile.video_limit = 80*MiB;
    std::map<std::string,amr::diffuse::Image> images;
    std::ifstream spans(layout), scores(measurements);
    if (!spans || !scores) throw std::runtime_error("missing diffuse measurements");
    std::string line;
    unsigned pool = 0;
    while (std::getline(spans,line)) {
        std::istringstream row(line);
        char kind;
        if (!(row >> kind)) throw std::runtime_error("empty span");
        if (kind == 'P' && pool < PoolCount) row >> h.capacity[pool++];
        else if (kind == 'B') {
            unsigned bank, bytes;
            if (row >> bank >> bytes) profile.free.at(bank).push_back(bytes);
        } else if (kind == 'I') {
            std::string key;
            amr::diffuse::Image image{};
            unsigned light;
            if ((row >> key >> image.sets >> image.bytes >> light) && !light)
                images.emplace(key,image);
        } else if (kind != 'L') throw std::runtime_error("unknown span");
        if (!row) throw std::runtime_error("invalid span");
    }
    if (pool != PoolCount || images.empty()) throw std::runtime_error("incomplete layout");
    charge_video(profile, release_video - haze_video);
    if (fog) charge_video(profile, fog_video);
    std::map<std::string,std::map<std::string,Step>> groups;
    std::map<std::string,std::set<std::string>> names;
    while (std::getline(scores,line)) {
        std::istringstream row(line);
        std::string name, key[3];
        double area, e128, e256;
        unsigned w[3], height[3], bytes[3];
        std::getline(row,name,'\t');
        row >> key[0] >> key[1] >> key[2] >> area;
        for (int i=0;i<3;++i) row >> w[i] >> height[i] >> bytes[i];
        if (!(row >> e128 >> e256) || area < 0 || !std::isfinite(area+e128+e256))
            throw std::runtime_error("invalid diffuse score");
        if (!images.count(key[0]) || std::max(w[1],height[1]) != 256) continue;
        for (int i=0;i<2;++i) {
            const int target = 256 << i;
            if ((!i && std::max(w[0],height[0]) > 128) ||
                (i && (key[2]=="-" || std::max(w[2],height[2]) != 512))) continue;
            const double gain = i ? e256 : e128-e256;
            if (gain <= 0 || !area || bytes[i+1] <= bytes[i]) continue;
            auto& step = groups[key[i]][key[i+1]];
            if (step.from.empty()) step = {key[i],key[i+1],target,bytes[i],bytes[i+1],0,0};
            step.avoided += gain*area;
            step.pixels += area;
            names[key[i]].insert(name);
        }
    }
    std::vector<Step> steps;
    for (auto& pair : groups) if (pair.second.size()==1) {
        auto step = pair.second.begin()->second;
        step.avoided /= step.pixels;
        steps.push_back(step);
    }
    auto fits = [&](const auto& trial, bool report = false) {
        std::vector<Span> storage;
        storage.reserve(trial.size());
        std::vector<Placement> requests;
        for (auto& entry : trial) {
            storage.push_back({0,entry.second.bytes,0});
            requests.push_back({entry.second.sets,&storage.back()});
        }
        h.capacity[Texture] = place(requests,Texture);
        BudgetAllocator memory(profile);
        Pools pools(memory);
        if (!admit(h,profile,memory,pools) || memory.available(Memory::Video) < diffuse_reserve)
            return false;
        if (report) std::cerr << "texture=" << h.capacity[Texture]
            << " free_after_objectives=" << memory.available(Memory::Video)-objectives_video
            << " phycont=" << memory.available(Memory::Contiguous)
            << " user=" << memory.available(Memory::User) << '\n';
        return true;
    };
    if (!fits(images,true)) throw std::runtime_error("128 baseline fails diffuse reserve");
    auto plan = amr::diffuse::select(steps,images,fits);
    for (auto& s : plan) {
        auto mask = images.at(s.from).sets;
        images.erase(s.from);
        images[s.to].sets |= mask;
        images[s.to].bytes = s.after;
        for (auto& name : names.at(s.from)) std::cout << s.target << '\t' << name << '\n';
        std::cerr << s.from << '\t' << s.to << '\t' << s.score() << '\n';
    }
    if (!fits(images,true)) throw std::runtime_error("inconsistent promotion plan");
}

struct Bytes : std::vector<uint8_t> {
    void append(const void* src, size_t n) {
        auto p = static_cast<const uint8_t*>(src);
        if (n) insert(end(), p, p+n);
    }
    template<class T> void scalar(const T& value) { append(&value, sizeof value); }
    void text(const std::string& value) {
        scalar(uint32_t(value.size()));
        append(value.data(), value.size());
    }
};

Bytes metadata(const SceneData& scene, const std::vector<SceneDraw>& draws) {
    Bytes b;
    b.scalar(uint32_t(scene.draws.size()));
    b.scalar(uint32_t(scene.materials.size()));
    b.scalar(uint32_t(scene.bindings.size()));
    b.scalar(uint32_t(scene.lightmaps.size()));
    for (size_t i = 0; i < draws.size(); ++i) {
        const auto& d = scene.draws[i];
        b.scalar(draws[i]);
        double x = 0, y = 0, z = 0;
        for (unsigned j = 0; j < d.vertex_count; ++j) {
            const auto& v = scene.vertices[d.first_vertex + j];
            x += v.x;
            y += v.y;
            z += v.z;
        }
        const float center[] = {float(x/d.vertex_count), float(y/d.vertex_count), float(z/d.vertex_count)};
        b.scalar(center);
        b.scalar(d.first_vertex);
    }
    for (const auto& m : scene.materials) {
        b.scalar(m.texture_index);
        b.scalar(m.flags);
        b.scalar(m.loi_color);
        b.text(amr::vita::surface_name(m.name,m.surface));
        b.text(m.runner_actor);
    }
    for (const auto& binding : scene.bindings) {
        b.text(binding.actor);
        b.text(binding.component);
        b.text(binding.level);
        b.scalar(binding.baked_actor);
    }
    for (const auto& lm : scene.lightmaps) b.scalar(lm.texture_index);
    return b;
}

uint32_t number(const std::string& value) {
    size_t read = 0;
    const auto n = std::stoull(value, &read);
    if (read != value.size() || n > UINT32_MAX) throw std::runtime_error("invalid byte count");
    return uint32_t(n);
}

void check_banks(const Directory& d, LevelBudget profile) {
    BudgetAllocator memory(profile);
    Pools pools(memory);
    const bool ok = admit(d.header, profile, memory, pools, nullptr, &d);
    for (unsigned i = 0; i < 3; ++i) {
        const char* bank[] = {"cdram", "phycont", "user"};
        std::cout << bank[i] << " reserved=" << memory.peak[i] << " largest_free=" << memory.largest(i) << '\n';
    }
    if (!ok) throw std::runtime_error(profile.zone_blocks ? "legacy scene blocks still active" :
                                      "level pools and objectives reserve do not fit the free banks");
    if (d.has_srgb() && memory.available(Memory::Video) < diffuse_reserve)
        throw std::runtime_error("diffuse plan leaves less than 2 MiB after objectives");
    const auto& user = profile.free[unsigned(Memory::User)];
    const auto free = memory.available(Memory::User);
    std::cout << "user including_stacks=" << std::accumulate(user.begin(), user.end(), size_t(0)) - free
              << " free_after_stacks=" << free << '\n';
    std::cout << "cdram free_with_objectives=" << memory.available(Memory::Video) - objectives_video << '\n';
}

// Input boundary for the chapter survey. Each row lists the actual level
// names that may overlap, including hidden residents and predicted reads.
using ResidentSets = std::vector<campaign::Levels>;

struct Pack {
    Directory d;
    std::vector<uint64_t> masks, texture_masks;
    std::map<std::string, unsigned> ids;
    std::ofstream out;
    fs::path root;
    uint32_t offset() {
        auto at = out.tellp();
        if (at < 0 || at > INT32_MAX) throw std::runtime_error("level pack exceeds 2 GiB");
        return uint32_t(at);
    }
    template<class T> void write(const T& data) {
        if (!data.empty()) out.write(reinterpret_cast<const char*>(data.data()), data.size()*sizeof(data[0]));
    }

    void chunk(Level& l, uint64_t mask) {
        std::string path = (root / (std::string(l.name) + ".vsc")).string();
        std::string why;
        SceneData scene, mapped;
        SceneLods lod;
        if (!load_scene_file(path, &scene, &why) ||
            !load_scene_lods(path + ".vsl", path, scene, &lod, &why) ||
            !batch_irradiance_scene(std::move(scene), &mapped, &why, true))
            throw std::runtime_error(why);
        l.first = uint32_t(d.refs.size());
        l.count = uint32_t(mapped.textures.size());
        for (const auto& name : mapped.textures) {
            auto id = ids.at(name);
            d.refs.push_back(id);
            texture_masks[id] |= mask;
        }
        // A stand-alone vertex colour ramp is a tiny linear texture. The
        // shader still reads it through the second sampler. A page shared
        // with any irradiance chart stays in the tiled light pool.
        for (const auto& lm : mapped.lightmaps)
            if (lm.name != me::kVertexEmissionRamp)
                d.images.at(d.refs.at(l.first + lm.texture_index)).light = 1;
        std::vector<SceneVertex> vertices;
        std::vector<SceneDraw> draws;
        packing::weld(mapped, lod, draws, vertices);
        auto meta = metadata(mapped, draws);
        l.metadata = {0, uint32_t(meta.size()), offset()};
        write(meta);
        l.vertices = {0, uint32_t(vertices.size()*sizeof(SceneVertex)), offset()};
        l.indices.bytes = uint32_t(mapped.indices.size()*2);
        write(vertices);
        l.groups = uint32_t(lod.groups.size());
        l.clusters = uint32_t(lod.clusters.size());
        std::vector<SceneLodCluster> clusters;
        std::vector<uint16_t> words;
        if (!compact_scene_lods(lod, draws, clusters, words, &why)) throw std::runtime_error(why);
        l.words = uint32_t(words.size());
        l.lod = {0, uint32_t(lod_bytes(l, d.header.version)), offset()};
        if (lod.exact_groups.size() != l.groups) throw std::runtime_error("missing exact groups");
        write(lod.groups);
        write(clusters);
        write(words);
        write(lod.exact_groups);
        CacheHash hash;
        hash.update(meta.data(), meta.size());
        hash.update(lod.groups.data(), lod.groups.size()*4);
        hash.update(clusters.data(), clusters.size()*sizeof(SceneLodCluster));
        hash.update(words.data(), words.size()*2);
        hash.update(lod.exact_groups.data(), lod.exact_groups.size());
        l.checksum = hash.digest();
    }

    void run(const campaign::ChapterSpec& spec, const std::string& path, const ResidentSets& sets, const LevelBudget& profile) {
        std::map<std::string, uint64_t> members;
        if (sets.size() > 64) throw std::runtime_error("too many simultaneous-set rows");
        for (size_t z = 0; z < sets.size(); ++z)
            for (const auto& level : sets[z]) members[level] |= uint64_t(1) << z;
        std::ifstream table(root / "bytes.tsv");
        std::map<std::string, size_t> expected;
        std::string line;
        while (std::getline(table, line)) {
            std::istringstream row(line);
            std::string key;
            size_t vb;
            if (row >> key >> vb) expected.emplace(key, vb);
        }
        auto add = [&](const std::string& key) {
            Level l{};
            if (key.size() >= sizeof l.name || !expected.count(key)) throw std::runtime_error("bad level " + key);
            std::strcpy(l.name, key.c_str());
            masks.push_back(rows_of(members, key, expected.at(key) != 0));
            if (expected.at(key)) {
                SceneData scene;
                std::string why;
                if (!load_scene_file((root / (key+".vsc")).string(), &scene, &why))
                    throw std::runtime_error(why);
                for (auto& name : scene.textures) ids.emplace(name, unsigned(ids.size()));
                d.header.refs += uint32_t(scene.textures.size());
                l.vertices.bytes = uint32_t(expected.at(key));
            }
            d.levels.push_back(l);
        };
        add(spec.persistent);
        for (const auto& key : spec.sublevels) add(key);
        d.header.version = '3';
        d.sources.resize(spec.zones.size());
        std::ifstream id(root / "cook.id", std::ios::binary);
        if (!id.read(reinterpret_cast<char*>(d.sources.data()), d.sources.size()*sizeof(Sha256Digest)) ||
            id.peek() != EOF) throw std::runtime_error("missing or invalid cook.id");
        d.images.resize(ids.size());
        texture_masks.resize(ids.size());
        d.header.levels = uint32_t(d.levels.size());
        d.header.images = uint32_t(d.images.size());
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(path, std::ios::binary);
        out.seekp(sizeof(Header) + sizeof(Level)*d.levels.size() + sizeof(levels::Image)*ids.size()
                  + 4*d.header.refs + d.source_bytes());
        std::vector<Placement> pools[PoolCount];
        for (size_t i = 0; i < d.levels.size(); ++i) {
            auto& l = d.levels[i];
            if (!l.vertices.bytes) continue;
            chunk(l, masks[i]);
            pools[Vertex].push_back({masks[i], &l.vertices});
            pools[Index].push_back({masks[i], &l.indices});
            pools[Lod].push_back({masks[i], &l.lod});
        }
        // IDs were assigned on first use, in level order. Keep the old
        // placement order below so only the file offsets change.
        std::vector<const std::string*> first_use(ids.size());
        for (const auto& [name, id] : ids) first_use[id] = &name;
        for (size_t id = 0; id < first_use.size(); ++id) {
            auto image = packing::prepare(root / "textures" / *first_use[id], packing::Layout::Vtp);
            auto& entry = d.images[id];
            entry.desc = image.texture;
            entry.span = {0, entry.desc.bytes, offset()};
            write(image.bytes);
        }
        for (const auto& pair : ids) {
            auto& entry = d.images[pair.second];
            pools[entry.light ? Light : Texture].push_back({texture_masks[pair.second], &entry.span});
        }
        for (unsigned i = 0; i < PoolCount; ++i) {
            d.header.capacity[i] = place(pools[i], i);
            std::cout << "pool " << i << " bytes " << d.header.capacity[i] << '\n';
        }
        check_banks(d, profile);
        d.header.bytes = offset();
        d.header.checksum = d.checksum();
        out.seekp(0);
        out.write(reinterpret_cast<const char*>(&d.header), sizeof d.header);
        write(d.levels);
        write(d.images);
        write(d.refs);
        const auto zones = uint32_t(d.sources.size());
        out.write(reinterpret_cast<const char*>(&zones), sizeof zones);
        write(d.sources);
        out.close();
        Directory check;
        std::string why;
        if (!check.open(path, why)) throw std::runtime_error(why);
        std::cout << d.levels.size() << " levels " << ids.size() << " textures " << d.header.bytes << " bytes\n";
    }
};
} // namespace

int main(int argc, char** argv) try {
    if ((argc == 4 || (argc == 5 && std::string(argv[4]) == "--height-fog")) &&
        std::string(argv[1]) == "--diffuse-budget") {
        diffuse_plan(argv[2], argv[3], argc == 5);
        return 0;
    }
    if (argc == 3 && (std::string(argv[1]) == "--shared-animations" || std::string(argv[1]) == "--edge-animations")) {
        cook_animations(argv[2], std::string(argv[1]) == "--shared-animations" ? AnimationSet::Shared : AnimationSet::Edge);
        return 0;
    }
    amr::campaign::take_chapter_table(argc, argv);
    if (argc < 3) throw std::runtime_error(
        "me_stream_pack --diffuse-budget spans.tsv scores.tsv [--height-fog] | "
        "me_stream_pack [--chapters FILE] chapter chunks file 0+2[+package] ... | --check file --free VIDEO PHY USER "
        "[--height-fog] [--cap bytes] [--user-lights] [--zone-blocks count] [--stage chapter dir]");
    const bool check = std::string(argv[1]) == "--check";
    auto* spec = check ? nullptr : amr::campaign::chapter_for_id(argv[1]);
    if (!check && (!spec || argc < 5)) throw std::runtime_error("unknown or incomplete chapter");
    ResidentSets sets;
    LevelBudget profile;
    bool measured = false, fog = false;
    std::string stage;
    for (int i = check ? 3 : 4; i < argc; ++i) {
        const std::string arg = argv[i];
        if (check && arg == "--stage" && i+2 < argc) {
            spec = amr::campaign::chapter_for_id(argv[++i]);
            if (!spec) throw std::runtime_error("unknown chapter");
            stage = argv[++i];
            if (stage.empty()) throw std::runtime_error("missing stage directory");
        } else if (arg == "--free" && i + 3 < argc) {
            for (auto& bank : profile.free) {
                bank.clear();
                std::istringstream sizes(argv[++i]);
                std::string value;
                while (std::getline(sizes, value, '+')) bank.push_back(number(value));
                if (bank.empty()) throw std::runtime_error("missing free spans");
            }
            measured = true;
        } else if (arg == "--cap" && i+1 < argc) profile.video_limit = number(argv[++i]);
        else if (arg == "--height-fog") fog = true;
        else if (arg == "--user-lights") profile.phy_lights = false;
        else if (arg == "--zone-blocks" && i+1 < argc) profile.zone_blocks = number(argv[++i]);
        else {
            if (check || arg.empty() || arg.back() == '+') throw std::runtime_error("invalid resident set");
            std::istringstream row(arg);
            std::string part;
            sets.emplace_back();
            while (std::getline(row, part, '+')) {
                if (std::find(spec->sublevels.begin(), spec->sublevels.end(), part) != spec->sublevels.end()) {
                    sets.back().push_back(part);
                    continue;
                }
                const auto& zone = spec->zones.at(number(part));
                sets.back().insert(sets.back().end(), zone.begin(), zone.end());
            }
        }
    }
    if (!measured) {
        if (!spec || spec->id != "SP01b") throw std::runtime_error("supply post-upload --free counts");
        profile.free = flight_estimate().free;
        std::cout << "estimated banks from Flight g28 before_pools, adjusted for haze and bloom\n";
    }
    if (fog) charge_video(profile, fog_video);
    if (check) {
        Directory d;
        std::string why;
        if (!d.open(argv[2], why)) throw std::runtime_error(why);
        if (!stage.empty() && !d.matches(stage, spec->persistent, spec->zones.size(), why, true))
            throw std::runtime_error(why);
        if (!stage.empty()) check_collision_sources(*spec, stage);
        check_banks(d, profile);
        return 0;
    }
    const fs::path file = argv[3], temp = file.string()+".part";
    if (fs::exists(temp)) throw std::runtime_error("busy level pack output");
    try {
        Pack p;
        p.root = argv[2];
        p.run(*spec, temp.string(), sets, profile);
        // level_pack.py stages the loose chapter here. Standalone layout
        // experiments with just a directory of scene chunks need no UPKs.
        const auto stage_root = file.parent_path();
        if (file.filename() == "levels.vlp.new" && fs::is_regular_file(stage_root / "E0/plain/me-boot.id"))
            cook_animations(stage_root, AnimationSet::Chapter);
        fs::rename(temp, file);
    } catch (...) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        throw;
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
