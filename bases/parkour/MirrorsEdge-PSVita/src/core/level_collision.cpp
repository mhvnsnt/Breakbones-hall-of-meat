#include "core/vfs.h"
#include "component_time.h"
#include "octree_order.h"
#include "arrival_timing.h"
#include "engine_clock.h"
#include "activation_timing.h"
#include "activation_bundle.h"
#include "level_collision.h"
#include "step_watch.h"
#include "collision_instanced.h"
#include "cache_hash.h"
#include "body_blob.h"
#include "collision_cook.h"
#include "collision_revision.h"
#include "linker.h"
#include "me_placement.h"
#include "native_retention.h"
#include "mesh.h"
#include "perf.h"
#include "work_counts.h"
#include "props.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#ifdef __vita__
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#endif

namespace amr {
#ifdef __vita__
bool window_slow = false;
bool anyray_slow = false;
#else
bool window_slow = std::getenv("ME_WINDOW_SLOW") != nullptr;
bool anyray_slow = std::getenv("ME_ANYRAY_SLOW") != nullptr;
#endif
namespace {
size_t collision_read(void* data, size_t size, size_t count, FILE* file) {
    ArrivalZone read(ArrivalPhase::Read);
    const auto got = std::fread(data, size, count, file);
    arrival_read(size * got);
    return got;
}

uint64_t wall_us() {
    return engine_clock_us();
}
bool hex_text(const std::string& value) {
    return value.size()==64 && value.find_first_not_of("0123456789abcdef")==std::string::npos;
}
bool decode_sha(const std::string& s, Sha256Digest& out) {
    if (!hex_text(s)) return false;
    auto digit=[](char c){return c<='9' ? c-'0' : c-'a'+10;};
    for (size_t i=0;i<out.size();++i) out[i]=uint8_t(digit(s[2*i])*16+digit(s[2*i+1]));
    return true;
}
std::string sha_text(const std::string& data) {
    Sha256 sha;
    sha.update(data.data(), data.size());
    return sha256_hex(sha.digest());
}
constexpr uint32_t header_size = 160, format_version = 1;
uint32_t u32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1])<<8 | uint32_t(p[2])<<16 | uint32_t(p[3])<<24;
}
void put(std::vector<uint8_t>& b, uint32_t n) {
    for (int i=0;i<4;++i) b.push_back(uint8_t(n>>(8*i)));
}
void word(std::vector<uint8_t>& b, size_t at, uint32_t n) {
    for (int i=0;i<4;++i) b[at+i]=uint8_t(n>>(8*i));
}
void text(std::vector<uint8_t>& b, const std::string& s) {
    put(b,uint32_t(s.size())); b.insert(b.end(),s.begin(),s.end());
}
void source(std::vector<uint8_t>& b,uint64_t n,const Sha256Digest& digest) {
    put(b,uint32_t(n)); put(b,uint32_t(n>>32)); b.insert(b.end(),digest.begin(),digest.end());
}
uint64_t checksum(const uint8_t* b,size_t n) {
    CacheHash h;h.update(b,128);h.update(b+136,n-136);return h.digest();
}
bool native_little() {uint32_t n=1;return *reinterpret_cast<uint8_t*>(&n)==1;}
bool level_has_terrain(const Linker& lk, const std::string& level) {
    for (const auto& package : lk.packages())
        if (package->name() == level) return package_has_terrain(*package);
    return false;
}
// A sublevel's own classes are its level script. They cannot change what
// another level collides with, unless that level refers to them.
bool sibling_level(const Linker& lk, const Package& package, const std::string& level, LevelCollisionIdentity::Cost& cost) {
    return lk.profile() == GameProfile::MirrorsEdge && package.name() != level && package.holds_level(&cost.source_rows);
}
void sweep_hit(const CollisionHit& h,SweepHit* out) { if(out && h.hit) *out=h; }
#define COUNTERS(X) X(levels) X(bsp_models) X(bsp_triangles) X(brush_models) X(brush_triangles) \
 X(mesh_instances) X(mesh_triangles) X(convex_hulls) X(convex_triangles) X(boxes) X(box_triangles) \
 X(spheres) X(sphere_triangles) X(sphyls) X(missing_meshes) X(bad_exports)
#define COUNT(n) + 1
static_assert(56 + 4 * (0 COUNTERS(COUNT)) == alc3::kCornerHashOffset, "collision header counters");
#undef COUNT
#define STORAGE(X) X(triangles) X(vertices) X(groups) X(bvh_nodes) X(bvh_leaves) X(bytes) \
 X(vertex_bytes) X(triangle_bytes) X(order_bytes) X(bvh_bytes) X(group_bytes) X(terrain_bytes) X(terrain_triangles)
}

namespace {
// Portable across host/Vita paths and timestamps. Sample the UE3 summary
// (including its GUID), interior and tail. This detects a mismatched install,
// not arbitrary edits outside the samples. Use alc3.strict for a full audit.
bool fingerprint(const std::string& path, uint64_t size, std::string& result, uint64_t& bytes) {
    std::unique_ptr<FILE, decltype(&std::fclose)> f(amr::vfs::open_stdio(path.c_str()), std::fclose);
    if (!f || !size || size > INT32_MAX) return false;
    Sha256 sha;
    sha.update(&size, sizeof size); // ME host and target are little endian
    uint8_t block[4096];
    const auto n = size_t(std::min<uint64_t>(size, sizeof block));
    const auto last = size - n;
    for (auto offset : {uint64_t(0), last / 2, last}) {
        if (std::fseek(f.get(), long(offset), SEEK_SET)) return false;
        if (collision_read(block, 1, n, f.get()) != n) return false;
        sha.update(block, n);
        bytes += n;
        if (!last) break;
    }
    result = sha256_hex(sha.digest());
    return true;
}
}  // namespace

bool LevelCollisionSourceHashes::append_sample(const std::string& index, const std::string& path,
                                                const Sha256Digest& full) {
    FileVersion version{};
    std::string sample;
    uint64_t bytes = 0;
    if (!file_version(path, version) || !fingerprint(path, version[0], sample, bytes)) return false;
    const auto row = sample + sha256_hex(full);
    const auto record = row + sha_text("ME-ALC-SAMPLES-1:" AMR_COLLISION_REVISION + row) + "\n";
    auto* f = std::fopen(index.c_str(), "ab");
    if (!f) return false;
    const bool ok = std::fwrite(record.data(), 1, record.size(), f) == record.size();
    return !std::fclose(f) && ok;
}

bool LevelCollisionSourceHashes::open_samples(const std::string& path, std::string* revision) {
    if (revision) revision->clear();
    std::unique_ptr<FILE, decltype(&std::fclose)> f(amr::vfs::open_stdio(path.c_str()), std::fclose);
    if (!f) return false;
    // Legacy files start with a hexadecimal fingerprint. Never trust a
    // matching header alone. Check every row against the compiled revision.
    std::string signing_revision;
    const int first = std::fgetc(f.get());
    if (first == '@') {
        char header[65];
        if (std::fread(header, 1, sizeof header, f.get()) != sizeof header || header[64] != '\n')
            return false;
        const std::string found(header, 64);
        if (!hex_text(found)) return false;
        if (revision) *revision = found;
        if (found != AMR_COLLISION_REVISION && found != ME_TRIAL_REVISION) return false;
        signing_revision = found;
    } else if (first == EOF || std::ungetc(first, f.get()) == EOF) return false;
    decltype(samples_) parsed;
    char record[193];
    for (unsigned i = 0; i <= 1024; ++i) {
        const size_t n = std::fread(record, 1, sizeof record, f.get());
        if (!n && std::feof(f.get()) && !std::ferror(f.get()) && !parsed.empty()) {
            samples_ = std::move(parsed);
            return true;
        }
        if (n != sizeof record || record[192] != '\n') return false;
        const std::string row(record, 128);
        const auto key = row.substr(0, 64);
        Sha256Digest full;
        if (!hex_text(key) || !decode_sha(row.substr(64), full)) return false;
        auto matches = [&](const std::string& rev) {
            return sha_text("ME-ALC-SAMPLES-1:" + rev + row) == std::string(record + 128, 64);
        };
        // Legacy SP00 and Edge indices have no header. Pin the entire file
        // to the first row's signer. Never accept a splice of two revisions.
        if (signing_revision.empty()) {
            signing_revision = AMR_COLLISION_REVISION;
#if ME_TRIAL
            if (matches(ME_TRIAL_REVISION)) signing_revision = ME_TRIAL_REVISION;
#endif
        }
        if (!matches(signing_revision)) return false;
        auto [it, added] = parsed.emplace(key, full);
        if (!added && it->second != full) return false;
    }
    return false;
}

void LevelCollisionSourceHashes::open_me_sources(const std::string& directory, const std::string& pack) {
    FileVersion ignored{};
    if (!hex_text(pack) || file_version(directory + "/alc3.strict", ignored)) return;
    // A corrupt or obsolete index triggers a fresh full audit. Legacy
    // installations without one keep their original local receipt behavior.
    const auto index = directory + "/alc3.sources";
    if (file_version(index, ignored)) open_samples(index);
    else open_receipt(directory + "/alc3.receipt", pack);
}

std::string LevelCollisionSourceHashes::open_me_zones(const std::vector<std::string>& directories,
                                                       const std::string& pack) {
    *this = {};
    auto problem = [](const std::string& dir, const char* cause, std::string found = {}) {
        // Old indices have no printable revision. Report the adjacent
        // body cook separately, without treating it as proof of the index.
        if (found.empty()) {
            const auto body = dir + "/plain/Core.amb";
            std::unique_ptr<FILE, decltype(&std::fclose)> f(amr::vfs::open_stdio(body.c_str()), std::fclose);
            char header[blobfmt::kOffPackId];
            if (f && std::fread(header, 1, sizeof header, f.get()) == sizeof header &&
                !std::memcmp(header, "AMB1", 4)) {
                const std::string revision(header + blobfmt::kOffRevision, 64);
                if (hex_text(revision)) found = revision + " (Core.amb)";
            }
        }
        return "alc3.sources " + dir + " " + cause + " expected=" AMR_COLLISION_REVISION
               " found=" + (found.empty() ? "unknown" : found) + " slow reads";
    };
    if (!hex_text(pack)) return problem(directories.empty() ? "." : directories.front(), "invalid pack id");
    FileVersion ignored{};
    std::string receipt_dir, warning;
    decltype(samples_) merged;
    for (const auto& dir : directories) {
        if (dir.empty()) continue;
        if (file_version(dir + "/alc3.strict", ignored)) return problem(dir, "strict");
        if (receipt_dir.empty() && file_version(dir + "/alc3.receipt", ignored))
            receipt_dir = dir;
        const auto path = dir + "/alc3.sources";
        if (!file_version(path, ignored)) {
            if (warning.empty()) warning = problem(dir, "missing");
            continue;
        }
        // Never publish a partial index or fall back to a receipt after a
        // corrupt, stale or conflicting record in any participating zone.
        LevelCollisionSourceHashes zone;
        std::string revision;
        if (!zone.open_samples(path, &revision)) return problem(dir, "invalid or stale", revision);
        merged.merge(zone.samples_);
        if (merged.size() > 1024) return problem(dir, "too many samples", revision);
        for (const auto& row : zone.samples_)
            if (merged.at(row.first) != row.second) return problem(dir, "conflict", revision);
    }
    if (!merged.empty()) samples_ = std::move(merged);
    else if (!receipt_dir.empty())
        open_receipt(receipt_dir + "/alc3.receipt", read_pack_stamp(receipt_dir + "/plain/me-boot.id"));
    return warning;
}

