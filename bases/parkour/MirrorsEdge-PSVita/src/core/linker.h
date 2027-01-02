// Loads a set of packages, creates one runtime object per export, resolves
// imports across packages, parses the script field graph (classes, states,
// functions, structs, properties, enums, consts), lays out property storage
// and transcodes bytecode to the runtime memory layout.
#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "departures.h"
#include "host_checks.h"
#include "literal.h"
#include "objects.h"
#include "package.h"
#include "particle_image.h"
#include "props.h"

namespace amr {

enum class GameProfile { Alice, MirrorsEdge };
// Does a checkpoint store actors? The engine does. Mirror's Edge writes the
// name of the checkpoint only, and the level makes its men again.
constexpr bool checkpoint_stores_actors(GameProfile game) { return game != GameProfile::MirrorsEdge; }

// Case-insensitive dotted-path to objects index. The linker's own table, not a
// gameplay map: keys are pooled once in lower-case and the table is
// open-addressed, so a path costs its text plus 24 bytes instead of a node, a
// std::string and a vector per object. Most paths have exactly one object; the
// duplicates (imports and synthesized placeholders) keep a small array.
// Every indexed object remembers its entry, so removing some costs nothing for
// the paths that stay. Text lives in fixed chunks, freed when their last path
// goes, and entries are reused; neither is ever moved.
// The path of an object that left (kLeft) may stay until its memory goes. No
// lookup gives such an object, and a new one takes its place.
class PathIndex {
public:
    PathIndex() = default;
    PathIndex(const PathIndex&) = delete;
    PathIndex& operator=(const PathIndex&) = delete;
    ~PathIndex();

    void reserve(size_t paths);
    // After compact(), the first new key would double and copy the entire
    // live pool. Leave slot growth to actual insertions (duplicates are common).
    void reserve_arrivals(size_t paths) {
        if (entries_.size() == entries_.capacity() && !free_entries_)
            entries_.reserve(entries_.size() + paths);
    }
    void add(const std::string& path, Object* object);
    void add(const std::string& path, Object* object, uint32_t hash);
    // Transfer a single unchanged spelling before discarding a private index.
    bool adopt_path(const PathIndex& source, Object* object, std::string& scratch);
    // Take all of `source`, each path with one object, without entering them now.
    // Every question about a path enters it first, so no answer changes.
    void absorb(PathIndex& source);
    // Enter some more of them. True when none is left.
    bool settle(size_t paths = SIZE_MAX);
    size_t unsettled() const { return arriving_ ? arriving_->size() : 0; }
    // While paths are left, a lookup can enter one. Only the thread that took the
    // level over may ask then. The host fails for another one, with the path.
#if ME_HOST_CHECKS
    void check_thread(const char* path) const {
        if (arriving_ && owner_ != std::this_thread::get_id()) wrong_thread(path);
    }
#else
    void check_thread(const char*) const {}
#endif
    // This object is the only one of its path, under that path only.
    bool single(const Object* object) const;
    // Reinsert a returning provider ahead of later packages on the same path.
    void restore(const std::string& path, Object* object, Object* before);
    bool contains(const std::string& path) const { return lookup(path, nullptr) != nullptr; }
    // The candidates for `path`, nullptr when unknown. The list stays valid
    // until the next call of any kind: a lookup can enter an absorbed path.
    Object* const* lookup(const std::string& path, size_t* count) const;
    size_t size() const { return entries_.size() - free_entries_ + unsettled(); }
    // Another value once any path has other candidates. Entering an absorbed path gives none.
    uint32_t revision() const { return revision_; }
    // Gives the backing stores back their spare capacity (after a burst of
    // level packages has been indexed); the slot table keeps its load factor.
    void compact();
    void remove(Object* const* objects, size_t count);
    // The same by looking at every entry. Only reads objects it finds there.
    size_t remove(const ObjectSet& objects);
    struct Memory {
        uint64_t text = 0;
        uint64_t entries = 0;
        uint64_t slots = 0;
        uint64_t duplicates = 0;
        uint64_t total() const { return text + entries + slots + duplicates; }
    };
    Memory memory() const;

private:
    static constexpr uint32_t kChunk = 16 * 1024;
    static constexpr uint32_t kGone = UINT32_MAX;  // slot of a removed key inside a cluster
    struct Chunk {
        std::unique_ptr<char[]> data;
        uint32_t size = 0, used = 0;
        uint32_t live = 0;  // entries whose text is here
    };
    struct Entry {
        uint32_t text = 0;   // chunk * kChunk + offset
        uint32_t hash = 0;
        uint32_t count = 0;  // 0 = free
        union {
            Object* first = nullptr;
            Object** more;       // count > 1 only
            uint32_t next_free;  // count == 0 only: entry index + 1
        };
    };
    static bool taken(uint32_t slot) { return slot && slot != kGone; }
    const char* text(const Entry& e) const { return chunks_[e.text / kChunk].data.get() + e.text % kChunk; }
    uint32_t store(const std::string& path);
    void add_hashed(const std::string& path, uint32_t hash, Object* object);
    void settle_path(const std::string& path, uint32_t hash);
    void settle_entry(size_t entry);
    void forget_left(size_t entry);
    // The slot of `path`, or the one an insertion would take.
    size_t find_slot(const std::string& path, uint32_t hash) const;
    void rehash(size_t capacity);
    void refer(Object* object, size_t entry);
    void drop(size_t entry);

