#include "core/vfs.h"
#include "vita/level_resident.h"
#include "vita/me_scene_material.h"
#include "vita/beam_sides.h"
#include "core/cache_hash.h"
#include "core/engine_clock.h"
#include "core/gxm_swizzle.h"
#include "core/host_checks.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#ifdef __vita__
#include "core/native_thread.h"
#include "core/thread_layout.h"
#include <psp2/kernel/threadmgr.h>
#endif

namespace amr::vita::levels {
namespace {
uint32_t rounded(uint32_t n, uint32_t a) { return (n + a-1) & ~(a-1); }
const char* bank(Memory m) {
    return m == Memory::Video ? "cdram" : m == Memory::Contiguous ? "phycont" : "user";
}
// A light map of one level whose sides the swizzled layout accepts. Its texels hold four bytes.
bool tiles(const Image& i) {
    const auto& t = i.desc;
    return i.light && !t.swizzled && t.levels == 1 && t.format == uint8_t(TextureFormat::RGB9E5) && gxm_pot_size(t.width) &&
           gxm_pot_size(t.height) && i.span.bytes == uint32_t(t.width) * t.height * 4;
}
struct Reader {
    const uint8_t* p;
    size_t left;
    void read(void* out, size_t n) {
        if (n > left) throw std::runtime_error("truncated chunk metadata");
        std::memcpy(out, p, n);
        p += n;
        left -= n;
    }
    template<class T> void scalar(T& value) { read(&value, sizeof value); }
    uint32_t count() {
        uint32_t n;
        scalar(n);
        if (n > 65535) throw std::runtime_error("bad chunk count");
        return n;
    }
    void text(std::string& value) {
        value.resize(count());
        read(value.data(), value.size());
    }
    void text(LevelTexts& texts) {
        const size_t n = count();
        if (n > left) throw std::runtime_error("truncated chunk metadata");
        texts.add(p, n);
        p += n;
        left -= n;
    }
};

bool decode(char version, const Level& l, const std::vector<uint8_t>& meta, const uint8_t* payload,
            const uint8_t* vertices, void* index, const SceneLodOptions& options, Chunk& chunk,
            const DrawReaches::Level* reach) {
    static_assert(sizeof(SceneLodCluster) == 72 && sizeof(SceneDraw) == 32, "VLP1 records");
    const bool relative = version != '1';
    Reader r{meta.data(), meta.size()};
    auto& scene = chunk.scene;
    scene.draws.resize(r.count());
    scene.materials.resize(r.count());
    scene.bindings.resize(r.count());
    scene.lightmaps.resize(r.count());
    std::vector<float> centers(scene.draws.size()*3);
    std::vector<uint32_t> logical(version == '3' ? scene.draws.size() : 0);
    auto valid = [](int v, size_t n) { return v == -1 || (v >= 0 && size_t(v) < n); };
    for (size_t i = 0; i < scene.draws.size(); ++i) {
        auto& d = scene.draws[i];
        r.scalar(d);
        r.read(centers.data()+i*3, 12);
        if (version == '3') r.scalar(logical[i]);
        if (uint64_t(d.first_vertex)+d.vertex_count > l.vertices.bytes/24 ||
            uint64_t(d.first_index)+d.index_count > l.indices.bytes/2 ||
            !valid(d.binding_index, scene.bindings.size()) || !valid(d.material_index, scene.materials.size()) ||
            !valid(d.lightmap_index, scene.lightmaps.size())) return false;
    }
    if (!display_apart) {
        chunk.texts.ends.reserve(scene.materials.size()*2 + scene.bindings.size()*3);
        // What is left are the texts, their lengths and the numbers read below.
        const size_t numbers = scene.materials.size()*28 + scene.bindings.size()*76 + scene.lightmaps.size()*4;
        chunk.texts.bytes.reserve(r.left - std::min(r.left, numbers));
    }
    const auto text = [&](std::string& value) { display_apart ? r.text(value) : r.text(chunk.texts); };
    for (auto& m : scene.materials) {
        r.scalar(m.texture_index);
        r.scalar(m.flags);
        r.scalar(m.loi_color);
        text(m.name);
        text(m.runner_actor);
        if (!valid(m.texture_index, l.count)) return false;
    }
    for (auto& b : scene.bindings) {
        text(b.actor);
        text(b.component);
        text(b.level);
        r.scalar(b.baked_actor);
    }
    for (auto& lm : scene.lightmaps) {
        r.scalar(lm.texture_index);
        if (!valid(lm.texture_index, l.count)) return false;
    }
    if (r.left) return false;
    auto* groups = reinterpret_cast<const uint32_t*>(payload);
    auto* clusters = reinterpret_cast<const SceneLodCluster*>(groups+l.groups);
    auto* words = reinterpret_cast<const uint32_t*>(clusters+l.clusters);
    auto* local = reinterpret_cast<const uint16_t*>(clusters+l.clusters);
    auto* exact = reinterpret_cast<const uint8_t*>(words) + (relative ? 2 : 4)*l.words;
    for (unsigned g = 0; g < l.groups; ++g)
        if (groups[g] >= scene.draws.size()) return false;
    for (unsigned j = 0; j < l.clusters; ++j) {
        const auto& c = clusters[j];
        if (c.draw >= scene.draws.size() || c.group >= l.groups) return false;
        const auto& d = scene.draws[c.draw];
        for (int k = 0; k < 3; ++k) {
            if (c.count[k] % 3 || c.count[k] > c.count[0] || uint64_t(c.first[k])+c.count[k] > l.words)
                return false;
            for (unsigned p = 0; p < c.count[k]; ++p)
                if ((relative ? local[c.first[k]+p] : words[c.first[k]+p] - d.first_vertex) >= d.vertex_count) return false;
        }
    }
    for (unsigned j = 0; j < l.clusters; ++j) {
        const auto binding = scene.draws[clusters[j].draw].binding_index;
        if (binding < 0) continue;
        auto& b = scene.bindings[size_t(binding)];
        const bool fresh = !b.boxed();
        for (int k = 0; k < 3; ++k) {
            b.lo[k] = fresh ? clusters[j].bounds.lo[k] : std::min(b.lo[k], clusters[j].bounds.lo[k]);
            b.hi[k] = fresh ? clusters[j].bounds.hi[k] : std::max(b.hi[k], clusters[j].bounds.hi[k]);
        }
    }
    const auto start = std::chrono::steady_clock::now();
    BeamSides sides(scene.draws, scene.materials, reinterpret_cast<const SceneVertex*>(vertices));
    for (unsigned j = 0; sides.beams() && j < l.clusters; ++j) {
        const auto& c = clusters[j];
        for (int k = 0; k < 3; ++k) sides.add(c.draw, c.count[k], [&](unsigned p) -> uint32_t {
            return relative ? local[c.first[k]+p] : words[c.first[k]+p] - scene.draws[c.draw].first_vertex;
        });
    }
    chunk.beams = unsigned(sides.beams());
    chunk.dark_behind = sides.mark(scene.draws);
    chunk.sides_us = unsigned(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count());
    if (!chunk.stream.reset_view({{groups,l.groups}, {clusters,l.clusters}, {words,relative ? 0u : l.words},
                                    {exact,l.groups}, {local,relative ? l.words : 0u}},
                                   scene.draws, &centers, options, index, l.indices.bytes, std::move(logical))) return false;
    return !reach || (reach->draws == scene.draws.size() && chunk.stream.set_reaches(*reach));
}

// If the last light page is one contiguous block short, recover it from
// LOD padding. Only move whole streams, and at most 256 KiB of them.
uint32_t lod_prefix(const Directory& d, uint32_t lod, uint32_t light, size_t video, size_t phy,
                    size_t video_margin) {
    const auto tail = light % page_size;
    if (tail <= page_size/2 || video >= light || lod >= lod_split || !(lod % MiB)) return lod;
    const auto reserved = rounded(lod, MiB);
    if (phy < reserved) return lod;
    phy -= reserved;
    const auto full = light / page_size - video / page_size;
    phy -= std::min<size_t>(full, phy / page_size) * page_size;
    if (phy != MiB + contiguous_reserve) return lod;
    const auto one = rounded(tail - MiB, MiB/4) + video_margin;
    if (video % page_size >= one) {
        // A one-MiB cut already fits. Only trade LOD padding for another
        // MiB of sRGB headroom if no image straddles the half-page cut.
        const auto half = light - tail + page_size/2;
        if (video % page_size >= one + video_margin ||
            std::any_of(d.images.begin(), d.images.end(), [&](const Image& image) {
                return image.light && image.span.start < half && image.span.end() > half;
            })) return lod;
    }

    const auto boundary = lod / MiB * MiB;
    auto cut = boundary;
    for (const auto& level : d.levels)
        if (level.lod.end() > boundary) cut = std::min(cut, level.lod.start);
    if (lod - cut > MiB/4) return lod;
    for (const auto& level : d.levels)
        if (level.lod.start < cut && level.lod.end() > cut) return lod;
    return cut;
}
} // namespace

Pools::~Pools() {
    for (auto& b : blocks_) allocator_.give(b);
}

bool Pools::allocate(unsigned pool, uint32_t first, uint32_t bytes, Memory memory) {
    if (!bytes) return true;
    Block block{pool, first, bytes, memory};
    if (!allocator_.take(block)) return false;
    blocks_.push_back(block);
    return true;
}

bool Pools::init(const Header& h, size_t video_limit, bool phy_lights, Log log, const Directory* layout) {
    if (!blocks_.empty()) return false;
    blocks_.reserve(8 + h.capacity[Light]/page_size);
    const auto* cap = h.capacity;
    const uint32_t fixed = rounded(cap[Index], MiB/4) + rounded(cap[Texture], MiB/4);
    if (fixed > video_limit) return false;
    video_limit -= fixed;
    constexpr auto half = page_size / 2;
    // The sRGB pack check asks for an extra MiB after objectives.
    const auto video_margin = layout && layout->has_srgb() ? MiB : 0;
    auto lod = std::min(cap[Lod], lod_split);
    if (phy_lights && layout)
        lod = lod_prefix(*layout, lod, cap[Light], video_limit, allocator_.contiguous_free(), video_margin);
    // Every draw and the GPU page tracker use offsets from one index base.
    if (!allocate(Vertex, 0, cap[Vertex], Memory::User) ||
        !allocate(Index, 0, cap[Index], Memory::Video) ||
        !allocate(Texture, 0, cap[Texture], Memory::Video)) return false;
    if (!allocate(Lod, 0, lod, Memory::Contiguous) && !allocate(Lod, 0, lod, Memory::User)) return false;
    if (!allocate(Lod, lod, cap[Lod]-lod, Memory::User)) return false;
    for (uint32_t p = 0; p < cap[Light]; p += page_size) {
        const auto bytes = std::min(page_size, cap[Light]-p);
        const auto video = rounded(bytes, MiB/4);
        // Preserve the sRGB margin when a whole light page can move to
        // contiguous memory. Keep the runtime floor if that bank is full.
        const bool defer_video = phy_lights && video <= video_limit && video + video_margin > video_limit;
        const auto take_video = [&] {
            if (video > video_limit || !allocate(Light, p, bytes, Memory::Video)) return false;
            video_limit -= video;
            return true;
        };
        if (!defer_video && take_video()) continue;
        if (phy_lights) {
            const auto free = allocator_.contiguous_free();
            if (free >= rounded(bytes, MiB) + contiguous_reserve &&
                allocate(Light, p, bytes, Memory::Contiguous)) continue;
            // Only the midpoint is guaranteed by power-of-two alignment.
            // A smaller cut needs the actual spans of every resident set.
            if (bytes > half && bytes < page_size) {
                const auto split = [&](uint32_t cut, Memory bank) {
                    if (free < cut + contiguous_reserve ||
                        (bank == Memory::Video && rounded(bytes-cut, MiB/4) + video_margin > video_limit) ||
                        (cut != half && !layout)) return false;
                    if (layout && std::any_of(layout->images.begin(), layout->images.end(), [&](const Image& i) {
                        return i.light && i.span.start < p+cut && i.span.end() > p+cut;
                    })) return false;
                    if (!allocate(Light, p, cut, Memory::Contiguous)) return false;
                    if (allocate(Light, p+cut, bytes-cut, bank)) return true;
                    allocator_.give(blocks_.back());
                    blocks_.pop_back();
                    return false;
                };
                if (split(half, Memory::Video) || split(MiB, Memory::Video)) continue;
                if (!defer_video && split(half, Memory::User)) continue;
            }
        }
        if (defer_video && take_video()) continue;
        if (!allocate(Light, p, bytes, Memory::User)) return false;
    }
    if (log) {
        char line[160];
        for (const auto& b : blocks_) {
            std::snprintf(line, sizeof line, "stream_pool pool=%u offset=%u bytes=%u reserved=%u bank=%s",
                          b.pool, b.start, b.bytes, b.reserved(), bank(b.memory));
            log(line);
        }
    }
    return true;
}

const Block* Pools::find(unsigned pool, Span s) const {
    for (const auto& b : blocks_)
        if (pool == b.pool && s.start >= b.start && uint64_t(s.start)+s.bytes <= b.start+b.bytes) return &b;
    return nullptr;
}

uint8_t* Pools::address(unsigned pool, Span s) const {
    auto* b = find(pool, s);
    return b ? b->base + (s.start-b->start) : nullptr;
}

Memory Pools::placement(unsigned pool, Span s) const { return find(pool, s)->memory; }

bool Pools::claim(unsigned pool, Span s) {
    if (!s.bytes || !find(pool, s)) return false;
    auto& map = occupied_[pool];
    auto it = map.lower_bound(s.start);
    if ((it != map.end() && it->first < s.end()) || (it != map.begin() && std::prev(it)->second > s.start))
        return false;
    map.emplace(s.start, s.end());
    return true;
}

// A missed trigger can bring two levels with aliased offsets together. Keep the
// directory alignments and never cross a light page or a physical LOD segment.
bool Pools::claim_free(unsigned pool, Span& s) {
    const uint32_t align = pool == Vertex ? 192 : pool == Index ? 16 : 64;
    const auto& used = occupied_[pool];
    for (const auto& block : blocks_) {
        if (block.pool != pool) continue;
        const uint32_t end = block.start + block.bytes;
        auto it = used.lower_bound(block.start);
        uint32_t at = block.start;
        for (;;) {
            at = (at + align - 1) / align * align;
            const bool last = it == used.end() || it->first >= end;
            const auto next = last ? end : it->first;
            if (at <= next && s.bytes <= next - at) {
                s.start = at;
                return claim(pool, s);
            }
            if (last) break;
            at = it++->second;
        }
    }
    return false;
}

void Pools::release(unsigned pool, Span s) { occupied_[pool].erase(s.start); }

size_t Pools::largest(unsigned pool) const {
    uint32_t best = 0;
    for (const auto& b : blocks_) {
        if (b.pool != pool) continue;
        uint32_t at = b.start;
        for (auto [a, end] : occupied_[pool]) {
            if (a < b.start || a >= b.start+b.bytes) continue;
            best = std::max(best, a-at);
            at = end;
        }
        best = std::max(best, b.start+b.bytes-at);
    }
    return best;
}

size_t Pools::used(unsigned pool) const {
    size_t result = 0;
    for (auto [a, b] : occupied_[pool]) result += b-a;
    return result;
}

Resident::~Resident() {
    if (job_) {
        std::string ignored;
        join(true, ignored);
    }
}

bool Resident::open(const std::string& path, size_t video_limit, bool phy_lights,
                    const SceneLodOptions& options, Log log, std::string& why) {
    if (SceneStorage::active_blocks()) {
        why = "zone arrays still own kernel blocks";
        return false;
    }
    if (!options.enabled || !options.index16 || !dir_.open(path, why)) return false;
    path_ = path;
    log_ = log;
    // Beside the pack, from the same cook. Without it everything is drawn at any distance.
    const auto beside = path.substr(0, path.rfind('.')) + ".reach";
    const bool reach = draw_distance && reaches_.read(beside) && !dir_.sources.empty() && reaches_.sources == dir_.sources;
    if (!reach) reaches_ = {};
    if (log) log(("draw distance: " + std::string(reach ? "on" : "off") + ", levels " +
                  std::to_string(reaches_.levels.size())).c_str());
    options_ = options;
    auto sizes = dir_.header;
#if ME_HOST_CHECKS
    for (unsigned pool = 0; pool < PoolCount; ++pool) sizes.capacity[pool] -= std::min(sizes.capacity[pool], cut[pool]);
#endif
    if (!pools_.init(sizes, video_limit, phy_lights, log, &dir_)) {
        why = "stream pool allocation failed";
        return false;
    }
    tiled_.clear();
    if (light_tiled) {
        tiled_.resize(dir_.images.size());
        for (size_t i = 0; i < tiled_.size(); ++i) {
            tiled_[i] = tiles(dir_.images[i]);
            if (tiled_[i]) dir_.images[i].desc.swizzled = 1;  // The descriptor of the renderer follows this.
        }
    }
    chunks_.resize(dir_.levels.size());
    failed_.resize(dir_.levels.size());
    named_.resize(dir_.levels.size());
    refs_.resize(dir_.images.size());
    for (unsigned i = 0; i < chunks_.size(); ++i) by_name_[dir_.levels[i].name] = i;
    image_spans_.resize(dir_.images.size());
    return true;
}

ImageRun image_run(const std::vector<Image>& images, const std::vector<unsigned>& order, size_t first) {
    ImageRun run{images[order[first]].span, first + 1};
    while (run.next < order.size()) {
        const auto& s = images[order[run.next]].span;
        const uint64_t end = uint64_t(run.span.file) + run.span.bytes;
        const uint64_t size = uint64_t(s.file) + s.bytes - run.span.file;
        if (s.file < end || s.file - end > 4096 || size > ImageRun::limit) break;
        // A tiled image is read as words, even in a mixed run.
        if ((s.file - run.span.file) % 4) break;
        run.span.bytes = uint32_t(size);
        ++run.next;
    }
    return run;
}

bool Resident::load(Chunk& chunk) {
    const auto& l = dir_.levels[chunk.level];
    auto close = [](FILE* f) { std::fclose(f); };
    std::unique_ptr<FILE, decltype(close)> file(amr::vfs::open_stdio(path_.c_str()), close);
    if (!file) return false;
    std::setvbuf(file.get(), nullptr, _IONBF, 0);
    uint64_t cursor = 0;
    auto seek = [&](uint32_t at) {
        if (cursor == at) return true;
        ++mark_.seeks;
        cursor = at;
        return std::fseek(file.get(), at, SEEK_SET) == 0;
    };
    auto read = [&](Span s, uint8_t* p) {
        if (!p || !seek(s.file)) return false;
        for (uint32_t at = 0; at < s.bytes;) {
            const size_t n = std::min(s.bytes-at, ImageRun::limit);
            if (cancel_.load() || std::fread(p+at, 1, n, file.get()) != n) return false;
            cursor += n;
            ++mark_.pulls;
            at += n;
        }
        return true;
    };
    mark_.read = mark_.decoded = 0;
    std::vector<uint8_t> meta(l.metadata.bytes);
    auto* lod = pools_.address(Lod, chunk.lod);
    if (!read(l.metadata, meta.data()) || !read(l.vertices, pools_.address(Vertex, chunk.vertices)) ||
        !read(l.lod, lod)) return false;
    mark_.read = engine_clock_us();
    CacheHash hash;
    hash.update(meta.data(), meta.size());
    hash.update(lod, l.lod.bytes);
    const auto reach = reaches_.levels.find(l.name);
    if (hash.digest() != l.checksum || !decode(dir_.header.version, l, meta, lod, pools_.address(Vertex, chunk.vertices),
                                             pools_.address(Index, chunk.indices), options_, chunk,
                                             reach == reaches_.levels.end() ? nullptr : &reach->second))
        return false;
    chunk.has_frames = reflections_file && reflection_frames &&
        reflections_file->read_frames(l.name, reflection_frames + chunk.vertices.start / sizeof(SceneVertex),
                                      chunk.vertices.bytes / sizeof(SceneVertex));
    mark_.decoded = engine_clock_us();
    mark_.seeks = mark_.pulls = 0;
    std::vector<uint32_t> rows;
    // Whole bands of rows, near the 128 KiB of the other reads. The place of the picture is only written, never read.
    auto read_tiled = [&](const Image& image, uint8_t* p) {
        const uint32_t w = image.desc.width, h = image.desc.height, band = gxm_band_rows(w, h), size = w * band * 4;
        if (!p || !seek(image.span.file)) return false;
        const uint32_t bands = std::max(1u, std::min(128u * 1024 / size, h / band));
        rows.resize(size_t(w) * band * bands);
        for (uint32_t y = 0; y < h; y += band * bands) {
            if (cancel_.load() || std::fread(rows.data(), 4, rows.size(), file.get()) != rows.size()) return false;
            cursor += rows.size() * 4;
            ++mark_.pulls;
            const auto from = engine_clock_us();
            for (uint32_t b = 0; b < bands; ++b)
                gxm_swizzle_band(rows.data() + size_t(w) * band * b, w, h, y + band * b, reinterpret_cast<uint32_t*>(p));
            mark_.tiled += engine_clock_us() - from;
        }
        return true;
    };
    std::sort(fresh_.begin(), fresh_.end(), [&](auto a, auto b) {
        return dir_.images[a].span.file < dir_.images[b].span.file;
    });
    for (size_t first = 0; first < fresh_.size();) {
        const auto run = image_run(dir_.images, fresh_, first);
        if (run.next == first + 1) {
            const auto i = fresh_[first++];
            const auto& image = dir_.images[i];
            if (!tiled_.empty() && tiled_[i]) {
                if (!read_tiled(image, image_data(i))) return false;
            } else if (!read(image.span, image_data(i))) return false;
            continue;
        }
        if (rows.capacity() < run.span.bytes / 4 + 1) rows.reserve(ImageRun::limit / 4);
        rows.resize((run.span.bytes + 3) / 4);
        if (!read(run.span, reinterpret_cast<uint8_t*>(rows.data()))) return false;
        while (first < run.next) {
            const auto i = fresh_[first++];
            const auto& image = dir_.images[i];
            auto* dst = image_data(i);
            if (!dst || cancel_.load()) return false;
            const auto* src = rows.data() + (image.span.file - run.span.file) / 4;
            if (tiled_.empty() || !tiled_[i]) {
                std::memcpy(dst, src, image.span.bytes);
                continue;
            }
            const auto from = engine_clock_us();
            const auto w = image.desc.width, h = image.desc.height;
            const auto band = gxm_band_rows(w, h);
            for (uint32_t y = 0; y < h; y += band)
                gxm_swizzle_band(src + size_t(w) * y, w, h, y, reinterpret_cast<uint32_t*>(dst));
            mark_.tiled += engine_clock_us() - from;
        }
    }
    return true;
}

void Resident::work() {
    mark_ = {};
    mark_.start = ThreadMark::now();
    mark_.begin = engine_clock_us();
    if (before_read) before_read();
    try {
        if (!load(*job_)) read_error_ = "incomplete level read";
    } catch (const std::exception& e) { read_error_ = e.what(); }
    mark_.end = engine_clock_us();
    mark_.finish = ThreadMark::now();
    done_.store(true);
}

#ifdef __vita__
int Resident::entry(unsigned, void* arg) {
    NativeThreadScope thread;
    (*static_cast<Resident**>(arg))->work();
    return 0;
}
#endif

void Resident::give_back(unsigned i, const Chunk& chunk, unsigned images) {
    // A claim that failed half way holds only some of them.
    if (chunk.vertices.bytes) pools_.release(Vertex, chunk.vertices);
    if (chunk.indices.bytes) pools_.release(Index, chunk.indices);
    if (chunk.lod.bytes) pools_.release(Lod, chunk.lod);
    const auto& l = dir_.levels[i];
    for (unsigned j = 0; j < images; ++j) {
        const unsigned id = dir_.refs[l.first+j];
        const auto& img = dir_.images[id];
        if (!--refs_[id]) pools_.release(img.light ? Light : Texture, image_spans_[id]);
    }
}

// Takes the memory of a level, or nothing. The images that it alone brings are in fresh_.
bool Resident::claim(unsigned i, Chunk& chunk, Place place) {
    const auto& l = dir_.levels[i];
    fresh_.clear();
    const auto take = [&](unsigned pool, const Span& planned, Span& s) {
        s = planned;
        if (place != Place::Packed && pools_.claim(pool, s)) return true;
        if (place != Place::Planned && pools_.claim_free(pool, s)) return true;
        s = {};
        return false;
    };
    if (!take(Vertex, l.vertices, chunk.vertices)) return false;
    unsigned count = 0;
    bool ok = take(Index, l.indices, chunk.indices) && take(Lod, l.lod, chunk.lod);
    for (; ok && count < l.count; ++count) {
        const auto id = dir_.refs[l.first + count];
        const auto& img = dir_.images[id];
        if (!refs_[id]) {
            if (!take(img.light ? Light : Texture, img.span, image_spans_[id])) { ok = false; break; }
            fresh_.push_back(id);
        }
        ++refs_[id];
    }
    if (!ok) give_back(i, chunk, count);
    return ok;
}

// Do these levels fit in this order in empty pools? Nothing moves.
bool Resident::fit(const std::vector<unsigned>& levels) {
    auto held = pools_.lift();
    const auto refs = refs_;
    const auto spans = image_spans_;
    std::fill(refs_.begin(), refs_.end(), 0);
    const bool fits = std::all_of(levels.begin(), levels.end(), [&](unsigned i) {
        Chunk place;
        return claim(i, place, Place::Packed);
    });
    pools_.lower(std::move(held));
    refs_ = refs;
    image_spans_ = spans;
    return fits;
}

// An order in which these levels fit side by side from the start of each pool: the biggest first, by one pool or another.
bool Resident::pack(std::vector<unsigned>& levels) {
    levels.erase(std::remove_if(levels.begin(), levels.end(),
                                [&](unsigned i) { return !dir_.levels[i].vertices.bytes; }), levels.end());
    const auto size = [&](unsigned pool, unsigned i) {
        const auto& l = dir_.levels[i];
        if (pool == Vertex) return l.vertices.bytes;
        if (pool == Index) return l.indices.bytes;
        if (pool == Lod) return l.lod.bytes;
        uint32_t bytes = 0;
        for (unsigned j = 0; j < l.count; ++j) {
            const auto& image = dir_.images[dir_.refs[l.first+j]];
            if (bool(image.light) == (pool == Light)) bytes += image.span.bytes;
        }
        return bytes;
    };
    for (const unsigned pool : {Vertex, Light, Texture, Lod, Index}) {
        std::stable_sort(levels.begin(), levels.end(), [&](unsigned a, unsigned b) { return size(pool, a) > size(pool, b); });
        if (fit(levels)) return true;
    }
    return false;
}

// What these levels need more than each pool has.
std::string Resident::missing(const std::vector<unsigned>& levels) const {
    size_t need[PoolCount]{};
    std::vector<bool> seen(dir_.images.size());
    for (const unsigned i : levels) {
        const auto& l = dir_.levels[i];
        need[Vertex] += l.vertices.bytes;
        need[Index] += l.indices.bytes;
        need[Lod] += l.lod.bytes;
        for (unsigned j = 0; j < l.count; ++j) {
            const auto id = dir_.refs[l.first+j];
            if (seen[id]) continue;
            seen[id] = true;
            need[dir_.images[id].light ? Light : Texture] += dir_.images[id].span.bytes;
        }
    }
    std::string out;
    static constexpr const char* names[PoolCount]{"vertices", "indices", "textures", "light", "lod"};
    for (unsigned pool = 0; pool < PoolCount; ++pool) {
        size_t has = 0;
        for (const auto& block : pools_.blocks()) if (block.pool == pool) has += block.bytes;
        if (need[pool] > has) out += std::string(" ") + names[pool] + "=" + std::to_string(need[pool]-has);
    }
    return out.empty() ? " in pieces" : out;
}

// Empties the pools and reads these levels again, with the new one, in an order that pack() found.
bool Resident::reload(const std::vector<unsigned>& levels, unsigned fresh, LevelStreamGate::Ticket request,
                      const Retire& retire, std::string& why) {
    retire();
    struct Owner { LevelStreamGate::Ticket ticket; bool game, published, visible; };
    std::map<unsigned, Owner> owners;
    for (const unsigned i : levels) {
        if (!chunks_[i]) continue;
        const auto& c = *chunks_[i];
        owners[i] = {c.game_owned ? c.ticket : 0, c.game_owned, c.published, c.visible};
        remove(i);
    }
    for (const unsigned i : levels) {
        const auto owner = i == fresh ? Owner{request, request != 0, false, false} : owners.at(i);
        if (!start(i, why, owner.ticket, Place::Packed) || !join(false, why)) return false;
        auto& c = *chunks_[i];
        if (owner.published && !owner.game) {
            local_.game_ready(c.ticket);
            local_.publish(c.ticket);
        }
        c.published = owner.published;
        c.visible = owner.visible;
    }
    ++shortages_.reloaded;
    if (log_) log_(("stream_reloaded levels=" + std::to_string(owners.size())).c_str());
    return true;
}

bool Resident::start(unsigned i, std::string& why, LevelStreamGate::Ticket request, Place place) {
    const auto& l = dir_.levels[i];
    auto chunk = std::make_unique<Chunk>();
    chunk->level = i;
    chunk->game_owned = request != 0;
    chunk->ticket = request ? request : local_.request(l.name);
    if (!l.vertices.bytes) {
        chunk->complete = true;
        (request ? *chapter_ : local_).display_ready(chunk->ticket);
        chunks_[i] = std::move(chunk);
        return true;
    }
    if (!claim(i, *chunk, place)) {
        if (!request) local_.cancel(chunk->ticket);
        why = std::string("full display pool at ") + l.name;
        return false;
    }
    if (place == Place::Free) {
        ++shortages_.elsewhere;
        if (log_) log_((std::string("stream_relocated level=") + l.name).c_str());
    }
    job_ = chunk.get();
    chunks_[i] = std::move(chunk);
    read_error_.clear();
    cancel_.store(false);
    done_.store(false);
    ++reads_;
#ifdef __vita__
    worker_ = create_thread(ThreadRole::LevelDisplay, entry, 128*1024);
    auto* self = this;
    if (worker_ >= 0 && sceKernelStartThread(worker_, sizeof self, &self) >= 0) return true;
    if (worker_ >= 0) sceKernelDeleteThread(worker_);
    worker_ = -1;
    work();
#else
    worker_ = std::thread([this] { work(); });
#endif
    return true;
}

bool Resident::join(bool cancel, std::string& why) {
    if (!job_) return true;
    cancel_.store(cancel);
#ifdef __vita__
    if (worker_ >= 0) {
        sceKernelWaitThreadEnd(worker_, nullptr, nullptr);
        sceKernelDeleteThread(worker_);
        worker_ = -1;
    }
#else
    worker_.join();
#endif
    auto* chunk = job_;
    job_ = nullptr;
    const auto& l = dir_.levels[chunk->level];
    if (log_) {
        const auto& m = mark_;
        char line[320];
        std::snprintf(line, sizeof line, "stream_reader level=%s thread=level_display begin_us=%llu read_us=%llu "
                      "decode_us=%llu end_us=%llu run_us=%llu core=%d priority=%d preempted=%u moved=%u tile_us=%llu", l.name,
                      (unsigned long long)m.begin, (unsigned long long)(m.read ? m.read - m.begin : 0),
                      (unsigned long long)(m.decoded ? m.decoded - m.read : 0), (unsigned long long)m.end,
                      m.finish.run_us - m.start.run_us, m.finish.core, m.finish.priority,
                      m.finish.preempted - m.start.preempted, m.finish.moved - m.start.moved,
                      (unsigned long long)m.tiled);
        log_(line);
    }
    if (cancel || !read_error_.empty()) {
        if (!cancel) why = std::string(l.name) + ": " + read_error_;
        remove(chunk->level);
        return cancel;
    }
#if ME_HOST_CHECKS
    image_reads += mark_.pulls;
    image_seeks += mark_.seeks;
    images_loaded += unsigned(fresh_.size());
#endif
    chunk->complete = true;
    (chunk->game_owned ? *chapter_ : local_).display_ready(chunk->ticket);
    if (log_) {
        unsigned light[3]{};
        for (unsigned j = 0; j < l.count; ++j) {
            const auto id = dir_.refs[l.first+j];
            const auto& img = dir_.images[id];
            if (img.light) light[unsigned(pools_.placement(Light, image_spans_[id]))] += img.span.bytes;
        }
        char line[256];
        std::snprintf(line, sizeof line, "stream_chunk level=%s lod=%u bank=%s light_cdram=%u "
                      "light_phycont=%u light_user=%u new_textures=%u beams=%u dark_behind=%u sides_us=%u", l.name, l.lod.bytes,
                      bank(pools_.placement(Lod, chunk->lod)), light[0], light[1], light[2], unsigned(fresh_.size()),
                      chunk->beams, chunk->dark_behind, chunk->sides_us);
        log_(line);
    }
    return true;
}

void Resident::remove(unsigned i) {
    auto& chunk = chunks_[i];
    if (!chunk->game_owned) {
        if (chunk->published) local_.release(chunk->ticket);
        else local_.cancel(chunk->ticket);
    }
    give_back(i, *chunk, dir_.levels[i].count);
    chunk.reset();
}

bool Resident::share_memory(unsigned a, unsigned b) const {
    const auto meet = [](Span x, Span y) { return x.start < y.end() && y.start < x.end(); };
    const auto &l = dir_.levels[a], &r = dir_.levels[b];
    if (!l.vertices.bytes || !r.vertices.bytes) return false;
    const auto& held = *chunks_[b];
    if (meet(l.vertices, held.vertices) || meet(l.indices, held.indices) || meet(l.lod, held.lod)) return true;
    for (unsigned i = 0; i < l.count; ++i)
        for (unsigned j = 0; j < r.count; ++j) {
            const auto m = dir_.refs[l.first+i], n = dir_.refs[r.first+j];
            const auto &x = dir_.images[m], &y = dir_.images[n];
            if (m != n && !x.light == !y.light && meet(x.span, image_spans_[n])) return true;
        }
    return false;
}

void Resident::clear(const Retire& retire) {
    std::string ignored;
    join(true, ignored);
    if (!visible_.empty()) retire();
    visible_.clear();
    std::fill(failed_.begin(), failed_.end(), false);
    for (unsigned i = 0; i < chunks_.size(); ++i) if (chunks_[i]) remove(i);
    ++generation_;
}

bool Resident::update(const Names& visible, const Names& ahead, const Retire& retire, std::string& why,
                      const Requests& requests) {
    enum Need : uint8_t { None, Guess, Arrival, Show };
    std::vector<Need> wanted(chunks_.size());
    std::vector<LevelStreamGate::Ticket> tickets;
    if (!requests.empty()) tickets.resize(chunks_.size());
    auto ticket = [&](unsigned i) { return tickets.empty() ? LevelStreamGate::Ticket{} : tickets[i]; };
    for (auto& key : ahead) {
        auto it = by_name_.find(key);
        if (it != by_name_.end()) wanted[it->second] = Guess;
    }
    for (const auto& request : requests) {
        auto it = by_name_.find(request.first);
        if (it == by_name_.end() || !chapter_ || !chapter_->entries().count(request.second) ||
            tickets[it->second]) {
            why = "invalid display request " + request.first;
            return false;
        }
        wanted[it->second] = Arrival;
        tickets[it->second] = request.second;
    }
    for (auto& key : visible) {
        auto it = by_name_.find(key);
        if (it == by_name_.end()) { why = "unknown display level " + key; return false; }
        const auto id = ticket(it->second);
        if (id && !chapter_->entries().at(id).published) {
            why = "unpublished display level " + key;
            return false;
        }
        wanted[it->second] = Show;
    }
    // Continue may cancel and request the same package again between two frames.
    auto stale = [&](unsigned i) {
        return chunks_[i] && chunks_[i]->game_owned && chunks_[i]->ticket != ticket(i);
    };
    bool moving = false, changing = false, demand = false, arrival = false;
    for (unsigned i = 0; i < wanted.size(); ++i) {
        const bool drawn = dir_.levels[i].vertices.bytes;
        const bool shown = chunks_[i] && chunks_[i]->visible;
        if ((wanted[i] == Show) != shown || (shown && stale(i))) {
            moving = true;
            changing |= drawn;
        }
        if (drawn && (!chunks_[i] || stale(i))) {
            demand |= wanted[i] == Show;
            arrival |= wanted[i] == Arrival;
        }
    }
    if (job_) {
        const unsigned level = job_->level;
        const auto need = wanted[level];
        const bool cancel = stale(level) || !need || (need == Guess && (demand || arrival) && !done());
        const bool required = job_->game_owned;
        if ((cancel || need == Show || demand || done()) && !join(cancel, why)) {
            if (required) return false;
            // A promoted guess gets one fresh required read.
            failed_[level] = need == Guess;
            if (log_) log_(("stream_prediction_failed " + why).c_str());
            why.clear();
        }
    }
    if (changing) {
        retire();
        visible_.clear();
    }
    for (unsigned i = 0; i < wanted.size(); ++i) {
        if (wanted[i] != Guess) failed_[i] = false;
        if (!chunks_[i]) continue;
        if (!wanted[i] || stale(i)) { remove(i); continue; }
        auto& c = *chunks_[i];
        if (wanted[i] != Show) c.visible = false;
        // Adopt a finished prediction without reading it twice. Only the game
        // marks its half ready, publishes the ticket and eventually releases it.
        if (ticket(i) && !c.game_owned && c.complete) {
            if (c.published) local_.release(c.ticket);
            else local_.cancel(c.ticket);
            c.game_owned = true;
            c.ticket = ticket(i);
            c.published = false;
            chapter_->display_ready(c.ticket);
        }
    }
    auto required_read = [&](unsigned i) {
        if (start(i, why, ticket(i))) return true;
        // Only guesses may relinquish a slot. Hidden game residents still own theirs.
        bool released = false;
        for (unsigned j = 0; j < wanted.size(); ++j) {
            if (wanted[j] != Guess || !chunks_[j] || !share_memory(i, j)) continue;
            remove(j);
            released = true;
        }
        if (!released || !start(i, why, ticket(i))) {
            for (unsigned j = 0; j < wanted.size(); ++j)
                if (wanted[j] == Guess && chunks_[j]) remove(j);
            if (!start(i, why, ticket(i), Place::Free)) return false;
        }
        why.clear();
        return true;
    };
    // The game has a level and does not show it: its picture can be read when it shows.
    const auto entry = [&](unsigned i) { return ticket(i) ? &chapter_->entries().at(ticket(i)) : nullptr; };
    const auto published = [&](unsigned i) { return wanted[i] == Arrival && entry(i) && entry(i)->published; };
    const auto quiet = [&](unsigned i) { return wanted[i] == Arrival && entry(i) && entry(i)->quiet; };
    const auto hidden = [&](unsigned i) { return published(i) || quiet(i); };
    const auto shortage = [&](unsigned i) { return why.rfind("full display pool", 0) == 0 && dir_.levels[i].vertices.bytes; };
    std::string full;
    bool reload_wanted = false;
    std::vector<bool> waiting(chapter_ ? wanted.size() : 0);
    // What to do when the guesses have left and it is not enough: the hidden levels give their place. Then the level
    // waits for one of the others to leave. When none leaves and they fit side by side, the game shows the loading
    // picture and all are read again. Only a read that fails is an error, or a level too big for the empty pools.
    enum class Room { Found, Waits, Failed };
    const auto required_room = [&](unsigned i) {
        if (required_read(i)) return Room::Found;
        if (!shortage(i)) return Room::Failed;
        if (quiet(i)) {
            why.clear();
            chapter_->display_ready(ticket(i));
            return Room::Waits;
        }
        for (unsigned j = 0; j < wanted.size(); ++j) {
            if (j == i || !chunks_[j] || !dir_.levels[j].vertices.bytes || !hidden(j)) continue;
            remove(j);
            ++shortages_.hidden;
            if (log_) log_((std::string("stream_hidden_dropped level=") + dir_.levels[j].name + " for=" +
                            dir_.levels[i].name).c_str());
            why.clear();
            if (start(i, why, ticket(i), Place::Free)) return Room::Found;
            if (!shortage(i)) return Room::Failed;
        }
        std::vector<unsigned> together{i};
        for (unsigned j = 0; j < wanted.size(); ++j) if (j != i && chunks_[j]) together.push_back(j);
        why.clear();
        const auto lack = missing(together);
        if (pack(together)) {
            if (!chapter_ || chapter_->reload_now) {
                if (!reload(together, i, ticket(i), retire, why)) return Room::Failed;
                changing = true;
                visible_.clear();
                return Room::Found;
            }
            reload_wanted = true;
        } else if (!fit({i})) {
            why = std::string("the display pools can never hold ") + dir_.levels[i].name;
            return Room::Failed;
        } else if (!named_[i]) {
            named_[i] = true;
            ++shortages_.too_big;
            if (log_) log_((std::string("stream_too_big level=") + dir_.levels[i].name + " missing" + lack).c_str());
        }
        if (full.empty()) full = dir_.levels[i].name;
        if (chapter_) waiting[i] = true;
        return Room::Waits;
    };
    // The levels that the game shows, once their bytes are there.
    const auto show = [&] {
        for (unsigned i = 0; i < wanted.size(); ++i) {
            if (wanted[i] != Show || !chunks_[i]) continue;
            auto& c = *chunks_[i];
            if (!c.published) {
                if (!c.game_owned) local_.game_ready(c.ticket);
                if (!c.complete || (!c.game_owned && !local_.publish(c.ticket))) {
                    why = std::string("incomplete display publication at ") + dir_.levels[i].name;
                    return false;
                }
                c.published = true;
            }
            c.visible = true;
            if (changing && dir_.levels[i].vertices.bytes) visible_.push_back(&c);
        }
        if (changing) {
            ++generation_;
            if (reads_after_show) show_wait_ = kReadsAfterShow;
        }
        return true;
    };
    if (moving) {
        for (unsigned i = 0; i < wanted.size(); ++i) {
            if (wanted[i] != Show || chunks_[i]) continue;
            const auto room = required_room(i);
            if (room == Room::Failed) return false;
            if (job_ && job_->level == i && !join(false, why)) return false;
        }
        if (!show()) return false;
    }
    if (!job_) {
        changing = false;
        for (unsigned i = 0; i < wanted.size(); ++i) {
            if (wanted[i] != Arrival || chunks_[i] || published(i)) continue;
            const auto room = required_room(i);
            if (room == Room::Failed) return false;
            if (job_) break;
        }
        if (changing && !show()) return false;  // those on the screen have moved
    }
    for (unsigned i = 0; i < waiting.size(); ++i) if (ticket(i)) chapter_->no_room_for(ticket(i), waiting[i]);
    if (chapter_) {
        chapter_->reload_wanted = reload_wanted;
        chapter_->reload_now = false;
    }
    for (unsigned i = 0; i < named_.size(); ++i) if (chunks_[i] || wanted[i] < Arrival) named_[i] = false;
    if (full != no_room_) {
        if (!full.empty()) ++shortages_.waited;
        if (log_) log_((full.empty() ? "stream_room_found level=" + no_room_ : "stream_no_room level=" + full).c_str());
        no_room_ = full;
        if (chapter_) chapter_->no_room = full;
    }
    if (!full.empty()) return true;  // no guess takes what the next departure frees
    if (!job_)
        for (unsigned i = 0; i < wanted.size() && !job_; ++i) {
            std::string deferred;
            if (wanted[i] == Arrival && !chunks_[i]) start(i, deferred, ticket(i), Place::Free);
        }
    if (!job_ && !show_wait_) {
        for (unsigned i = 0; i < wanted.size(); ++i) {
            if (wanted[i] != Guess || chunks_[i] || failed_[i]) continue;
            std::string deferred;
            if (!start(i, deferred)) continue;
            if (job_) break;
        }
    }
    return true;
}

bool bind_slow = std::getenv("ME_BIND_SLOW") != nullptr;
bool light_tiled = false;

LevelTables join_level(SceneData& scene, const SceneData& level, const std::function<int(int)>& image,
                       const LevelTexts* texts) {
    if (texts && texts->ends.empty()) texts = nullptr;
    size_t text = 0;
    LevelTables at;
    at.material = int(scene.materials.size());
    at.binding = int(scene.bindings.size());
    at.light = int(scene.lightmaps.size());
    scene.bindings.insert(scene.bindings.end(), level.bindings.begin(), level.bindings.end());
    for (auto m : level.materials) {
        if (texts) {
            texts->copy(text++, m.name);
            texts->copy(text++, m.runner_actor);
        }
        if (!unpack_surface(m.name,m.surface)) throw std::runtime_error("invalid level surface effect");
        map_water(m.surface, image);
        m.texture_index = image(m.texture_index);
        m.remap_emission(image);
        // A look names the slot of its material, which moves with the level.
        MeMaterialLook look;
        std::string path;
        size_t slot = 0;
        if (at.material && look.parse(m.name, &path, &slot))
            m.name = look.name(path, slot + size_t(at.material));
        scene.materials.push_back(std::move(m));
    }
    if (texts) for (size_t i = size_t(at.binding); i < scene.bindings.size(); ++i) {
        auto& b = scene.bindings[i];
        for (auto* value : {&b.actor, &b.component, &b.level}) texts->copy(text++, *value);
    }
    if (!bind_slow) {
        for (const auto& lm : level.lightmaps)
            scene.lightmaps.emplace_back().texture_index = image(lm.texture_index);
        return at;
    }
    for (auto lm : level.lightmaps) {
        lm.texture_index = image(lm.texture_index);
        scene.lightmaps.push_back(std::move(lm));
    }
    return at;
}

void Resident::assemble(SceneData& scene, std::vector<unsigned>& textures) {
    scene = {};
    textures.clear();
    if (!bind_slow) {
        size_t materials = 0, bindings = 0, lights = 0;
        for (const auto* chunk : visible_) {
            materials += chunk->scene.materials.size();
            bindings += chunk->scene.bindings.size();
            lights += chunk->scene.lightmaps.size();
        }
        scene.materials.reserve(materials);
        scene.bindings.reserve(bindings);
        scene.lightmaps.reserve(lights);
        place_.resize(dir_.images.size(), -1);
        for (auto* chunk : visible_) {
            const auto first = dir_.levels[chunk->level].first;
            static_cast<LevelTables&>(*chunk) = join_level(scene, chunk->scene, [&](int local) {
                if (local < 0) return -1;
                if (unsigned(local) >= dir_.levels[chunk->level].count) throw std::runtime_error("invalid level texture");
                const unsigned global = dir_.refs[first + local];
                if (place_[global] < 0) {
                    place_[global] = int(textures.size());
                    textures.push_back(global);
                }
                return place_[global];
            }, &chunk->texts);
        }
        for (const unsigned global : textures) place_[global] = -1;
        return;
    }
    std::map<unsigned, int> slots;
    for (auto* chunk : visible_) {
        auto& l = dir_.levels[chunk->level];
        auto remap = [&](int local) {
            if (local < 0) return -1;
            if (unsigned(local) >= l.count) throw std::runtime_error("invalid level texture");
            unsigned global = dir_.refs[l.first + local];
            auto entry = slots.emplace(global, int(textures.size()));
            if (entry.second) {
                textures.push_back(global);
                scene.textures.push_back(std::to_string(global));
            }
            return entry.first->second;
        };
        static_cast<LevelTables&>(*chunk) = join_level(scene, chunk->scene, remap, &chunk->texts);
    }
}

void Resident::select(const Camera& camera, float pixels, float aspect, float bias) {
    for (auto* chunk : visible_) chunk->stream.select(camera, pixels, aspect, bias);
}

void Resident::upload(std::vector<SceneDraw>& draws, std::vector<float>& centers,
                      SceneLodStream::Writes* writes) {
    draws.clear();
    centers.clear();
    starts_.clear();
    size_t budget = SceneLodStream::kFrameBytes;
    for (auto* c : visible_) {
        starts_.push_back(draws.size());
        auto& stream = c->stream;
        budget -= std::min(budget, stream.upload(budget, writes).bytes);
        for (auto d : stream.draws()) {
            d.first_vertex += c->vertices.start / sizeof(SceneVertex);
            d.first_index += c->indices.start / sizeof(uint16_t);
            c->move(d);
            draws.push_back(d);
        }
        centers.insert(centers.end(), stream.centers().begin(), stream.centers().end());
    }
}

void Resident::look(const SecondView& view, float bias, SecondList& out) const {
    for (const auto* c : visible_) {
        size_t i = out.draws.size();
        c->stream.look(view, bias, out);
        for (; i < out.draws.size(); ++i) {
            out.draws[i].first_vertex += c->vertices.start / sizeof(SceneVertex);
            c->move(out.draws[i]);
        }
    }
}

} // namespace amr::vita::levels