void PrivateCollision::sample_source(const Package& package) {
    path = package.source_path();
    const auto& original = package.source_version();
    uint64_t bytes = 0;
    FileVersion before{};
    if (original == FileVersion{} || !file_version(path, before) || before != original ||
        !fingerprint(path, original[0], sample, bytes) || !file_version(path, version) || version != before)
        sample.clear();
}

void LevelCollisionSourceHashes::remember_sample(const std::string& path, const Version& version,
                                                 const std::string& sample) {
    if (sample.empty()) return;
    auto match = samples_.find(sample);
    if (match != samples_.end()) entries_[sha_text(path)] = {version, match->second, false, true};
}

struct LevelCollisionWalk::SourceRead {
    FileVersion version;
    std::string path;
    std::unique_ptr<vfs::File> file;
    Sha256 sha;
    uint8_t block[16384];
};

bool LevelCollisionSourceHashes::hash(const std::string& path, uint64_t* size, Sha256Digest* digest,
                                      LevelCollisionIdentity::Cost& cost, bool config, bool allow_pipeline,
                                      LevelCollisionWalk* walk, uint64_t deadline) {
    auto& io = config ? cost.config_io_us : cost.package_io_us;
    auto& cpu = config ? cost.config_sha_us : cost.package_sha_us;
    auto& bytes = config ? cost.config_bytes : cost.package_bytes;
    auto& files = config ? cost.config_files : cost.package_files;
    FileVersion before, opened, after;
    auto start=wall_us();
    const bool versioned=file_version(path,before);
    io+=wall_us()-start;
    if (!versioned) return false;
    const bool resume = walk && walk->reading;
    if (resume && (walk->reading->path != path || walk->reading->version != before)) return false;
    const auto path_key=sha_text(path);
    const auto cached=entries_.find(path_key);
    if (!resume && cached!=entries_.end() && cached->second.version==before) {
        *size=before[0]; *digest=cached->second.digest;
        if (!config) ++cost.package_hits;
        if (cached->second.sampled) ++cost.sample_hits;
        if (cached->second.receipt) ++cost.receipt_hits;
        return true;
    }

    if (!resume && !config && !samples_.empty()) {
        start = wall_us();
        std::string sample;
        if (!fingerprint(path, before[0], sample, cost.sample_bytes) ||
            !file_version(path, after) || after != before) return false;
        io += wall_us() - start;
        const auto it = samples_.find(sample);
        if (it != samples_.end()) {
            *size = before[0];
            *digest = it->second;
            entries_[path_key] = {before, *digest, false, true};
            ++cost.sample_hits;
            return true;
        }
        // Unlisted packages still require the original full-file digest.
    }
    start=wall_us();
    auto file = resume ? std::move(walk->reading->file) : vfs::File::open(path);
    if (!file) return false;
    auto close = [&] { file.reset(); };
    auto snapshot = [&](FileVersion& v) { return file->version(v); };
    auto read = [&](uint8_t* b, size_t n) -> int64_t {
        ArrivalZone io_read(ArrivalPhase::Read);
        const auto count = file->read(b,n);
        arrival_read(count);
        return !count && file->tell() < file->size() ? -1 : int64_t(count);
    };
    if (!resume) ++files;
    bool ok=snapshot(opened) && opened==before;
    io+=wall_us()-start;
    CollisionSourceRead stream;
    if (resume || (walk && deadline && !config)) {
        if (!ok) return false;
        if (!resume) {
            walk->reading = std::make_shared<LevelCollisionWalk::SourceRead>();
            walk->reading->path = path;
            walk->reading->version = before;
        }
        auto& pending = *walk->reading;
        while (file->tell() < before[0]) {
            const auto count = size_t(std::min<uint64_t>(sizeof pending.block, before[0] - file->tell()));
            start = wall_us();
            if (read(pending.block, count) != int64_t(count)) return false;
            const auto loaded = wall_us();
            io += loaded - start;
            pending.sha.update(pending.block, count);
            cpu += wall_us() - loaded;
            bytes += count;
            if (deadline && file->tell() < before[0] && step_watch.mark("source hash") >= deadline) {
                pending.file = std::move(file);
                return true;
            }
        }
        if (read(pending.block, 1) != 0) return false;
        stream.bytes = file->tell();
        stream.digest = pending.sha.digest();
        walk->reading.reset();
    } else {
        ok=ok && stream.run(read,before[0],allow_pipeline && !config);
        io+=stream.io_us;
        cpu+=stream.sha_us;
        bytes+=stream.bytes;
        if (stream.pipelined) {
            cost.pipeline_bytes+=stream.bytes;
            cost.pipeline_overlap_us+=stream.overlap_us;
        }
    }
    start=wall_us();
    ok=ok && stream.bytes==before[0] && snapshot(after) && after==before;
    close();
    ok=ok && file_version(path,after) && after==before;
    io+=wall_us()-start;
    if (!ok) return false;
    *size=stream.bytes;
    *digest=stream.digest;
#ifndef __vita__
    // Point ME_ALC_SEED_OUT at a fresh alc3.sources for each collision
    // cook. Both SP01 zones append to it, including shared dependencies.
    if (!config) {
        const char* seed = std::getenv("ME_ALC_SEED_OUT");
        if (seed && *seed && (!append_sample(seed, path, *digest) ||
                              !file_version(path, after) || after != before)) return false;
    }
#endif
    entries_[path_key]={before,*digest,false};
    dirty_=true;
    return true;
}

bool LevelCollisionSourceHashes::open_receipt(const std::string& path, const std::string& pack) {
    // The presence of a seed is an explicit opt-in for a locally verified
    // installation. This is not a substitute for re-auditing writable media.
    constexpr size_t limit=256*1024;
    if (!hex_text(pack)) return false;
    std::unique_ptr<FILE,decltype(&std::fclose)> f(amr::vfs::open_stdio(path.c_str()),std::fclose);
    if (!f || std::fseek(f.get(),0,SEEK_END)) return false;
    const long length=std::ftell(f.get());
    if (length<=0 || size_t(length)>limit || std::fseek(f.get(),0,SEEK_SET)) return false;
    std::string blob(size_t(length),'\0');
    if (std::fread(blob.data(),1,blob.size(),f.get())!=blob.size()) return false;
    if (blob=="AMR-ALC-SOURCE-SEED-1\n") {
        receipt_path_=path; pack_=pack; return true;
    }
    constexpr std::string_view magic = "AMR-ALC-SOURCE-RECEIPT-1\n";
    constexpr size_t revision_end = magic.size() + 64;
    constexpr size_t pack_end = revision_end + 1 + 64;
    constexpr size_t hash_begin = pack_end + 1, hash_end = hash_begin + 64;
    if (blob.size() <= hash_end || blob.compare(0, magic.size(), magic) ||
        blob[revision_end] != '\n' ||
        !sealed_stream_core_revision(std::string_view(blob).substr(magic.size(), 64)) ||
        blob.compare(revision_end + 1, 64, pack) || blob[pack_end] != '\n' ||
        blob[hash_end] != '\n') return false;
    const std::string rows = blob.substr(hash_end + 1);
    if (sha_text(rows) != blob.substr(hash_begin, 64)) return false;
    std::map<std::string,Entry> parsed;
    std::istringstream input(rows);
    std::string row;
    while (std::getline(input,row)) {
        std::istringstream line(row);
        std::string path_sha, hash, extra;
        Entry entry{};
        if (!(line>>path_sha) || !hex_text(path_sha)) return false;
        for (auto& n:entry.version) if (!(line>>n)) return false;
        if (!(line>>hash) || (line>>extra) || !decode_sha(hash,entry.digest)) return false;
        entry.receipt=true;
        if (!parsed.emplace(path_sha,entry).second) return false;
    }
    entries_=std::move(parsed);
    receipt_path_=path; pack_=pack;
    return true;
}

void LevelCollisionSourceHashes::save_receipt() const try {
    if (!dirty_ || receipt_path_.empty()) return;
    std::ostringstream rows;
    for (const auto& pair:entries_) {
        if (pair.second.sampled) continue;
        rows<<pair.first;
        for (auto n:pair.second.version) rows<<' '<<n;
        rows<<' '<<sha256_hex(pair.second.digest)<<'\n';
    }
    const std::string payload=rows.str();
    const std::string blob=std::string("AMR-ALC-SOURCE-RECEIPT-1\n")+AMR_COLLISION_REVISION+"\n"+
        pack_+"\n"+sha_text(payload)+"\n"+payload;
    if (blob.size()>256*1024) return;
    const std::string partial=receipt_path_+".part";
    auto* file=std::fopen(partial.c_str(),"wb");
    if (!file) return;
    const bool wrote=std::fwrite(blob.data(),1,blob.size(),file)==blob.size();
    const bool closed=!std::fclose(file);
    if (!wrote || !closed || std::rename(partial.c_str(),receipt_path_.c_str())) std::remove(partial.c_str());
    else dirty_ = false;
} catch (const std::bad_alloc&) {
    // The verified run still succeeds if there is not enough memory to write
    // its optional receipt. The previous receipt/seed remains usable.
}