    std::vector<Entry> entries_;
    std::vector<Chunk> chunks_;
    std::vector<uint32_t> empty_chunks_;
    std::vector<uint32_t> slots_;  // entry index + 1, 0 = empty
    uint32_t free_entry_ = 0;      // entry index + 1
    size_t free_entries_ = 0;
    size_t gone_ = 0;              // kGone slots
    uint32_t tail_ = UINT32_MAX;   // the chunk being filled
    std::unique_ptr<PathIndex> arriving_;  // absorbed, not entered yet. Its objects have no kPathEntry
    size_t arrived_ = 0;                   // the next entry of it
    std::string scratch_;
    uint32_t revision_ = 1;
#if ME_HOST_CHECKS
    std::thread::id owner_;
    [[noreturn]] static void wrong_thread(const char* path);
#endif
};

extern bool paths_at_once;  // trial switch: enter all paths of a level in the tick that takes it over

// The slots that lost their object, in the order of the departures. A reader
// keeps the number of the next one that it has to see.
struct FreedSlots {
    std::vector<uint32_t> slots;
    uint64_t first = 0;  // number of slots[0]. Older ones are forgotten
    uint64_t end() const { return first + slots.size(); }
};

// The classes that natives name with a literal, by the address of the text. A slot is written by
// one thread at a time and read again when it changed under the reader.
class ClassMemo {
public:
    bool find(const char* path, uint32_t revision, Class** out) const {
        const Slot& slot = slots_[address_slot(path, nullptr, kBits)];
        const uint32_t before = slot.turn.load(std::memory_order_acquire);
        const char* const name = slot.path.load(std::memory_order_relaxed);
        Class* const cls = slot.cls.load(std::memory_order_relaxed);
        const uint32_t made = slot.revision.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if ((before & 1) || slot.turn.load(std::memory_order_relaxed) != before) return false;
        if (name != path || made != revision) return false;
        *out = cls;
        return true;
    }
    void keep(const char* path, uint32_t revision, Class* cls) {
        Slot& slot = slots_[address_slot(path, nullptr, kBits)];
        uint32_t turn = slot.turn.load(std::memory_order_relaxed);
        if ((turn & 1) || !slot.turn.compare_exchange_strong(turn, turn + 1, std::memory_order_relaxed)) return;
        std::atomic_thread_fence(std::memory_order_release);
        slot.path.store(path, std::memory_order_relaxed);
        slot.cls.store(cls, std::memory_order_relaxed);
        slot.revision.store(revision, std::memory_order_relaxed);
        slot.turn.store(turn + 2, std::memory_order_release);
    }

private:
    static constexpr unsigned kBits = 8;
    struct Slot {
        std::atomic<uint32_t> turn{0};
        std::atomic<uint32_t> revision{0};
        std::atomic<const char*> path{nullptr};
        std::atomic<Class*> cls{nullptr};
    };
    Slot slots_[1 << kBits];
};

struct LinkStats {
    int exports = 0;
    int imports = 0;
    int imports_unresolved = 0;
    int imports_synthesized = 0;   // native-only engine objects given placeholders
    mutable uint32_t metadata_walks = 0;  // over the code of every package
    mutable uint32_t near_walks = 0;      // over that of the packages that can leave
    int fields_parsed = 0;
    int fields_failed = 0;         // body did not parse or did not end at SerialSize
    int functions = 0;
    int states = 0;
    int classes = 0;
    int scripts = 0;               // structs with bytecode
    int scripts_ok = 0;            // transcoded and memory size == ScriptBytecodeSize
    int scripts_failed = 0;
    int64_t script_bytes_disk = 0;
    int64_t script_bytes_mem = 0;
};

// Resident bytes of the linked object graph, measured from the containers that
// hold them (capacity, not a guess). Names are interned in the process-wide
// table, so only the per-package name map is counted here; `names` reports the
// interned name count. Collision geometry is reported by its own module.
struct MemoryReport {
    struct Row {
        std::string package;
        uint64_t tables = 0;   // name/import/export maps
        uint64_t bodies = 0;   // export body prefixes + arena
        uint64_t scratch = 0;  // parser scratch buffer
        uint64_t objects = 0;  // object structs
        uint64_t props = 0;    // property value buffers
        uint64_t values = 0;   // Str/Array payloads inside those buffers
        uint64_t scripts = 0;  // bytecode vectors
        uint64_t defaults = 0; // ScriptStruct default buffers
        size_t object_count = 0;
    };
    uint64_t package_images = 0;
    uint64_t package_tables = 0;
    uint64_t package_bodies = 0;
    uint64_t package_scratch = 0;
    uint64_t particle_images = 0;
    uint64_t object_structs = 0;
    uint64_t object_slots = 0;
    uint64_t property_values = 0;
    uint64_t value_storage = 0;
    uint64_t script_bytes = 0;
    uint64_t struct_defaults = 0;
    uint64_t field_arrays = 0;
    uint64_t path_text = 0;
    uint64_t path_slots = 0;
    uint64_t name_table = 0;
    size_t object_count = 0;
    size_t property_buffers = 0;
    size_t path_entries = 0;
    size_t names = 0;
    std::vector<Row> rows;
    uint64_t accounted() const {
        return package_images + package_tables + package_bodies + package_scratch + particle_images +
               object_structs + object_slots + property_values + value_storage +
               script_bytes + struct_defaults + field_arrays + path_text + path_slots +
               name_table;
    }
};

// Bumped whenever a Linker is destroyed. Caches keyed by Class*/Property*
// pointers compare it so that a later linker reusing freed addresses can never
// hit a binding made for a different class layout.
extern uint64_t g_linker_generation;
inline uint64_t linker_generation() { return g_linker_generation; }

// Bumped when classes or instances are freed: with a package that leaves, or
// with a linker that still owns some. linker_generation() also counts the
// private linker of an arriving level, which is empty by then, and a package
// that is linked again, which only adds objects.
extern uint64_t g_object_generation;
inline uint64_t object_generation() { return g_object_generation; }
extern bool arrival_index_slow;  // count those two as well, as before

// Bumped when a class is freed. Most levels own none.
extern uint64_t g_class_generation;
inline uint64_t class_generation() { return g_class_generation; }
extern bool departure_index_slow;  // each departure counts as one, as before

// State a subsystem keeps per linker. It is destroyed with the linker, before
// the packages and objects its keys point at.
struct LinkerExtension {
    virtual ~LinkerExtension() = default;
};

class World;

// How a level drop finds the references to what leaves (departures.h).
enum class Collector : uint8_t {
    Indexed,  // ask the holders
    Full,     // walk every surviving object, as before the holder list
    Check,    // ask the holders, then walk everything and report what they missed
};
// For linkers made afterwards. The host reads ME_GC=full|check as well.
void set_default_collector(Collector mode);
// A level that returns from the same file, with the same size and dates, is
// not read again to compare its content. On for the console, where only an
// install writes these files. Off on the host, which always compares.
void trust_source_dates(bool on);
bool source_dates_trusted();
// A respawn reads the native assets of its script levels again, as before
// HoldNatives. Host: ME_NATIVES_REREAD.
extern bool natives_reread;
// A level with classes that returns gives each object the values of its
// template property by property, as before the plans. Host: ME_RESTORE_SLOW.
extern bool restore_slow;

class Linker {
public:
    Linker();
    ~Linker();

