#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <utility>
#ifndef __vita__
#include <thread>
#endif

#include "core/host_checks.h"
#include "core/level_stream_gate.h"
#include "core/thread_layout.h"
#include "vita/level_pack.h"
#include "vita/mirror_file.h"
#include "vita/scene_lod_stream.h"

namespace amr::vita::levels {

using Log = void (*)(const char*);
enum class Memory { Video, Contiguous, User };
// before_pools already includes post processing. The objectives page can
// open later and must still leave a MiB free after its upload.
constexpr size_t objectives_video = MiB;
constexpr size_t video_reserve = objectives_video + MiB;
inline size_t level_video_limit(size_t available, size_t cap) {
    return std::min(cap, available > video_reserve ? available - video_reserve : size_t(0));
}

// The pack fixes each image's descriptor. Its storage can still move between
// publications. Reuse only base views, never the material or film views appended
// after them. Build the new table in submission order before replacing the old.
template<class View>
class ImageViews {
    std::vector<int> slots_;
    std::vector<View> next_;
public:
    void reset(size_t count) { slots_.assign(count, -1); }

    template<class Address, class Data, class Describe>
    bool bind(const std::vector<unsigned>& ids, std::vector<View>& views,
              Address address, Data data, Describe describe) {
        next_.clear();
        next_.reserve(ids.size());
        for (auto id : ids) {
            if (id >= slots_.size()) return false;
            auto* base = address(id);
            if (!base) return false;
            const int old = slots_[id];
            if (old >= 0 && size_t(old) < views.size() && data(views[old]) == base)
                next_.push_back(views[old]);
            else if (!describe(id, base, next_.emplace_back())) return false;
        }
        std::fill(slots_.begin(), slots_.end(), -1);
        for (size_t i = 0; i < ids.size(); ++i) slots_[ids[i]] = int(i);
        views.swap(next_);
        return true;
    }
};

struct Block {
    unsigned pool, start, bytes;
    Memory memory;
    uint8_t* base = nullptr;
    int id = -1;
    unsigned reserved() const {
        const unsigned alignment = memory == Memory::Video ? MiB/4 :
                                   memory == Memory::Contiguous ? MiB : 4096;
        return (bytes + alignment-1) & ~(alignment-1);
    }
};

// Leave one allocation unit in contiguous RAM when splitting the last page.
constexpr size_t contiguous_reserve = MiB;
// One physical allocation per segment. An image never crosses segments.
// Host tests inject allocation failure and count allocations after boot.
struct Allocator {
    virtual ~Allocator() = default;
    virtual size_t contiguous_free() const { return SIZE_MAX; }
    virtual bool take(Block& block) = 0;
    virtual void give(Block& block) = 0;
};

class Pools {
public:
    explicit Pools(Allocator& allocator) : allocator_(allocator) {}
    Pools(const Pools&) = delete;
    ~Pools();
    bool init(const Header& sizes, size_t video_limit, bool phy_lights, Log log,
              const Directory* layout = nullptr);
    bool claim(unsigned pool, Span s);
    bool claim_free(unsigned pool, Span& s);
    // Everything out for a trial, and back.
    using Held = std::array<std::map<uint32_t, uint32_t>, PoolCount>;
    Held lift() { return std::exchange(occupied_, {}); }
    void lower(Held held) { occupied_ = std::move(held); }
    void release(unsigned pool, Span s);
    uint8_t* address(unsigned pool, Span s) const;
    size_t largest(unsigned pool) const;
    size_t used(unsigned pool) const;
    Memory placement(unsigned pool, Span s) const;
    const auto& blocks() const { return blocks_; }

private:
    bool allocate(unsigned pool, uint32_t first, uint32_t bytes, Memory memory);
    const Block* find(unsigned pool, Span s) const;
    Allocator& allocator_;
    std::vector<Block> blocks_;
    Held occupied_;
};

// The texts of a level in one block: name and runner actor of each material, then actor, component and level
// of each binding. Empty with display_apart, whose texts are in the scene.
struct LevelTexts {
    std::vector<char> bytes;
    std::vector<uint32_t> ends;
    void add(const uint8_t* text, size_t n) {
        bytes.insert(bytes.end(), text, text + n);
        ends.push_back(uint32_t(bytes.size()));
    }
    void copy(size_t i, std::string& to) const {
        const auto at = i ? ends[i - 1] : 0;
        to.assign(bytes.data() + at, ends[i] - at);
    }
};

// Where the tables of a level start in the scene on screen.
struct LevelTables {
    int material = 0, binding = 0, light = 0;
    void move(SceneDraw& d) const {
        if (d.material_index >= 0) d.material_index += material;
        if (d.binding_index >= 0) d.binding_index += binding;
        if (d.lightmap_index >= 0) d.lightmap_index += light;
    }
};
// Adds the tables of `level` to `scene`. image(i) gives the image i of the level as an image of the scene.
// Its texts are in `texts`, or in `level` itself.
LevelTables join_level(SceneData& scene, const SceneData& level, const std::function<int(int)>& image,
                       const LevelTexts* texts = nullptr);
// light_tiled.flag, read before open(): the light maps are stored in the swizzled order of the GPU while they are read.
extern bool light_tiled;
extern bool bind_slow;  // name the images of the scene and copy its texts at each change, as before

struct Chunk : LevelTables {
    SceneData scene;
    LevelTexts texts;
    SceneLodStream stream;
    uint32_t level = 0;
    bool has_frames = false;
    Span vertices, indices, lod;  // Actual claims. The on-disk directory keeps the preferred ranges.
    LevelStreamGate::Ticket ticket = 0;
    bool complete = false, published = false, visible = false;
    bool game_owned = false;
    unsigned beams = 0, dark_behind = 0, sides_us = 0;  // beams of light with two sides, those that need one, time to know it
};

// Group nearby images without exceeding the scratch space of one reader.
// The references and the claims stay in their original order.
struct ImageRun {
    static constexpr uint32_t limit = 256 * 1024;
    Span span;
    size_t next;
};
ImageRun image_run(const std::vector<Image>& images, const std::vector<unsigned>& order, size_t first);

// Only the game owner edits the directory, residency and publication state.
// The one reader owns a pending chunk until joined. It writes exclusively
// into preclaimed ranges and never dereferences game or graphics objects.
class Resident {
public:
    using Names = std::vector<std::string>;
    using Requests = std::vector<std::pair<std::string, LevelStreamGate::Ticket>>;
    using Retire = std::function<void()>;
    explicit Resident(Allocator& allocator) : pools_(allocator) {}
    ~Resident();
    bool open(const std::string& path, size_t video_limit, bool phy_lights,
              const SceneLodOptions& options, Log log, std::string& why);
    // Call after the render owner has joined. retire() fences submitted GPU
    // work before any published range can be released or overwritten.
    bool update(const Names& visible, const Names& ahead, const Retire& retire, std::string& why,
                const Requests& requests = {});
    void clear(const Retire& retire);
    // The images of `scene` are places in `textures`. It names them, and its lights, with bind_slow only.
    void assemble(SceneData& scene, std::vector<unsigned>& textures);
    void select(const Camera& camera, float pixels, float aspect, float bias);
    void upload(std::vector<SceneDraw>& draws, std::vector<float>& centers,
                SceneLodStream::Writes* writes = nullptr);
    // The still scenery of another view, after upload (SceneLodStream::look).
    void look(const SecondView& view, float bias, SecondList& out) const;
    // Where the draw `i` of the last upload comes from.
    std::pair<SceneLodStream*, size_t> source(size_t i) const {
        size_t c = 0;
        while (c + 1 < starts_.size() && starts_[c + 1] <= i) ++c;
        return {&visible_[c]->stream, i - starts_[c]};
    }
    const auto& visible() const { return visible_; }
    const auto& directory() const { return dir_; }
    const auto& pools() const { return pools_; }
    uint8_t* image_data(unsigned id) const {
        return pools_.address(dir_.images[id].light ? Light : Texture, image_spans_[id]);
    }
    size_t generation() const { return generation_; }
    size_t reads() const { return reads_; }
    bool pending() const { return job_ != nullptr; }
    bool completed() const { return job_ && done(); }
    const char* reading() const { return job_ ? dir_.levels[job_->level].name : ""; }  // the level of the pending read
#if ME_HOST_CHECKS
    unsigned image_reads = 0, image_seeks = 0, images_loaded = 0;  // joined jobs only
    bool held = false;  // the read goes on for the game although its bytes are there: a slow card
    uint32_t cut[PoolCount]{};  // bytes that each pool has less than the pack asks for
#endif
    // Once per frame. True when the wait after a show (reads_after_show) ends: update has guesses to read.
    bool wait_ended() { return show_wait_ && !--show_wait_; }
    // Set before the first request. The reader writes only into its own vertex claim.
    const MirrorFile* reflections_file = nullptr;
    MirrorFrame* reflection_frames = nullptr;
    void (*before_read)() = nullptr;  // on the reader thread, for a test that plays a slow card
    // The level that the game wants and that has no place yet. It comes when another leaves. The game never stops for it.
    const std::string& no_room() const { return no_room_; }
    // How often a level found its place taken: put elsewhere, in the place of a hidden one, by reading all again, not at all yet, and in no way.
    struct Shortages { unsigned elsewhere = 0, hidden = 0, reloaded = 0, waited = 0, too_big = 0; };
    const Shortages& shortages() const { return shortages_; }
    bool reload_due() const { return chapter_ && chapter_->reload_wanted && chapter_->reload_now; }
    LevelStreamGate& gate() { return chapter_ ? *chapter_ : local_; }
    std::shared_ptr<LevelStreamGate> share_gate() {
        if (!chapter_) chapter_ = std::make_shared<LevelStreamGate>();
        return chapter_;
    }

private:
    Directory dir_;
    DrawReaches reaches_;  // empty: no distance
    Pools pools_;
    std::string path_, read_error_, no_room_;
    SceneLodOptions options_;
    Log log_ = nullptr;
    // Boot loads and guesses have no game owner. Their publication must
    // never satisfy a later game request for the same package.
    LevelStreamGate local_;
    std::shared_ptr<LevelStreamGate> chapter_;
    std::vector<std::unique_ptr<Chunk>> chunks_;
    std::vector<Chunk*> visible_;
    std::vector<size_t> starts_;  // the first draw of each visible level in the last upload
    std::vector<unsigned> refs_, fresh_;
    std::vector<int> place_;  // of each image in the scene that assemble() makes, -1
    std::vector<uint8_t> named_;  // levels that do not fit beside the others, once in the log until they come or go
    std::vector<uint8_t> failed_;  // predictions not to read again until they are demanded or dropped
    std::vector<bool> tiled_;  // With light_tiled: the images that load() rearranges. Else empty.
    std::vector<Span> image_spans_;  // One claim per shared image until its last owner leaves.
    std::map<std::string, unsigned> by_name_;
    size_t generation_ = 0, reads_ = 0;
    Shortages shortages_;
    int show_wait_ = 0;  // frames
    struct ReadMark { uint64_t begin = 0, read = 0, decoded = 0, end = 0, tiled = 0; ThreadMark start, finish; unsigned pulls = 0, seeks = 0; };
    ReadMark mark_;  // of the reader until done_
    Chunk* job_ = nullptr;
    std::atomic<bool> cancel_{false}, done_{false};
    bool done() const {
#if ME_HOST_CHECKS
        if (held) return false;
#endif
        return done_.load();
    }
#ifdef __vita__
    int worker_ = -1;
    static int entry(unsigned, void*);
#else
    std::thread worker_;
#endif
    // Planned: the ranges of the directory. Free: any hole when those are taken. Packed: the first hole.
    enum class Place { Planned, Free, Packed };
    bool claim(unsigned i, Chunk& chunk, Place place);
    bool start(unsigned i, std::string& why, LevelStreamGate::Ticket request = 0, Place place = Place::Planned);
    bool fit(const std::vector<unsigned>& levels);
    bool pack(std::vector<unsigned>& levels);
    std::string missing(const std::vector<unsigned>& levels) const;
    bool reload(const std::vector<unsigned>& levels, unsigned fresh, LevelStreamGate::Ticket request,
                const Retire& retire, std::string& why);
    bool join(bool cancel, std::string& why);
    void remove(unsigned i);
    void give_back(unsigned i, const Chunk& chunk, unsigned images);
    bool share_memory(unsigned a, unsigned b) const;
    void work();
    bool load(Chunk& chunk);
};

} // namespace amr::vita::levels