bool level_collision_identity(Linker& lk,const std::string& level,const std::string& coalesced,
                              LevelCollisionIdentity* out,std::string* error,LevelCollisionSourceHashes* hashes,unsigned format,
                              bool hash_pipeline, const LevelCollisionProviders* providers,
                              LevelCollisionWalk* walk, uint64_t deadline) {
    LevelCollisionWalk local_walk;
    auto& w = walk ? *walk : local_walk;
    if (w.phase == LevelCollisionWalk::Done) return true;
    auto& sources = w.sources;
    auto& exports = w.exports;
    auto& wide_indices = w.wide_indices;
    auto expired = [&](const char* what) { return step_watch.mark(what) >= deadline && deadline; };
    const auto begin=wall_us();
    LevelCollisionSourceHashes local;
    if (!hashes) hashes=&local;
    auto fail=[&](const std::string& why) {if(error)*error=why;return false;};
    if (w.phase == LevelCollisionWalk::Start) {
        const auto before = out->cost.source_rows;
        *out = {};
        out->cost.source_rows = before;
        exports = nullptr;
        // A package that was read once answers at once: after a pause the search starts over, and it comes further.
        auto rows = before;
        auto looked = [&] {
            const bool read = !sources_slow && rows != out->cost.source_rows;
            rows = out->cost.source_rows;
            return read && expired("sources");
        };
        if (level.empty() || level.find_first_of("/\\:")!=std::string::npos || level.find("..")!=std::string::npos)
            return fail("unsafe level name");
        sources.insert(level);
        for (size_t i = 0; i < lk.packages().size(); ++i) {
            const auto& name = lk.packages()[i]->name();
            if (!providers && lk.package_has_fields(i)) {
                if (!sibling_level(lk, *lk.packages()[i], level, out->cost)) sources.insert(name);
                if (looked()) return true;
            }
            if (name == level) {
                if (exports) return fail("ambiguous collision level: " + level);
                exports = &lk.package_exports(i);
                w.target = lk.packages()[i].get();
            }
        }

        if (!exports) return fail((providers ? "missing collision target: " : "collision source absent: ") + level);
        if (providers) {
            for (const auto& provider : *providers) {
                size_t i = 0;
                while (i < lk.packages().size() && lk.packages()[i]->name() != provider) ++i;
                if (i == lk.packages().size() || !lk.package_has_fields(i))
                    return fail("invalid collision field provider: " + provider);
                if (!sibling_level(lk, *lk.packages()[i], level, out->cost)) sources.insert(provider);
                if (looked()) return true;
            }
        }
        w.cursor = exports->size();
        w.phase = LevelCollisionWalk::Graph;
        step_watch.mark("sources");
    }
    // Only the target package's linked exports seed the walk. Re-read live
    // properties for each arrival, including links out of the package.
    // The local cache shares class property lookups, never placed values.
    const std::array<Name, 4> names_ref{names().make("StaticMesh"), names().make("BodySetup"),
                                       names().make("Brush"), names().make("BrushComponent")};
    const Name components = names().make("StaticMeshComponents");
    if (w.phase == LevelCollisionWalk::Graph) {
        auto& pending = w.pending;
        auto& visited_packages = w.visited_packages;
        auto& properties = w.properties;
        auto visit = [&](Object* o) {
            if (!o) return;
            // Each local export already has exactly one turn in the walk.
            if (o->package == w.target && size_t(o->export_index) < exports->size() &&
                (*exports)[o->export_index] == o) return;
            if (w.visited.insert(o).second) pending.push_back(o);
        };
        unsigned batch = 0;
        while (w.cursor || !pending.empty()) {
            if (batch == 64) {
                if (expired("collision graph")) {
                    out->cost.traversal_us += wall_us() - begin;
                    return true;
                }
                batch = 0;
            }
            ++batch;
            Object* o;
            if (pending.empty()) o = (*exports)[--w.cursor];
            else { o = pending.back(); pending.pop_back(); }
            if (!o) continue;
            ++out->cost.graph_objects;
            if (o->package && visited_packages.insert(o->package).second)
                sources.insert(o->package->name());
            if (o->cls && o->cls->package && visited_packages.insert(o->cls->package).second)
                sources.insert(o->cls->package->name());
            if (!wide_indices && o->cls && o->cls->name == names_ref[0])
                wide_indices = static_mesh_may_use_wide_indices(o);
            if (!o->cls || !o->props) continue;
            auto [entry, added] = properties.try_emplace(o->cls);
            auto& bindings = entry->second;
            if (added) {
                ++out->cost.graph_classes;
                for (size_t i = 0; i < names_ref.size(); ++i) {
                    auto* p = o->cls->find_prop(names_ref[i]);
                    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component))
                        bindings.refs[i] = p;
                }
                auto* p = o->cls->find_prop(components);
                if (p && p->pk == PropKind::Array) bindings.array = p;
            }
            for (auto* p : bindings.refs) {
                if (!p) continue;
                Object* ref;
                std::memcpy(&ref, o->props + p->offset, sizeof ref);
                visit(ref);
            }
            if (auto* p = bindings.array) {
                const auto* a = reinterpret_cast<const ScriptArray*>(o->props + p->offset);
                if (a->data && a->num > 0) {
                    auto* refs = static_cast<Object**>(a->data);
                    for (int i = 0; i < a->num; ++i) visit(refs[i]);
                }
            }
        }
        out->cost.traversal_us += wall_us()-begin;
        w.phase = LevelCollisionWalk::Terrain;
        if (expired("collision graph")) return true;
    }
    auto& key = out->key;
    if (w.phase == LevelCollisionWalk::Terrain) {
        // Terrain is identified by the original export table, including slots
        // without a linked object. Keep the key empty until the answer is known.
        bool terrain = false;
        if (format == 3) {
            const size_t count = w.target->exports().size();
            while (w.cursor < count) {
                const auto batch = deadline ? std::min<size_t>(256, count - w.cursor) : count - w.cursor;
                terrain = package_has_terrain(*w.target, w.cursor, batch);
                if (terrain) break;
                w.cursor += batch;
                if (w.cursor < count && expired("terrain")) return true;
            }
            w.cursor = 0;
        }
        // Change the algorithm name with collision parsing, math or eligibility.
        const bool me = lk.profile() == GameProfile::MirrorsEdge;
        text(key, format != 3 ? "level-collision-1" :
                  me ? (terrain ? alc3::kSolidsTerrainAlgorithm : alc3::kSolidsAlgorithm) :
                  terrain ? alc3::kTerrainAlgorithm : "level-collision-3");
        if (me) text(key, "pc-placed-components-2");
        text(key,level);
        uint64_t n=0;Sha256 empty;Sha256Digest hash=empty.digest();
        if (!coalesced.empty() && !hashes->hash(coalesced,&n,&hash,out->cost,true)) return fail("cannot hash collision config");
        source(key,n,hash);put(key,uint32_t(sources.size()));
        w.phase = LevelCollisionWalk::Sources;
        step_watch.mark("terrain");
    }
    if (w.phase == LevelCollisionWalk::Sources) {
        uint64_t n = 0;
        Sha256Digest hash{};
        size_t index = 0;
        for (const auto& name:sources) {
            if (index++ < w.cursor) continue;
            const Package* package=nullptr;
            for (const auto& p : lk.packages()) {
                if (p->name() != name) continue;
                if (package) return fail("ambiguous collision source: " + name);
                package = p.get();
            }
            if (!package) return fail("collision source absent: "+name);
            if (package->source_path().empty() ||
                !hashes->hash(package->source_path(), &n, &hash, out->cost, false, format == 3 && hash_pipeline, walk, deadline))
                return fail("cannot hash collision source: "+name);
            if (w.reading) return true;
            if (n!=package->file_size()) return fail("collision source changed: "+name);
            text(key,name);source(key,n,hash);out->sources.push_back(name);
            ++w.cursor;
            if (expired("source hash")) return true;
        }
        w.cursor = 0;
        w.phase = LevelCollisionWalk::Inputs;
    }
    const auto key_start = wall_us();
    // The source pass already resolved the unique export table. Keep using it
    // across visits, even for an empty level (the first batch writes the mode).
    const auto count = exports->size();
    do {
        const auto batch = deadline ? std::min<size_t>(16, count - w.cursor) : count - w.cursor;
        collision_level_inputs(*exports, &key, w.cursor, batch);
        w.cursor += batch;
        if (expired("collision key") && w.cursor < count) {
            out->cost.key_us += wall_us() - key_start;
            return true;
        }
    } while (w.cursor < count);
    // Keep existing ALC1/ALC3 keys for levels unaffected by the signed
    // index bug. Older bakes of large meshes can be missing whole faces.
    if (wide_indices) text(key, "kdop-u16-1");
    while(key.size()%8) key.push_back(0);
    if (!w.key_only) {
        Sha256 sha;
        sha.update(key.data(), key.size());
        out->digest = sha256_hex(sha.digest());
    }
    out->cost.key_us += wall_us()-key_start;
    w.phase = LevelCollisionWalk::Done;
    step_watch.mark("key digest");
    if(error)error->clear();return true;
}

std::vector<uint8_t> CollisionGeometry::level_image_header(const char* magic, uint32_t version,
        const std::vector<uint8_t>& key) const {
    std::vector<uint8_t> b(header_size,0);
    std::memcpy(b.data(),magic,4);
    word(b,4,version);word(b,12,uint32_t(key.size()));word(b,16,uint32_t(vertices_.size()));
    word(b,20,uint32_t(triangles_.size()));word(b,24,uint32_t(groups_.size()));word(b,28,uint32_t(nodes_.size()));
    std::memcpy(b.data()+32,&bmin_,12);std::memcpy(b.data()+44,&bmax_,12);
    size_t at=56;
#define WRITE(n) word(b,at,uint32_t(stats_.n));at+=4;
    COUNTERS(WRITE)
#undef WRITE
    b.insert(b.end(),key.begin(),key.end());
    return b;
}

bool CollisionGeometry::save_level_cooked(const std::string& path,Linker& lk,
        const std::vector<uint8_t>& key,const std::vector<std::string>& sources,std::string* error) const {
    static_assert(sizeof(Vec3)==12 && sizeof(Triangle)==16 && sizeof(BvhNode)==32,"ALC1 ABI");
    if (!native_little() || key.empty() || key.size()%8 || level_block_) {
        if(error)*error="ALC1: invalid cook input";return false;
    }
    auto b=level_image_header("ALC1",format_version,key);
    auto append=[&](const void* ptr,size_t size){if(size){const auto* p=static_cast<const uint8_t*>(ptr);b.insert(b.end(),p,p+size);}};
    append(vertices_.data(),vertices_.size()*12);append(triangles_.data(),triangles_.size()*16);
    append(order_.data(),order_.size()*4);append(nodes_.data(),nodes_.size()*32);
    return write_level_image(b,path,lk,sources,error);
}