    // One reflected class graph cannot mix PC and console package layouts.
    GameProfile profile() const {
        return !packages_.empty() && packages_.front()->summary().is_me()
                   ? GameProfile::MirrorsEdge : GameProfile::Alice;
    }

    // Packages must be added before link(); order matters only for diagnostics.
    void add_package(std::unique_ptr<Package> p);
    static std::vector<uint32_t> cook_path_hashes(std::unique_ptr<Package> package);
    // Runs every pass. Returns false only on a structural failure; per-object
    // failures are counted in stats() and listed in errors().
    bool link();
    // Call before link(). When enabled, images are validated before any
    // startup or streaming package can publish a reduced object graph.
    bool configure_particle_cook(std::string directory, std::string* error);
    const apt::Image* particle_image(const Package* package) const;
    std::shared_ptr<const apt::Image> share_particle_image(const Package* package) const;
    // Links one package into an already linked linker (level streaming): adds
    // its shells and paths, resolves its imports against the loaded packages,
    // parses its field bodies and returns its exports in export order. Defined
    // in streaming.cpp so the streamed path shares this linker's object table.
    // `may_leave` is false for packages that stay for the whole session.
    bool link_package(std::unique_ptr<Package> p, std::vector<Object*>* exports,
                      std::string* error, bool may_leave = true);
    // Streaming packages contain instances only; field/code packages cannot be unloaded.
    bool can_unload_package(const std::string& name) const;
    // Lifetime holds can protect instance-only assets without turning them
    // into field providers for collision identity.
    bool package_has_metadata_dependency(size_t package_index) const {
        return links_[package_index].metadata_dependency;
    }
    bool unload_package(const std::string& name, const ObjectSet& removed);

    // Opt-in level lifetime. packages() still owns the original backing and
    // reserves its name against duplicate link_package calls. Only active
    // exports participate in path lookup. resolve() keeps local indices valid.
    struct FieldDetach {
        size_t fields = 0;
        ObjectSet pinned, removable;
    };
    // A read-only walk of the graph reachable from retained exports. The
    // owner must keep the VM and the provider set still until the last step.
    struct DependencyScan {
        std::vector<uint8_t> seen;
        std::vector<Object*> work;
        std::unordered_set<Package*> providers;
        ReferenceCleaner layouts;
        uint64_t revision = 0;
        const Package* package = nullptr;
        size_t visited = 0;
        uint32_t expanded = 0;
        void begin(const Linker& lk, const Package& from, const ObjectSet& pins);
        bool step(const Linker& lk, size_t allowance, uint64_t deadline = 0, bool indexed = true);
    };
    bool package_detached(const std::string& name) const;
    bool preflight_field_detach(const std::string& name, FieldDetach& split, std::string* error) const;
    // The same answer without the two sets.
    bool can_detach(const std::string& name, std::string* error) const;
    // At a streaming safe point, after cancelling pending adoption. Runs the
    // world/VM notifications before recycling slots. Caller owns stream flags.
    // With `purge` false it stops after clear_departed().
    bool collect_detached_package(World& world, const std::string& name, std::string* error, bool purge = true,
                                  DepartureTimes* times = nullptr);
    // Capture binding_revision() when scheduling reload. A changed provider
    // set invalidates the request. Returns the full export-indexed table.
    bool relink_detached_package(std::unique_ptr<Package> incoming, uint64_t expected_revision,
                                 std::vector<Object*>* exports,
                                 std::string* error);