bool CollisionGeometry::write_level_image(std::vector<uint8_t>& b,const std::string& path,Linker& lk,
        const std::vector<std::string>& sources,std::string* error,const std::vector<uint8_t>* shared) const {
    auto fail=[&](const char* why){if(error)*error=std::string(reinterpret_cast<const char*>(b.data()),4)+": "+why;return false;};
    auto reference=[&](Object* o) {
        if (!o) {put(b,UINT32_MAX);put(b,0);return true;}
        if (!o->package || o->export_index<0 || lk.resolve(o->package,o->export_index+1)!=o) return false;
        auto it=std::find(sources.begin(),sources.end(),o->package->name());
        if(it==sources.end()) return false;
        put(b,uint32_t(it-sources.begin()));put(b,uint32_t(o->export_index));return true;
    };
    for (const Group& g:groups_) {
        auto* component = g.component;
        if (lk.profile() == GameProfile::MirrorsEdge && component && component->export_index < 0 &&
            me_inherited_mesh(g.actor) == component) component = component->archetype;
        if(!reference(g.actor) || !reference(component)) return fail("unrelocatable group");
        put(b,uint32_t(g.source)|(uint32_t(g.blocks)<<8));
    }
    const size_t max_bytes = b[3] == '3' ? 256u * 1024u * 1024u : size_t(INT32_MAX);
    const size_t front=b.size(), total=front+(shared ? shared->size() : 0);
    if(total>max_bytes) return fail("file too large");
    if(shared) word(b,header_size+u32(b.data()+12),uint32_t(front));
    word(b,8,uint32_t(total));uint64_t h=checksum(b.data(),b.size());std::memcpy(b.data()+128,&h,8);
    auto* f=std::fopen(path.c_str(),"wb");if(!f)return fail("cannot create file");
    bool ok=std::fwrite(b.data(),1,b.size(),f)==b.size();
    if(ok && shared && !shared->empty()) ok=std::fwrite(shared->data(),1,shared->size(),f)==shared->size();
    if(std::fclose(f))ok=false;
    if(!ok)return fail("write failed");if(error)error->clear();return true;
}

bool alc3_matches_key(const std::string& path, const std::vector<uint8_t>& key) {
    const auto close = [](FILE* file) { std::fclose(file); };
    std::unique_ptr<FILE, decltype(close)> f(amr::vfs::open_stdio(path.c_str()), close);
    uint8_t bytes[4096];
    if (!f || key.empty() || !native_little() ||
        collision_read(bytes, 1, header_size, f.get()) != header_size ||
        std::memcmp(bytes, "ALC3", 4) || !alc3::valid_version(3, u32(bytes + 4)) ||
        u32(bytes + 12) != key.size()) return false;
    for (size_t i = 0; i < key.size(); i += sizeof bytes) {
        const auto n = std::min(sizeof bytes, key.size() - i);
        if (collision_read(bytes, 1, n, f.get()) != n || std::memcmp(bytes, key.data() + i, n))
            return false;
    }
    return true;
}

bool PrivateCollision::prepare(const std::string& file, size_t& budget) {
    std::unique_ptr<FILE, decltype(&std::fclose)> f(amr::vfs::open_stdio(file.c_str()), std::fclose);
    uint8_t h[header_size];
    if (!f || collision_read(h, 1, sizeof h, f.get()) != sizeof h || std::memcmp(h, "ALC3", 4) ||
        !alc3::valid_version(3, u32(h + 4))) return false;
    const auto bytes = u32(h + 8), keys = u32(h + 12);
    const auto resident = uint64_t(bytes) + uint64_t(u32(h + 24))*CollisionGeometry::native_group_size();
    const auto scratch = uint64_t(u32(h + 136))*4 + (uint64_t(u32(h + 20))+7)/8 + 8192;
    if (!keys || keys > 2*1024*1024 || sizeof h + keys > bytes ||
        resident + scratch + 2*keys + 65536 > budget) return false;
    if (u32(h + 4) == alc3::kSolidsVersion) {
        f.reset();
        auto image = std::make_unique<CollisionGeometry>();
        std::string error;
        if (!image->prepare_level_cooked(file, key, &error, nullptr, {}, 0, 0, 3, known.get(), &key)) return false;
        size_t brought = size_t(image->stats().bytes);
        for (const auto& mesh : image->shared_meshes()) if (mesh.use_count() == 1) brought += mesh->size;
        budget -= std::min(budget, brought + keys + 65536);
        geometry = std::move(image);
        return true;
    }
    const size_t capacity = size_t(resident) + alignof(std::max_align_t);
    auto data = std::make_unique<uint8_t[]>(capacity);
    std::memcpy(data.get(), h, sizeof h);
    for (size_t i = sizeof h; i < bytes;) {
        const auto n = std::min<size_t>(bytes - i, 64*1024);
        if (collision_read(data.get() + i, 1, n, f.get()) != n) return false;
        i += n;
    }
    if (std::fgetc(f.get()) != EOF || std::ferror(f.get())) return false;
    key.assign(data.get() + sizeof h, data.get() + sizeof h + keys);
    auto image = std::make_unique<CollisionGeometry>();
    std::string error;
    if (!image->prepare_level_cooked(file, key, &error, nullptr, std::move(data), bytes, capacity, 3))
        return false;
    budget -= capacity + keys + 65536;
    geometry = std::move(image);
    return true;
}

std::unique_ptr<CollisionGeometry> PrivateCollision::bind(Linker& lk, const LevelCollisionIdentity& id) {
    auto image = std::move(geometry);
    if (!image || key != id.key || !image->bind_level_cooked(lk, id.sources, nullptr)) return {};
    bound = true;
    return image;
}

bool CollisionGeometry::load_level_cooked(const std::string& path,Linker& lk,
        const std::vector<uint8_t>& key,const std::vector<std::string>& sources,std::string* error,unsigned format,
        CollisionMeshList* known) {
    return prepare_level_cooked(path,key,error,nullptr,{},0,0,format,known) && bind_level_cooked(lk,sources,error);
}

bool CollisionGeometry::prepare_level_cooked(const std::string& path,
        const std::vector<uint8_t>& key,std::string* error,LevelPrepareCost* cost,
        std::unique_ptr<uint8_t[]> image,size_t image_bytes,size_t image_capacity,unsigned format,CollisionMeshList* known,
        std::vector<uint8_t>* found_key) {
    const auto clock=engine_clock_us;
    const uint64_t begin=cost ? clock() : 0;
    if(cost)*cost={};
    clear();
    auto fail=[&](const char* why){clear();if(error)*error=std::string(format==3 ? "ALC3: " : "ALC1: ")+why;return false;};
    if (format != 1 && format != 3) return fail("unsupported format");
    std::unique_ptr<std::FILE,decltype(&std::fclose)> f(image ? nullptr : amr::vfs::open_stdio(path.c_str()),std::fclose);
    uint8_t h[header_size];
    if(!f && !image)return fail("file absent");
    // Many meshes are small: read the card in pieces of 64 kB all the same.
    if (f && format == 3) std::setvbuf(f.get(), nullptr, _IOFBF, 64 * 1024);
    if(image){if(image_bytes<header_size)return fail("image header");std::memcpy(h,image.get(),header_size);}
    if(!native_little() || (!image && collision_read(h,1,header_size,f.get())!=header_size) || std::memcmp(h,format==3 ? "ALC3" : "ALC1",4) ||
       (!alc3::valid_version(format, u32(h+4)) && !(format == 3 && alc3::old_solids(u32(h+4))))) return fail("header/version");
    if (format == 3 && (alc3::old_solids(u32(h+4)) || !found_key && alc3::key_wants_solids(key) != (u32(h+4) == alc3::kSolidsVersion))) {
        clear();
        if (error) *error = "ALC3: this collision was cooked as version " + std::to_string(u32(h+4)) +
            ", this program needs version " + (alc3::key_wants_solids(key) ? std::to_string(alc3::kSolidsVersion) : "3") +
            ": cook the chapter again";
        return false;
    }
    const bool terrain = u32(h+4) >= alc3::kTerrainVersion;  // or the solids, which say whether there is terrain
    const bool in_parts = format == 3 && u32(h+4) == alc3::kSolidsVersion;
    const uint32_t total=u32(h+8),nk=u32(h+12),nv=u32(h+16),nt=u32(h+20),ng=u32(h+24),nn=u32(h+28);
    const uint64_t expected=uint64_t(header_size)+nk+uint64_t(nv)*12+uint64_t(ng)*20+
        (format==3 ? uint64_t(u32(h+136))*sizeof(alc3::Mesh)+uint64_t(u32(h+140))*sizeof(alc3::Triangle)+
                     uint64_t(u32(h+148))*(sizeof(alc3::Instance)+4)+uint64_t(nn)*sizeof(alc3::Node)+uint64_t(nt)*3
                   : uint64_t(nt)*20+uint64_t(nn)*32);
    if (found_key && in_parts && nk <= 2 * 1024 * 1024) found_key->resize(nk);
    if((found_key ? found_key->size() : key.size())!=nk || !nk || nk%8 || total>256*1024*1024 ||
       (terrain ? total < expected + 4 : total != expected) ||
       (nt && (!nv || !ng || !nn)) || (!nt && (nv || nn || (!terrain && ng))))
        return fail("length/counts");
    if(!image && !in_parts && (std::fseek(f.get(),0,SEEK_END) || std::ftell(f.get())!=long(total) ||
       std::fseek(f.get(),header_size,SEEK_SET)))return fail("file size");
    if (image && in_parts && image_bytes != total) return fail("image capacity");
    size_t taken = header_size;
    const auto read = [&](void* to, size_t n) {
        if (n > size_t(total) - taken) return false;
        if (image) std::memcpy(to, image.get() + taken, n);
        else for (size_t at = 0; at < n;) {
            const size_t count = std::min(n - at, size_t(64 * 1024));
            if (collision_read(static_cast<uint8_t*>(to) + at, 1, count, f.get()) != count) return false;
            at += count;
        }
        taken += n;
        return true;
    };
    // Version 7: the key is compared and not kept, and the block holds the front of the file only.
    alc3::Front lead{};
    CacheHash front_hash;
    bool same_key = true;
    if (in_parts) {
        front_hash.update(h, 128);
        front_hash.update(h + 136, header_size - 136);
        std::vector<uint8_t> scratch;
        auto& bytes = found_key ? *found_key : scratch;
        bytes.resize(nk);
        if (!read(bytes.data(), nk)) return fail("truncated payload");
        front_hash.update(bytes.data(), nk);
        same_key = found_key ? alc3::key_wants_solids(bytes) : bytes == key;
        if (!read(&lead, sizeof lead)) return fail("truncated payload");
        if (lead.bytes > total || lead.bytes < uint64_t(header_size) + nk + sizeof lead + uint64_t(ng) * 20) return fail("length/counts");
    }
    // One allocation includes immutable disk arrays AND platform-sized fixed-up groups.
    const size_t held = in_parts ? lead.bytes - nk : total;
    const size_t native=(held+alignof(Group)-1)&~(alignof(Group)-1);
    if(image && !in_parts && (image_bytes!=total || image_capacity<native+size_t(ng)*sizeof(Group)))return fail("image capacity");
    uint8_t* b = nullptr;
    uint64_t integrity_done = 0;
    try {
        if(image && !in_parts)level_block_=std::move(image);else level_block_.reset(new uint8_t[native+size_t(ng)*sizeof(Group)]);
        b=level_block_.get();std::memcpy(b,h,header_size);
        if (in_parts) {
            for (int i = 0; i < 4; ++i) b[12 + i] = 0;
            std::memcpy(b + header_size, &lead, sizeof lead);
            const size_t at = header_size + sizeof lead;
            if (!read(b + at, held - at)) return fail("truncated payload");
            front_hash.update(b + header_size, held - header_size);
        } else if (!image_bytes && !read(b + header_size, total - header_size)) return fail("truncated payload");
        const uint64_t read_done=cost ? clock() : 0;
        if(cost)cost->read_allocate_us=read_done-begin;
        uint64_t saved;std::memcpy(&saved,b+128,8);
        if((in_parts ? front_hash.digest() : checksum(b,total))!=saved)return fail("payload hash");
        if(in_parts ? !same_key : std::memcmp(b+header_size,key.data(),nk)!=0)return fail("source/config/placed-input identity");
        integrity_done=cost ? clock() : 0;
        if(cost)cost->integrity_us=integrity_done-read_done;
        level_groups_=reinterpret_cast<Group*>(b+native);
        level_relocations_=held-size_t(ng)*20;
        for(size_t i=0;i<ng;++i) {
            const uint32_t flags=u32(b+level_relocations_+i*20+16);
            if (flags >> 16 || (flags & 255) > uint8_t(terrain ? CollisionSource::Terrain : CollisionSource::Synthetic) ||
                !Group::valid_policy(uint8_t(flags >> 8)))
                return fail("group reference/flags");
            if ((flags & 255) == uint8_t(CollisionSource::Terrain))
                stats_.terrain_bytes += 20 + sizeof(Group);
            new (level_groups_+i) Group{};
        }
        if(format==3 && !prepare_instanced_arrays(error, read, total - (in_parts ? lead.bytes : total), known)) {
            clear();
            return false;
        }
        if (in_parts && (taken != total || (f && std::fgetc(f.get()) != EOF))) return fail("file size");
    } catch (const std::bad_alloc&) {
        return fail("allocation failed");
    }
    size_t leaves=0;
    size_t at=header_size+nk;
    if(format==1) {
        level_vertices_=reinterpret_cast<const Vec3*>(b+at);at+=size_t(nv)*12;
        level_triangles_=reinterpret_cast<const Triangle*>(b+at);at+=size_t(nt)*16;
        level_order_=reinterpret_cast<const uint32_t*>(b+at);at+=size_t(nt)*4;
        level_nodes_=reinterpret_cast<const BvhNode*>(b+at);at+=size_t(nn)*32;
        for(size_t i=0;i<nv;++i) {const Vec3& v=level_vertices_[i];if(!std::isfinite(v.x)||!std::isfinite(v.y)||!std::isfinite(v.z))return fail("vertex nonfinite");}
        for(size_t i=0;i<nt;++i) {
            const Triangle& t=level_triangles_[i];
            if(t.v[0]>=nv || t.v[1]>=nv || t.v[2]>=nv || t.group>=ng || level_order_[i]>=nt)return fail("triangle/order index");
        }
        // Fixed stack; median trees have logarithmic depth. No per-triangle scratch.
        struct Frame{uint32_t index,end,begin,count;};Frame stack[64];size_t depth=0;
        if(nn)stack[depth++]={0,nn,0,nt};
        while(depth) {
            Frame f0=stack[--depth];if(f0.index>=f0.end)return fail("BVH range");
            const BvhNode& n=level_nodes_[f0.index];
            const float* bounds=reinterpret_cast<const float*>(&n);
            for(int k=0;k<6;++k)if(!std::isfinite(bounds[k]))return fail("BVH nonfinite");
            if(n.bmin.x>n.bmax.x || n.bmin.y>n.bmax.y || n.bmin.z>n.bmax.z)return fail("BVH bounds");
            if(n.count) {
                if(n.count>6 || f0.index+1!=f0.end || n.start!=f0.begin || n.count!=f0.count)return fail("BVH leaf");++leaves;
            } else {
                if(n.start<=f0.index+1 || n.start>=f0.end || f0.count<=6 || depth+2>64)return fail("BVH child/depth");
                uint32_t left=f0.count/2;
                stack[depth++]={n.start,f0.end,f0.begin+left,f0.count-left};stack[depth++]={f0.index+1,n.start,f0.begin,left};
            }
        }
    }
    std::memcpy(&bmin_,b+32,12);std::memcpy(&bmax_,b+44,12);at=56;
    const float* bounds=reinterpret_cast<const float*>(b+32);
    for(int k=0;k<6;++k)if(!std::isfinite(bounds[k]))return fail("world bounds nonfinite");
    if(bmin_.x>bmax_.x || bmin_.y>bmax_.y || bmin_.z>bmax_.z)return fail("world bounds inverted");
    if(format==1 && nn) {
        const BvhNode& root=level_nodes_[0];
        if(bmin_.x!=root.bmin.x || bmin_.y!=root.bmin.y || bmin_.z!=root.bmin.z ||
           bmax_.x!=root.bmax.x || bmax_.y!=root.bmax.y || bmax_.z!=root.bmax.z)
            return fail("world/root bounds mismatch");
    }
#define READ(n) stats_.n=u32(b+at);at+=4;
    COUNTERS(READ)
#undef READ
    stats_.levels=1;stats_.vertices=nv;stats_.triangles=nt+stats_.terrain_triangles;stats_.groups=ng;stats_.bvh_nodes=nn;
    if(format==1)stats_.bvh_leaves=leaves;
    stats_.vertex_bytes=size_t(nv)*12;stats_.triangle_bytes=format==3 ? size_t(u32(h+140))*sizeof(alc3::Triangle) : size_t(nt)*16;
    stats_.order_bytes=size_t(nt)*(format==3 ? 3 : 4);
    stats_.bvh_bytes=size_t(nn)*(format==3 ? sizeof(alc3::Node) : 32);stats_.group_bytes=size_t(ng)*(20+sizeof(Group));stats_.bytes=native+size_t(ng)*sizeof(Group)+(format==3 ? sizeof(alc3::View) : 0);
    if(cost)cost->validate_us=clock()-integrity_done;
    if(error)error->clear();return true;
}