    // --- Level departures (departures.h) ---
    // Start keeping the holder list. `levels` are the packages already linked
    // that can leave. Only one linker at a time keeps a list; any other uses
    // the full walk.
    void track_departures(const std::vector<std::string>& levels, Vm& vm);
    bool tracks_departures() const { return tracks_; }
    Collector collector() const { return collector_; }
    void set_collector(Collector mode) { collector_ = mode; }
    // A drop is two steps. The first is complete when it returns: no
    // reference, path, slot or table names a departed object any more. Its
    // cost follows what leaves. The objects were given to Vm::unload_objects
    // before, which returned `removed`. With `retain` the package itself and
    // the exports that are not in `removed` stay.
    void clear_departed(const std::vector<std::string>& names, const ObjectSet& removed,
                        Package* retain = nullptr);
    // The second returns the slots of all cleared packages to the allocator,
    // in the order of the clears, and lets their memory go. It can follow at
    // once or after a group of clears. Slots stay out of use until then.
    void purge_departed();
    // Frees departed memory for about this long. True when nothing is left.
    bool reclaim(uint64_t budget_us);
    // With `on`, purge_departed leaves the memory to later reclaim() calls.
    void defer_reclaim(bool on) { defer_reclaim_ = on; }
    size_t departed_objects() const { return departed_.size(); }
    const FreedSlots& freed_slots() const { return freed_slots_; }
    size_t holders() const { return holders_.size(); }
    // The layouts of the classes among them, kept from one departure to the next.
    ReferenceCleaner& holder_layouts() const { return holder_layouts_; }
    // The holder list alone tells who refers to a level that leaves.
    bool uses_index() const { return tracks_ && !unindexed_ && collector_ != Collector::Full; }
    // The list also has every reference to a destroyed actor (kMayDie).
    bool lists_dead_actors() const { return tracks_ && !unlisted_actors_ && collector_ != Collector::Full; }
    template<class Fn> void for_each_holder(Fn&& fn) const { for (Object* o : holders_) fn(o); }
    // Collector::Check: `owner` refers to a destroyed actor or a leaving level
    // and is not listed.
    void report_unlisted(const Object* owner, const char* what = "destroyed actor") { report_missed(owner, what); }
    // References that no store reported, found by Collector::Check.
    size_t missed_references() const { return missed_; }
    // Walks everything and counts the holders missing from the list.
    size_t audit_holders(const Vm& vm);
    // Every level but `levels` stays for the session. What the code of the
    // others names is then read once, not at each preflight and detach.
    void index_code(const std::vector<std::string>& levels);
    // While one lives, preflights share one walk of the metadata. Only for a
    // stretch that runs no script. A final detach consumes the walk before
    // touching world objects or notifying listeners.
    class SharedPreflight {
    public:
        explicit SharedPreflight(Linker& lk) : lk_(lk) { ++lk_.shared_preflights_; }
        ~SharedPreflight() { if (!--lk_.shared_preflights_) lk_.shared_walk_.reset(); }
        SharedPreflight(const SharedPreflight&) = delete;
        SharedPreflight& operator=(const SharedPreflight&) = delete;
    private:
        Linker& lk_;
    };

    // While one lives, a level that is detached keeps the encoded native assets
    // (animations, skeletal meshes) that it had retained. The same file gives
    // them back at its return: the level that returns offers them to the
    // selection like a read made ahead, and what is not selected goes with the
    // other candidates. Only encoded file bytes are held, no object.
    class HoldNatives {
    public:
        explicit HoldNatives(Linker& lk) : lk_(lk) { lk_.hold_natives_ = !natives_reread; }
        ~HoldNatives();
        HoldNatives(const HoldNatives&) = delete;
        HoldNatives& operator=(const HoldNatives&) = delete;
        size_t count() const { return lk_.natives_held_; }
        uint64_t bytes() const { return lk_.native_bytes_held_; }
    private:
        Linker& lk_;
    };

    // Changes when a link/unlink can affect reflected lookups, including misses.
    uint64_t binding_revision() const { return binding_revision_; }
    const LinkStats& stats() const { return stats_; }
#ifndef __vita__
    // Optional subphase timings for host boot profiling. No global clock
    // switches: other linkers and package workers remain uninstrumented.
    struct BootTiming {
        bool enabled = false;
        uint64_t transcode_us = 0;
        uint64_t apply_config_us = 0;
    } boot_timing;
#endif
    const std::vector<std::string>& errors() const { return errors_; }
    const std::vector<std::unique_ptr<Package>>& packages() const { return packages_; }
    const std::vector<Object*>& objects() const { return objects_; }
    const std::vector<Object*>& package_exports(size_t package_index) const {
        return links_[package_index].exports;
    }
    bool package_has_fields(size_t package_index) const {
        return links_[package_index].has_fields;
    }
    // Lowest live linker slot among exports of this class (or a subclass)
    // with the given outer, including exports whose outer is an import.
    Object* find_export_child(const Object* outer, Name base_class) const;
    // Exported children of a packaged outer, ordered by live linker slot.
    std::vector<Object*> export_children(const Object* outer, const Class* base) const;
    // The dense ID table doubles as the VM operand cache. Streaming updates it
    // when an object is removed or its slot is reused.
    Object* object(uint32_t id) const { return id < objects_.size() ? objects_[id] : nullptr; }

    // Resident bytes of the object graph and the packages it came from.
    MemoryReport memory_report() const;
    size_t unsettled_paths() const { return by_path_.unsettled(); }

    // Resolves a package index of package p to a runtime object (nullptr for 0/unresolved).
    Object* resolve(const Package* p, int32_t index) const;
    // Finds an object by dotted path ("Core.Object.Vector"), case-insensitive.
    Object* find(const std::string& path, const char* class_name = nullptr) const;
    // The export a synthesized asset stands for, once a package that holds it is loaded; else the object itself. A
    // startup default can name an asset that only the levels carry.
    Object* loaded_copy(Object* asset, const char* class_name) const;
    Class* find_class(const std::string& path) const;
    Class* find_class(const char* path) const;  // remembers a literal
    Function* find_function(const Class* cls, Name name) const;  // walks states/super chain

    // Native index table (iNative -> function) built from FUNC_Native functions.
    const std::unordered_map<int, Function*>& natives_by_index() const { return natives_; }

    // Pointer slot size of the memory bytecode layout. 8 matches UE3's
    // ScriptPointerType (QWORD) and is verified against ScriptBytecodeSize.
    static constexpr int kScriptPtrSize = 8;

    void error(const std::string& msg);
    // Own a native class shim for the lifetime of the linked objects that use it.
    Class* own_class_shim(std::unique_ptr<Class> shim);

    // Decoded animation assets keyed by this linker's objects (animtree.cpp).
    std::unique_ptr<LinkerExtension>& animation_cache() { return animation_cache_; }
    const LinkerExtension* animation_cache() const { return animation_cache_.get(); }

private:
    friend class Streaming;
    friend class Vm;
    friend void remember_references(Object* owner);
    friend void note_provider_store(Object* owner, const Object* target);
    // Both steps at once. Streaming validates each instance-only package
    // before detaching its actors.
    void collect_unloaded_packages(const std::vector<std::string>& names,
                                   const ObjectSet& removed,
                                   Package* retain = nullptr);