bool CollisionGeometry::bind_level_cooked(Linker& lk,
        const std::vector<std::string>& sources,std::string* error, BindCursor* cursor, uint64_t deadline) {
    BindCursor local;
    auto& progress = cursor ? *cursor : local;
    if (progress.done) return true;
    auto fail=[&](){
        if(error)*error=instanced_ ? "ALC3: group reference/flags" : "ALC1: group reference/flags";
        clear();return false;
    };
    if(!level_block_) return fail();
    // Resolve each source once, not for every group reference.
    auto& packages = progress.packages;
    if (packages.empty()) for(const auto& name:sources) {
        const Package* found=nullptr;
        for(const auto& p:lk.packages()) if(p->name()==name){found=p.get();break;}
        packages.push_back(found);
    }
    const uint8_t* b=level_block_.get();
    auto& i = progress.group;
    bool valid=true;
    auto resolve=[&](const uint8_t* p)->Object* {
        uint32_t source=u32(p),ex=u32(p+4);
        if(source==UINT32_MAX && !ex)return nullptr;
        if(source>=packages.size() || !packages[source] || ex>=packages[source]->exports().size()) {
            valid=false;return nullptr;
        }
        Object* o=lk.resolve(packages[source],int32_t(ex)+1);if(!o)valid=false;return o;
    };
    const size_t start = i;
    for (; i < stats_.groups; ++i) {
        if (deadline && i != start && i % 16 == 0 && step_watch.mark("groups") >= deadline) return true;
        const size_t at = level_relocations_ + i * 20;
        Group g;g.actor=resolve(b+at);g.component=resolve(b+at+8);
        if(!valid)return fail();
        if (lk.profile() == GameProfile::MirrorsEdge && g.component &&
            (g.component->flags & RF_ArchetypeObject)) {
            auto* instance = me_inherited_mesh(g.actor);
            if (!instance || instance->archetype != g.component) return fail();
            g.component = instance;
        }
        uint32_t flags=u32(b+at+16);g.source=uint8_t(flags);g.blocks=uint8_t(flags>>8);
        bind_group_properties(g);
        level_groups_[i]=g;
    }
    if (deadline && i != start && step_watch.mark("groups") >= deadline) return true;
    if (!bind_instanced_movers(progress.instance, deadline)) return true;
    wear_present_meshes(lk);
    read_actor_order(lk);
    index_components();
    progress.done = true;
    if(error)error->clear();return true;
}

bool CollisionGeometry::same_triangles(const CollisionGeometry& other,std::string* error) const {
    if (instanced_ || other.instanced_) {
        const auto& packed = instanced_ ? *this : other;
        const auto& flat = instanced_ ? other : *this;
        if (flat.instanced_ || packed.instanced_->mesh_triangles != flat.triangle_count()) {
            if (error) *error = "ALC3: expected matching flat reference";
            return false;
        }
        const auto& view = *packed.instanced_;
        for (uint32_t j = 0; j < view.instance_count; ++j) {
            const auto& in = view.instances[j];
            const auto& mesh = view.meshes[in.mesh()];
            const auto& part = view.parts[in.mesh()];
            for (uint32_t i = 0; i < mesh.triangles; ++i) {
                const auto& tri = part.triangles[i];
                const uint32_t id = in.first_id + tri.ordinal;
                const Group& a = packed.group_data()[in.groups[tri.source]];
                const Group& b = flat.group_data()[flat.triangle_data()[id].group];
                Vec3 corners[3], want[3];
                for (int c = 0; c < 3; ++c) {
                    corners[c] = in.world(part.vertices[tri.vertex[c]]);
                    if (!alc3::encloses(in.box, {corners[c], corners[c]})) {
                        if (error) *error = "ALC3: instance box does not contain triangle corner";
                        return false;
                    }
                }
                flat.triangle_vertices(id, want);
                const uint32_t rank = alc3::rank_at(view.rank, in.first_id + i);
                if (std::memcmp(corners, want, sizeof want) || flat.order_data()[rank] != id ||
                    a.actor != b.actor || a.component != b.component || a.source != b.source ||
                    a.blocks != b.blocks || a.actor_collision != b.actor_collision ||
                    a.component_collision != b.component_collision) {
                    if (error) *error = "ALC3: corner, rank or group roundtrip";
                    return false;
                }
            }
        }
        if (packed.has_terrain_section()) {
            uint64_t stored, computed;
            bool contained;
            if (!packed.instanced_corner_hash(stored, computed, contained, error)) return false;
            if (!contained || stored != computed) {
                if (error) *error = "ALC3: terrain corner roundtrip";
                return false;
            }
        }
        if (error) error->clear();
        return true;
    }

    if(stats_.vertices!=other.stats_.vertices || stats_.groups!=other.stats_.groups ||
       (stats_.vertices && std::memcmp(vertex_data(),other.vertex_data(),stats_.vertices*12)) ||
       std::memcmp(&bmin_,&other.bmin_,12) || std::memcmp(&bmax_,&other.bmax_,12)) {
        if(error)*error="vertices/groups/bounds";return false;
    }
    if(triangle_count()!=other.triangle_count()){if(error)*error="triangle count";return false;}
    for(size_t i=0;i<triangle_count();++i) {
        Vec3 a[3],b[3];triangle_vertices(i,a);other.triangle_vertices(i,b);
        if(std::memcmp(a,b,sizeof a)){if(error)*error="triangle corners";return false;}
        const Group& ga=group_data()[triangle_data()[i].group];
        const Group& gb=other.group_data()[other.triangle_data()[i].group];
        if(ga.actor!=gb.actor || ga.component!=gb.component || ga.source!=gb.source || ga.blocks!=gb.blocks ||
           ga.actor_collision!=gb.actor_collision || ga.component_collision!=gb.component_collision){if(error)*error="group bindings";return false;}
    }
    if(stats_.bvh_nodes!=other.stats_.bvh_nodes ||
       (triangle_count() && std::memcmp(order_data(),other.order_data(),triangle_count()*4)) ||
       (stats_.bvh_nodes && std::memcmp(node_data(),other.node_data(),stats_.bvh_nodes*32))){if(error)*error="BVH/order";return false;}
    if(error)error->clear();return true;
}