    // What the fields of one package name that is no field, and every object
    // beneath a class default. Neither changes once the package is linked.
    struct MetadataRoots {
        std::vector<Object*> objects;
        std::string error;  // bytecode that cannot be read
        size_t fields = 0;
        const Object* unparsed = nullptr;
        bool foreign = false;  // one of them can leave before the package does
    };
    struct MetadataWalk;
    // Strongly connected components of fixed fields and conservative
    // package bounds. Neither stores a pointer to a removable export.
    struct FieldIndex;
    std::unique_ptr<FieldIndex> field_index_;
    void index_fields();
    struct PackageLinks {
        std::vector<Object*> exports;
        std::vector<Object*> imports;
        std::shared_ptr<const apt::Image> particles;
        std::vector<uint32_t> omitted_ids;
        std::vector<const Package*> uses;  // packages that can leave and are imported from here
        bool may_leave = false;
        bool has_fields = false;
        bool has_defaults = false;        // exports a class default
        bool detached = false;
        bool metadata_dependency = false;
        bool permanent = false;           // stays for the session, see index_code()
        uint64_t source_receipt = 0;
        mutable bool code_read = false;   // into `code`
        mutable MetadataRoots code;
    };

    bool open_particle_image(const Package& package, PackageLinks& links, std::string* error);
    uint32_t allocate_object_id(Object* object);
    bool omit_particle_export(PackageLinks& links, size_t index);
    MetadataRoots metadata_roots(const PackageLinks& links) const;
    const MetadataRoots& code_roots(size_t package) const;
    void note_foreign_code(size_t package) const;
    std::shared_ptr<const MetadataWalk> walk_metadata() const;
    std::shared_ptr<const MetadataWalk> walk_near(const std::vector<uint8_t>& near) const;
    std::shared_ptr<const MetadataWalk> walk_for(size_t package) const;
    void compare_walks(const MetadataWalk& walk, const std::vector<uint8_t>& near) const;
    std::shared_ptr<const MetadataWalk> detach_walk(size_t package, size_t* fields, std::string* error) const;
    bool field_split(size_t package, FieldDetach& split, DependencyScan* dependencies,
                     std::string* error) const;
    struct DetachPlan {
        FieldDetach split;
        DependencyScan dependencies;
        size_t steps = 0;
        uint64_t peak_us = 0;
    };
    bool collect_plan(World& world, const std::string& name, std::string* error, bool purge,
                      DepartureTimes* times, DetachPlan* prepared);
    // Missing instances of a detached level. Only the owner may borrow
    // the staged tables, and it restores the live ones before every yield.
    struct Rebind {
        std::vector<std::unique_ptr<Object>> fresh;
        std::vector<Object*> exports, imports, paths, holders;
        size_t cursor = 0;
        bool complete = false;
        ~Rebind();
    };
    bool rebind_step(Rebind& job, std::unique_ptr<Package>& incoming, uint64_t revision,
                     std::vector<Object*>* exports, std::string* error, size_t allowance, uint64_t deadline);
    bool rebind_tables(size_t index, Rebind& job, std::string* error);
    void restore_path(size_t index, Object* object, std::string& path);
    Object* make_object(ObjKind kind, PropKind pk);
    void create_shells();
    static void lowered_path(const Object* o, std::string* out);
    // Class indices are local to one package, shared by many exports.
    struct ExportKinds {
        std::unordered_map<int32_t, std::pair<ObjKind, PropKind>> kinds;
        ObjKind get(const Package& package, size_t index, PropKind* pk);
    };
    void create_intrinsics();
    void register_paths();
    Object* find_import(const Package& source, const ImportEntry& im, const std::string& path) const;
    void resolve_imports();
    void resolve_classes();
    void parse_fields();
    bool parse_field(Package* p, size_t export_index, Object* o);
    void link_structs();
    bool link_struct(Struct* s, int depth = 0);
    bool elem_layout(Property* pr, int depth, int32_t* es, int32_t* ea);
    void link_inner_props();
    void build_function_tables();