bool LevelCollisionWorld::add(Linker& lk,const std::string& name,std::string* error,
                              const std::string* next_startup_level) {
    if(level(name)){if(error)error->clear();return true;}
    const uint64_t start=wall_us();
    std::string why,path;
    LevelCollisionIdentity id;
    const bool identity=level_collision_identity(lk,name,coalesced,&id,&why,&source_hashes_,format,hash_pipeline);
    const uint64_t identity_end=wall_us();
    const auto& c=id.cost;
    char details[640];
    std::snprintf(details,sizeof details,"collision identity detail %s package_files=%llu package_bytes=%llu package_hits=%llu package_io_us=%llu package_sha_us=%llu config_files=%llu config_bytes=%llu config_io_us=%llu config_sha_us=%llu traversal_us=%llu key_us=%llu receipt_hits=%llu wall_us=%llu graph_objects=%llu graph_classes=%llu pipeline_bytes=%llu pipeline_overlap_us=%llu",
        name.c_str(), (unsigned long long)c.package_files, (unsigned long long)c.package_bytes,
        (unsigned long long)c.package_hits, (unsigned long long)c.package_io_us, (unsigned long long)c.package_sha_us,
        (unsigned long long)c.config_files, (unsigned long long)c.config_bytes,
        (unsigned long long)c.config_io_us, (unsigned long long)c.config_sha_us,
        (unsigned long long)c.traversal_us, (unsigned long long)c.key_us, (unsigned long long)c.receipt_hits,
        (unsigned long long)(identity_end-start), (unsigned long long)c.graph_objects,
        (unsigned long long)c.graph_classes, (unsigned long long)c.pipeline_bytes,
        (unsigned long long)c.pipeline_overlap_us);
    message(details);
    CollisionGeometry::LevelPrepareCost cost;
    auto prepare_details=[&](const CollisionGeometry::LevelPrepareCost& p){
        char line[384];
        std::snprintf(line,sizeof line,"collision prepare detail %s read_alloc_us=%llu integrity_us=%llu validate_us=%llu image_alloc_us=%llu image_read_us=%llu image_bytes=%llu image_reads=%llu",
            name.c_str(), (unsigned long long)p.read_allocate_us, (unsigned long long)p.integrity_us,
            (unsigned long long)p.validate_us, (unsigned long long)p.image_alloc_us,
            (unsigned long long)p.image_read_us, (unsigned long long)p.image_bytes,
            (unsigned long long)p.image_reads);
        message(line);
    };
    if(async_loader && (require_async || async_loader->contains(name))) {
        if (!identity) { if(error)*error=why; return false; }
        auto ready=async_loader->take(name);
        if(!ready.geometry) {if(error)*error=ready.error;return false;}
        // The catalog tells the worker what to prepare, not what the game is
        // allowed to adopt. Rebuild the exact placed-input and source key on the
        // owner even for a successfully decoded, SHA-named worker payload.
        if (ready.key!=id.key || ready.sources!=id.sources) {
            if (error) *error="async collision source/config/placed-input identity: "+name;
            return false;
        }
        // Taking this image frees the worker's one slot. Prepare the next
        // startup image while the owner binds and adopts this one in order.
        if (next_startup_level) async_loader->prefetch(*next_startup_level);
        if (activation_timing) activation_timing->collision_wait += ready.wait_us;
        const uint64_t binding=wall_us();
        if (format == 3 && ready.geometry->has_terrain_section() != level_has_terrain(lk, name)) {
            if (error) *error = "ALC3 level " + name + ": terrain cache must be recooked";
            return false;
        }
        if(!ready.geometry->bind_level_cooked(lk,ready.sources,error))return false;
        const uint64_t bound=wall_us();
        if (verify_corners && format == 3) {
            char hashes[96];
            std::snprintf(hashes,sizeof hashes,"stored=%016llx computed=%016llx",
                (unsigned long long)ready.stored_corners,(unsigned long long)ready.computed_corners);
            message("collision corner hash " + name + " " + hashes);
            if (ready.stored_corners != ready.computed_corners || !ready.contains_corners) {
                if (error) *error = "ALC3 level " + name +
                    (ready.stored_corners != ready.computed_corners ? ": corner hash mismatch" :
                        ": instance box does not contain triangle corner");
                return false;
            }
        }
        if (lk.profile() == GameProfile::MirrorsEdge && !ready.geometry->require_solids(name, error)) return false;
        ready.geometry->bind_moving_brushes(lk, name);
        if(!adopt(name,std::move(ready.geometry))) {if(error)*error="async collision adopt failed";return false;}
        const uint64_t end=wall_us();
        if (activation_timing) activation_timing->collision_adopt += end-binding;
        message("collision timeline " + name + " request_us=" + std::to_string(ready.request_us) + " start_us=" + std::to_string(ready.start_us) + " finish_us=" + std::to_string(ready.finish_us) + " take_us=" + std::to_string(ready.take_us) + " idle_us=" + std::to_string(ready.idle_us) + " overlap_us=" + std::to_string(ready.overlap_us) + " busy_declines=" + std::to_string(ready.busy_declines));
        char line[512];
        std::snprintf(line,sizeof line,"collision level %s: cooked triangles %llu resident %llu identity %.3f ms prepare %.3f ms commit %.3f ms async worker %.3f ms readiness_barrier %.3f ms",
            name.c_str(),(unsigned long long)levels_.back().geometry->triangle_count(),
            (unsigned long long)stats_.bytes,double(identity_end-start)/1000.,double(ready.prepare_us+bound-binding)/1000.,
            double(end-bound)/1000.,double(ready.prepare_us)/1000.,double(ready.wait_us)/1000.);
        prepare_details(ready.cost);
        message(line);if(error)error->clear();return true;
    }
    if (async_loader && next_startup_level) async_loader->prefetch(*next_startup_level);
    auto geometry=std::make_unique<CollisionGeometry>();bool loaded=false;
    if(identity && cook_dir.empty() && !cache_disabled && !cache_dir.empty()) {
        path=cache_dir+"/"+name+"-"+id.digest+".alc";
        if (bundle_config().enabled) {
            struct stat st{};
            BundleImage image;
            if (stat(path.c_str(), &st) || !bundle_load('c', name, uint64_t(st.st_size), &image, &why)) {
                if (error) *error = "collision bundle REQUIRED: " + why;
                return false;
            }
            loaded = geometry->prepare_level_cooked(path, id.key, &why, &cost,
                std::move(image.data), image.size, image.capacity, format) &&
                geometry->bind_level_cooked(lk, id.sources, &why);
            if (!loaded) { if (error) *error = why; return false; }
        } else {
            loaded=geometry->prepare_level_cooked(path,id.key,&why,&cost,nullptr,0,0,format) &&
                geometry->bind_level_cooked(lk,id.sources,&why);
        }
    }
    if (!loaded && cook_dir.empty() && bundle_config().enabled) {
        if (error) *error = "collision bundle REQUIRED: " + why;
        return false;
    }
    if (!loaded && format == 3) {
        if (cook_dir.empty() || !identity) {
            if (error) *error = "ALC3 level " + name + ": " +
                (why.empty() ? "offline cache required" : why);
            return false;
        }
        path = cook_dir + "/" + name + "-" + id.digest + ".alc";
        const std::string partial = path + ".part";
        CollisionGeometry reference;
        if (!reference.cook_level_instanced(partial,lk,name,id.key,id.sources,error) ||
            !geometry->load_level_cooked(partial,lk,id.key,id.sources,error,format) ||
            !reference.same_triangles(*geometry,error)) {
            std::remove(partial.c_str());
            return false;
        }
        if (std::rename(partial.c_str(), path.c_str())) {
            std::remove(partial.c_str());
            if (error) *error = "ALC3: cannot publish " + path;
            return false;
        }
    } else {
        if(!loaded) {
            ++fallbacks_;
            message("COLLISION FALLBACK level "+name+": "+(why.empty()?"cache disabled/absent":why)+"; offline per-level cache REQUIRED");
            if(!geometry->build_level(lk,name,error))return false;
        }
        if(!cook_dir.empty()) {
            if(!identity){if(error)*error=why;return false;}
            path=cook_dir+"/"+name+"-"+id.digest+".alc";
            CollisionGeometry check;
            if(!geometry->save_level_cooked(path,lk,id.key,id.sources,error) ||
               !check.load_level_cooked(path,lk,id.key,id.sources,error) ||
               !geometry->same_triangles(check,error))return false;
        }
    }
    if (format == 3 && geometry->has_terrain_section() != level_has_terrain(lk, name)) {
        if (error) *error = "ALC3 level " + name + ": terrain cache must be recooked";
        return false;
    }
    if (verify_corners && format == 3 && !check_corners(name, *geometry, error)) return false;
    if (lk.profile() == GameProfile::MirrorsEdge && !geometry->require_solids(name, error)) return false;
    const uint64_t prepared=wall_us();
    if (loaded || format == 3) geometry->bind_moving_brushes(lk, name);
    if(!adopt(name,std::move(geometry))){if(error)*error="resident triangle index overflow";return false;}
    const uint64_t end=wall_us();
    prepare_details(cost);
    char line[1024];
    std::snprintf(line,sizeof line,"collision level %s: %s triangles %llu resident %llu identity %.3f ms prepare %.3f ms commit %.3f ms file %s",
        name.c_str(),loaded?"cooked":format==3?"cooked and verified":"FALLBACK",(unsigned long long)levels_.back().geometry->triangle_count(),
        (unsigned long long)stats_.bytes,double(identity_end-start)/1000.,double(prepared-identity_end)/1000.,double(end-prepared)/1000.,path.c_str());
    message(line);
    if(error)error->clear();return true;
}
bool LevelCollisionWorld::check_corners(const std::string& name, const CollisionGeometry& geometry,
                                        std::string* error) const {
    uint64_t stored, computed;
    bool contains_corners;
    if (!geometry.instanced_corner_hash(stored, computed, contains_corners, error)) return false;
    char hashes[96];
    std::snprintf(hashes, sizeof hashes, "stored=%016llx computed=%016llx",
                  (unsigned long long)stored, (unsigned long long)computed);
    message("collision corner hash " + name + " " + hashes);
    if (stored != computed || !contains_corners) {
        if (error) *error = "ALC3 level " + name +
            (stored != computed ? ": corner hash mismatch" : ": instance box does not contain triangle corner");
        return false;
    }
    return true;
}
void LevelCollisionWorld::message(const std::string& s) const {
    if(log)log(s);else std::fprintf(stdout,"%s\n",s.c_str());
}
bool LevelCollisionWorld::adopt(const std::string& name,std::unique_ptr<CollisionGeometry> geometry) {
    if(!geometry || level(name) || geometry->triangle_count()>size_t(INT32_MAX)-stats_.triangles)return false;
    levels_.push_back({name,std::move(geometry)});update_stats();return true;
}
void LevelCollisionWorld::forget_objects(const ObjectSet& removed) {
    for (auto& level : levels_) level.geometry->remove_objects(removed);
    update_stats();
}

void LevelCollisionWorld::drop(const std::string& name) {
    levels_.erase(std::remove_if(levels_.begin(),levels_.end(),[&](const Entry& e){return e.name==name;}),levels_.end());update_stats();
}
const CollisionGeometry* LevelCollisionWorld::level(const std::string& name) const {
    for(const auto& e:levels_)if(e.name==name)return e.geometry.get();return nullptr;
}
bool LevelCollisionWorld::may_meet(const Vec3& start, const Vec3& end, uint8_t wanted, uint8_t (*marks)(const Object*)) {
    if (marked_by_ != marks) {
        marked_.clear();
        std::vector<CollisionGeometry::MarkedGeometry> found;
        for (size_t i = 0; i < levels_.size(); ++i) {
            found.clear();
            levels_[i].geometry->marked_geometry(marks, found);
            for (const auto& at : found) marked_.push_back({uint32_t(i), at});
        }
        marked_by_ = marks;
    }
    for (const auto& m : marked_)
        if ((m.at.marks & wanted) && levels_[m.level].geometry->line_near(m.at, start, end)) return true;
    return false;
}
void LevelCollisionWorld::clear_windows() {
    marked_.clear();
    marked_by_ = nullptr;
    ray_hints_.fill({});
    light_hints_.fill({});
    for (auto& level : levels_) level.geometry->clear_sweep_cache();
    windows_.clear();
    wide_windows_.clear();
    projections_.reset();
    next_window_ = next_wide_window_ = 0;
}
void LevelCollisionWorld::update_stats() {
    clear_windows();
    all_instanced_ = !levels_.empty() && std::all_of(levels_.begin(), levels_.end(),
        [](const Entry& entry) { return entry.geometry->is_instanced(); });
    all_solids_ = all_instanced_ && std::all_of(levels_.begin(), levels_.end(),
        [](const Entry& entry) { return entry.geometry->has_solids(); });
    // The BSP box and triangle count belong to the immutable level image.
    // Keep activation order and count even the levels without a tree in the
    // global triangle numbering. Rebuild on adoption, removal and detach.
    size_t* next = &first_tree_;
    size_t base = 0;
    stats_ = {};
    for (size_t i = 0; i < levels_.size(); ++i) {
        auto& e = levels_[i];
        const auto& s = e.geometry->stats();
        if (!all_solids_ || e.geometry->instanced_->solids->leaves) {
            *next = i;
            next = &e.next_tree;
            e.triangle_base = base;
        }
        base += e.geometry->triangle_count();
#define SUM(n) stats_.n+=s.n;
    COUNTERS(SUM) STORAGE(SUM)
#undef SUM
    }
    *next = levels_.size();
    stats_.levels=levels_.size();
    stats_.bytes+=*meshes->held();
}
const LevelCollisionWorld::TraceWindow* LevelCollisionWorld::nearby(
    const Vec3& start, const Vec3& delta, const Vec3& extent) const {
    // Limit this shortcut to short, finite queries. The window contains
    // every overlapping static instance in TLAS order, independent of
    // sidedness, trace flags and the current actor/component state.
    // Use the unrounded requested motion, as in the actual contact kernel.
    // Two units of padding exceed the accumulated float error in this range.
    constexpr Vec3 near{128.f, 128.f, 224.f}, far{256.f, 256.f, 224.f};
    constexpr float limit = 1048576.f;
    const Vec3 reach{std::abs(delta.x) + extent.x, std::abs(delta.y) + extent.y,
                     std::abs(delta.z) + extent.z};
    const bool wide = !(reach.x <= near.x - 2 && reach.y <= near.y - 2);
    // A wide window pays only with room to move on. Longer casts go without.
    const float most = wide ? wide_window_slow ? 0.f : 224.f : near.x - 2;
    if (!(std::abs(start.x) <= limit && std::abs(start.y) <= limit && std::abs(start.z) <= limit &&
          extent.x >= 0.f && extent.y >= 0.f && extent.z >= 0.f &&
          reach.x <= most && reach.y <= most && reach.z <= near.z - 2)) return nullptr;
    const Vec3 span = wide ? far : near;
    auto& windows = wide ? wide_windows_ : windows_;
    auto& next = wide ? next_wide_window_ : next_window_;
    for (const auto& win : windows) {
        if (std::abs(start.x - win.center.x) + reach.x <= span.x - 2 &&
            std::abs(start.y - win.center.y) + reach.y <= span.y - 2 &&
            std::abs(start.z - win.center.z) + reach.z <= span.z - 2)
            return win.complete ? &win : nullptr;
    }
    const size_t capacity = wide ? 8 : 24;
    if (windows.empty()) windows.reserve(capacity);
    if (windows.size() < capacity) windows.emplace_back();
    auto& win = windows[next];
    next = (next + 1) % capacity;
    win.center = start;
    win.complete = false;
    win.used = 0;
    win.clip.leaves.clear();
    win.clip.center = start;
    win.clip.span = span;
    size_t cursor = 0;
    uint32_t base = 0;
    for (size_t i = 0; i < levels_.size(); ++i) {
        const auto& g = *levels_[i].geometry;
        bool visit;
        size_t count;
        if (!g.nearby_instances(start, span, win.indices.data() + cursor,
                                win.indices.size() - cursor, count, visit)) return nullptr;
        if (visit) {
            if (win.used == win.ranges.size()) return nullptr;
            win.ranges[win.used++] = {uint32_t(i), base, uint32_t(cursor), uint32_t(count)};
            cursor += count;
        }
        base += uint32_t(g.triangle_count());
    }
    win.clip.slots.assign(cursor, {});
    win.complete = true;
    return &win;
}

bool LevelCollisionWorld::component_sweeps() const {
    return all_solids_;
}

size_t LevelCollisionWorld::first_in_octree(const std::vector<CollisionHit>& hits, const Vec3& a, const Vec3& b,
                                            const Vec3& extent) const {
    std::vector<OctreeThing> things;
    for (const auto& hit : hits) {
        // One that no level knows by its placement went in last.
        const Vec3& p = hit.location;
        OctreeThing thing{{p.x - extent.x, p.y - extent.y, p.z - extent.z}, {p.x + extent.x, p.y + extent.y, p.z + extent.z}, UINT64_MAX, true};
        for (size_t i = 0; i < levels_.size(); ++i)
            if (levels_[i].geometry->octree_thing(hit.component, &thing)) {
                thing.order |= uint64_t(i) << 32;
                break;
            }
        things.push_back(thing);
    }
    return amr::first_in_octree(things, a, b, extent, [&](const Vec3& lo, const Vec3& hi, size_t enough) {
        size_t count = 0;
        for (const auto& level : levels_)
            if ((count += level.geometry->count_touching(lo, hi, enough - count)) >= enough) break;
        return count;
    });
}

// UWorld::MultiLineCheck 0x00c10f70: the BSP of all levels first. What it leaves of the line, and five units, is what the
// other things are asked. The times of both are those of the whole line.
CollisionHit LevelCollisionWorld::first_contact(const Vec3& a, const Vec3& b, const Vec3& extent, const Object* only, float min_z,
                                                bool cull, SweepContact contact, const LineTraceQuery& query) const {
    auto part = query;
    part.part = LineTraceQuery::Part::Bsp;
    auto bsp = trace(a, b, extent, only, min_z, cull, contact, nullptr, &part);
    Vec3 end = b;
    float rest = 1.f;
    if (bsp.hit) {
        me_trace::component_contact(bsp, a, b, extent);
        if (query.first_found) {  // 0x00c11330
            bsp.component_time = true;
            return bsp;
        }
        rest = rest_of_line(a, bsp);
        end = {a.x + (b.x - a.x) * rest, a.y + (b.y - a.y) * rest, a.z + (b.z - a.z) * rest};
    }
    CollisionHit first;
    if (double(rest) > 1e-8) {
        part.part = LineTraceQuery::Part::Things;
        std::vector<CollisionHit> hits;
        if (query.first_found) part.hits = &hits;
        first = trace(a, end, extent, only, min_z, cull, contact, nullptr, &part);
        if (hits.size() > 1) first = hits[first_in_octree(hits, a, end, extent)];
        if (first.hit) {
            me_trace::component_contact(first, a, end, extent);
            first.time *= rest;
        }
    }
    if (bsp.hit && (!first.hit || bsp.time < first.time)) first = bsp;
    first.component_time = first.hit;
    return first;
}