    void remember(Object* owner);
    void forget_holders();  // drops those marked kLeft
    void note_import(size_t package, const Object* target);
    void note_scripts(size_t package);
    void plan_object_ids(const Linker& live);
    // Any reference that can leave before its owner. Reads the whole object.
    bool holds_departing(Object* o);
    // Clears references to what is marked kLeft in the listed holders and
    // takes the others off the list. The VM does its own objects first.
    void clear_holders(bool vm_objects);
    bool clear_left(Object* o);
    bool clear_scripts(Struct* s);
    // The walk over all surviving slots. Returns the references it cleared.
    size_t sweep_references(const ObjectSet& removed, const std::vector<uint8_t>& dead_ids);
    void report_missed(const Object* owner, const char* what);
    // For what the list cannot describe. Later drops walk everything.
    void stop_indexing(const Object* cause);
    void stop_listing_actors(const Object* cause);
    // A VM object goes with its outer, an actor with its archetype too. When
    // the archetype is an actor that dies, its copies live on.
    bool outlives_link(const Object* o, const Object* ref) const {
        const bool with = !o->id && (ref == o->outer || (ref == o->archetype && o->is_a(actor_class_)));
        return with ? can_outlive_actor(o, ref) : can_outlive(o, ref);
    }
    void require_exact() const;
    void retire(Object* o) { departed_.push_back(o); }
    void note_freed(const std::vector<uint32_t>& slots);

    static Linker* tracker_;
    Collector collector_;
    bool tracks_ = false;
    bool unindexed_ = false;       // something the list cannot describe: walk instead
    bool unlisted_actors_ = false; // the same for destroyed actors
    bool indexed_drop_ = false;    // set by Vm::unload_objects for the clear that follows
    size_t dropped_slots_ = 0;     // linker objects in that drop
    bool defer_reclaim_ = false;
    size_t missed_ = 0;
    const Class* actor_class_ = nullptr;
    std::vector<Object*> holders_;
    mutable ReferenceCleaner holder_layouts_;
    std::vector<Object*> departed_;
    std::vector<std::unique_ptr<Package>> departed_packages_;
    std::vector<uint32_t> departed_ids_;
    std::unordered_map<const Class*, std::vector<const Property*>> owning_fields_;

    std::string particle_directory_;
    std::vector<std::unique_ptr<Package>> packages_;
    std::vector<PackageLinks> links_;
    std::vector<std::unique_ptr<Class>> shims_;  // the only objects without a slot
    std::vector<Object*> objects_;               // owns every other object
    std::vector<uint32_t> free_object_ids_;
    FreedSlots freed_slots_;
    PathIndex by_path_;
    mutable ClassMemo named_classes_;
    std::unordered_map<std::string, Object*> package_objects_;
    std::unordered_map<int, Function*> natives_;
    LinkStats stats_;
    uint64_t binding_revision_ = 0;
    int shared_preflights_ = 0;
    bool hold_natives_ = false;
    size_t natives_held_ = 0;
    uint64_t native_bytes_held_ = 0;
    mutable std::shared_ptr<const MetadataWalk> shared_walk_;
    mutable size_t shared_index_ = 0;           // the package it is about, SIZE_MAX: all
    mutable ReferenceCleaner code_layouts_;     // of classes that stay
    std::vector<Object*> placeholders_;         // what packages import and none exports
    // Export relationships are fixed between link/unload passes. Cache the
    // last child lookup, including a mesh with no exported BodySetup.
    mutable const Object* last_outer_ = nullptr;
    mutable Name last_child_class_{};
    mutable Object* last_child_ = nullptr;
    std::vector<std::string> errors_;
    std::unique_ptr<LinkerExtension> animation_cache_;
};

PropKind prop_kind_from_class(const std::string& class_name);

}  // namespace amr