CollisionHit LevelCollisionWorld::trace(const Vec3& a,const Vec3& b,const Vec3& extent,
                                        const Object* only,float min_z,bool cull,
                                        SweepContact contact, const Vec3* requested_delta,
                                        const LineTraceQuery* query) const {
    const auto part = query ? query->part : LineTraceQuery::Part::All;
    if (query && query->past_end && part == LineTraceQuery::Part::All && !query->hits && min_z <= -2.f && component_sweeps() &&
        (a.x != b.x || a.y != b.y || a.z != b.z))
        return first_contact(a, b, extent, only, min_z, cull, contact, *query);
    AMR_COUNT_WORK(++(extent.x || extent.y || extent.z ? n->boxes : n->rays)[int(contact)]);
    perf::RootZone<perf::RootCollision> root;
    perf::Zone zone(perf::kCollision);
    CollisionHit best;
    const Vec3 line{b.x-a.x, b.y-a.y, b.z-a.z};
    // A component pulls back by the same amount in every level of this part.
    // The part after a BSP hit gets its own, possibly shorter, line.
    std::optional<ComponentTimes> times;
    if (part != LineTraceQuery::Part::All) times.emplace(line, !extent.x && !extent.y && !extent.z);
    const auto time_of = [&](const CollisionHit& h) {
        return times ? times->of(h.time, h.source) : h.time;
    };
    auto visit = [&](const CollisionGeometry& geometry, size_t base, const uint32_t* list, size_t count) {
        const auto hit = geometry.trace_level(a, b, extent, only, min_z, cull, contact, requested_delta,
                                              query, list, count, list ? projections_.get() : nullptr,
                                              times && !requested_delta ? &*times : nullptr);
        if (hit.hit && (!best.hit || time_of(hit) < time_of(best))) {
            best = hit;
            if (best.triangle >= 0) best.triangle += int32_t(base);
        }
    };
    const bool ray = std::fabs(extent.x) + std::fabs(extent.y) + std::fabs(extent.z) < 1e-6f;
    if (part == LineTraceQuery::Part::Bsp && !check_parts_slow && !only && (ray ? !ray_triangles : contact != SweepContact::Clearance)) {
        // Only the trees answer (query_instanced), and few levels have theirs near. The margin is that of bsp_box or more.
        const float more = 1.f + .1f * std::sqrt(line.x * line.x + line.y * line.y + line.z * line.z);
        const Vec3 reach{extent.x + more, extent.y + more, extent.z + more};
        const Vec3 lo{std::min(a.x, b.x) - reach.x, std::min(a.y, b.y) - reach.y, std::min(a.z, b.z) - reach.z};
        const Vec3 hi{std::max(a.x, b.x) + reach.x, std::max(a.y, b.y) + reach.y, std::max(a.z, b.z) + reach.z};
        for (size_t i = first_tree_; i < levels_.size(); i = levels_[i].next_tree) {
            const auto& e = levels_[i];
            if (e.geometry->near_tree(lo, hi)) visit(*e.geometry, e.triangle_base, nullptr, 0);
        }
        return best;
    }
    // A check that takes the first found (first_contact) collects one contact of each thing and orders them itself.
    if (all_instanced_ && !visiting_window_ && !only && !(query && query->hits && (!query->first_found || check_parts_slow))) {
        const Vec3 d = requested_delta ? *requested_delta : Vec3{b.x-a.x, b.y-a.y, b.z-a.z};
        if (const auto* win = nearby(a, d, extent)) {
            // A live actor filter may perform another trace.
            struct Guard {
                bool& busy;
                ~Guard() { busy = false; }
            } guard{visiting_window_};
            visiting_window_ = true;
            if (!projections_) projections_ = std::make_unique<alc3::ProjectionCache>();
            for (size_t i = 0; i < win->used; ++i) {
                const auto& r = win->ranges[i];
                projections_->level = r.level;
                projections_->clip = window_slow ? nullptr : &win->clip;
                projections_->first_instance = r.first;
                visit(*levels_[r.level].geometry, r.base, win->indices.data() + r.first, r.count);
            }
            projections_->clip = nullptr;
#ifndef __vita__
            static const bool check = std::getenv("ME_CHECK_WINDOWS") != nullptr;
            if (check && !window_slow) {
                struct Audit {
                    unsigned long long casts = 0, differences = 0;
                    ~Audit() {
                        std::fprintf(stderr, "ME_CHECK_WINDOWS casts=%llu differences=%llu\n", casts, differences);
                    }
                };
                static thread_local Audit audit;
                ++audit.casts;
                // The guard forces full traversal, including levels absent from the window.
                std::vector<CollisionHit> all;
                LineTraceQuery again = query ? *query : LineTraceQuery{};
                if (again.hits) again.hits = &all;
                const auto ref = trace(a,b,extent,only,min_z,cull,contact,requested_delta,query ? &again : nullptr);
                if (again.hits) {
                    const auto& got = *query->hits;
                    bool same = all.size() == got.size();
                    for (size_t i = 0; same && i < all.size(); ++i)
                        same = all[i].component == got[i].component && all[i].time == got[i].time && all[i].source == got[i].source &&
                               !std::memcmp(&all[i].normal, &got[i].normal, sizeof(Vec3));
                    if (!same) throw std::logic_error("clipped collision window changed the contacts that were found");
                }
                if (ref.hit != best.hit || ref.triangle != best.triangle || ref.mesh_triangle != best.mesh_triangle ||
                    ref.actor != best.actor || ref.component != best.component || ref.source != best.source ||
                    ref.time != best.time || ref.depth != best.depth ||
                    std::memcmp(&ref.location,&best.location,sizeof(Vec3)) ||
                    std::memcmp(&ref.normal,&best.normal,sizeof(Vec3))) {
                    ++audit.differences;
                    throw std::logic_error("clipped collision window changed contact");
                }
            }
#endif
            return best;
        }
    }
    size_t base = 0;
    for (const auto& e : levels_) {
        visit(*e.geometry, base, nullptr, 0);
        base += e.geometry->triangle_count();
    }
    return best;
}
bool LevelCollisionWorld::replace_static_mesh(Linker& lk, Object* component) {
    if (!component || !component->package) return false;
    clear_windows();
    for (auto& entry : levels_) {
        if (entry.name == component->package->name())
            return entry.geometry->replace_static_mesh(lk, component);
    }
    return true; // The level has no baked collider to replace.
}

bool LevelCollisionWorld::wear_mesh(Object* component) {
    if (!component || !component->package) return true;
    clear_windows();
    for (auto& entry : levels_)
        if (entry.name == component->package->name()) return entry.geometry->wear_mesh(component);
    return true;
}

bool LevelCollisionWorld::component_box(const Object* component, Vec3* low, Vec3* high) const {
    for (const auto& e : levels_)
        if (e.geometry->component_box(component, low, high)) return true;
    return false;
}
bool LevelCollisionWorld::overlaps_component(const Object* component, const Vec3& at, const Vec3& extent) const {
    for (const auto& e : levels_)
        if (e.geometry->overlaps_component(component, at, extent)) return true;
    return false;
}
bool LevelCollisionWorld::point_check(const Vec3& at,const Vec3& extent,CollisionHit* out,bool complex,
                                      const CollisionActorFilter* filter) const {
    AMR_COUNT_WORK(++n->overlaps);
    if(out)*out={};size_t base=0;
    for(const auto& e:levels_) {
        CollisionHit hit;
        if(e.geometry->point_check(at,extent,out ? &hit : nullptr,complex,filter)){if(hit.triangle>=0)hit.triangle+=int32_t(base);if(out)*out=hit;return true;}
        base+=e.geometry->triangle_count();
    }return false;
}
bool LevelCollisionWorld::sweep_cylinder(const Vec3& a,const Vec3& b,float r,float h,SweepHit* out,
                                         const Vec3* requested_delta, const LineTraceQuery* query) {
    r = movement_sweep_radius(r, query);
    const auto hit = trace(a, b, {r, r, h}, nullptr, -2.f, true, SweepContact::Blocking,
                           requested_delta, query);
    sweep_hit(hit, out);
    return hit.hit;
}
bool LevelCollisionWorld::ray_blocked(const Vec3& a, const Vec3& b, const LineTraceQuery* query,
                                       const Object* caller, RayPurpose purpose, const Object* target) {
    auto nearest = [&] { return CollisionWorld::ray_blocked(a,b,query,caller,purpose,target); };
    if (anyray_slow || !all_instanced_ || (query && query->hits)) return nearest();
    AMR_COUNT_WORK(++n->sights);
    perf::RootZone<perf::RootCollision> root;
    perf::Zone zone(perf::kCollision);
    const Vec3 d{b.x-a.x,b.y-a.y,b.z-a.z};
    const uintptr_t key = reinterpret_cast<uintptr_t>(caller);
    const size_t place = (key >> 5) ^ (unsigned(purpose)*19u);
    auto& kept = purpose == RayPurpose::Light ? light_hints_[place % light_hints_.size()] : ray_hints_[place % ray_hints_.size()];
    // A callback may run another query. Copy the hint and re-test the
    // current geometry and filters before using it. No owning pointers.
    const auto hint = kept;
    bool hinted = false;
    auto cast = [&]() -> CollisionHit {
        if (hint.key == key && hint.purpose == purpose && hint.level < levels_.size()) {
            const auto& g = *levels_[hint.level].geometry;
            if (hint.instance < g.instanced_->instance_count &&
                (g.instanced_mover_mask_.empty() || !g.instanced_mover_mask_[hint.instance])) {
                const auto hit = g.query_instanced(a,d,{},nullptr,-2.f,false,false,true,
                    SweepContact::Any,nullptr,query,&hint.instance,1);
                if (hit.hit) {
                    hinted = true;
                    return hit;
                }
            }
        }
        for (size_t i = 0; i < levels_.size(); ++i) {
            const auto& g = *levels_[i].geometry;
            uint32_t index = UINT32_MAX;
            // Keep the normal per-level merge for extra dynamic colliders.
            const auto hit = g.moving_brushes_.empty() && g.replacement_meshes_.empty()
                ? g.query_instanced(a,d,{},nullptr,-2.f,false,false,true,SweepContact::Any,
                                    nullptr,query,nullptr,0,nullptr,&index)
                : g.line_trace(a,b,{},nullptr,-2.f,false,SweepContact::Any,nullptr,query);
            if (!hit.hit) continue;
            if (index != UINT32_MAX)
                kept = {key,uint32_t(i),index,purpose};
            return hit;
        }
        return {};
    };
    const auto hit = cast();
    const bool blocked = target && hit.actor == target ? nearest() : hit.hit;
#ifndef __vita__
    static const bool check = std::getenv("ME_CHECK_ANYRAY") != nullptr;
    if (check) {
        struct Audit {
            unsigned long long casts = 0, reused = 0, differences = 0;
            ~Audit() {
                std::fprintf(stderr, "ME_CHECK_ANYRAY casts=%llu hints=%llu differences=%llu\n",
                             casts,reused,differences);
            }
        };
        static thread_local Audit audit;
        ++audit.casts;
        audit.reused += hinted;
        if (blocked != nearest()) {
            ++audit.differences;
            throw std::logic_error("visibility ray changed obstruction");
        }
    }
#else
    (void)hinted;
#endif
    return blocked;
}

bool LevelCollisionWorld::line_trace(const Vec3& a,const Vec3& b,const Vec3& ext,SweepHit* out,
                                     const Object* only,float z,bool cull,SweepContact contact,
                                     const LineTraceQuery* query) {
    auto hit=trace(a,b,ext,only,z,cull,contact,nullptr,query);sweep_hit(hit,out);return hit.hit;
}
bool LevelCollisionWorld::contains(const Vec3& p,float margin) const {
    for(const auto& e:levels_)if(e.geometry->contains(p,margin))return true;return false;
}
bool LevelCollisionWorld::triangle_vertices(size_t index,Vec3 out[3]) const {
    for(const auto& e:levels_){size_t count=e.geometry->triangle_count();if(index<count)return e.geometry->triangle_vertices(index,out);index-=count;}return false;
}
} // namespace amr
