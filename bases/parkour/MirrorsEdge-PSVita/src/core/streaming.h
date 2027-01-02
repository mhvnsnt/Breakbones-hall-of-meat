// Level streaming: WorldInfo.StreamingLevels, LevelStreamingVolume coverage
// and the Kismet actions that request a sublevel.
//
// The engine's order (docs/STREAMING.md has the evidence):
//   - a ULevelStreaming wants its package loaded when a LevelStreamingVolume
//     that contains the view location says so, or when Kismet calls
//     ULevelStreaming::SetShouldBeLoaded on it;
//   - UWorld::UpdateLevelStreaming requests the package from the loader,
//     ULevelStreaming::SetLoaded builds its ULevel and its actors join the
//     world (RouteBeginPlay), and ULevelStreaming::SetShouldBeVisible makes
//     the level visible once it is loaded;
//   - SeqAct_MultiLevelStreaming / SeqAct_LevelStreaming /
//     SeqAct_WaitForLevelsVisible are latent until every level they name is
//     loaded (and visible, for bMakeVisibleAfterLoad), then fire their output.
//
// By default loading and collection run at the pre-actor streaming update.
// A nonzero work allowance enables private preparation and post-actor
// descriptor visits for story sessions using stock multilevel actions.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "linker.h"
#include "level_stream_gate.h"
#include "async_package_loader.h"
#include "arrival_timing.h"
#include "vm.h"
#include "checkpoint_store.h"

namespace amr {

class World;
class Package;
namespace nav { struct Level; }

// Match NameTable's ASCII folding without allocating a lowercase lookup key.
struct AsciiCaseInsensitiveLess {
    bool operator()(std::string_view a, std::string_view b) const noexcept;
};

// Deterministic load timing for the async package streamer. The real game
// services one sublevel at a time and opens the next package when the previous
// one is in; on the measured chapter 1 trace the opens span 0.49-1.58 s for
// 0.03-11.3 MB of compressed .xxx (about 20-45 MB/s), with a single loader.
// The runtime reads the decompressed .upk, so the rule is defined on that file
// size: a request occupies 1 + ceil(bytes / 4 MiB) frames at 30 Hz. The first
// sublevel additionally waits kFirstStreamDelayFrames, the measured 490 ms
// between the persistent package and Minge_World. No wall clock is involved.
constexpr uint64_t kStreamBytesPerFrame = 4ull * 1024ull * 1024ull;
constexpr int kFirstStreamDelayFrames = 15;
int stream_load_frames(uint64_t package_bytes);

// A/B control: a level keeps all the bodies of its package until it is in the game, as before. level_bodies.flag
extern bool level_bodies;

// One package in flight. `push` queues a level with the frame count its load
// takes; `tick` advances one frame and returns the level that completed, or
// kNone. The queue is FIFO, so the caller's push order is the load order.
class StreamingQueue {
public:
    static constexpr size_t kNone = size_t(-1);
    void reset();
    void cancel(size_t index);
    void push(size_t index, int frames);
    size_t tick();
    bool busy() const { return active_ != kNone || !jobs_.empty(); }
    size_t size() const { return jobs_.size() + (active_ == kNone ? 0 : 1); }
    int frames_left() const { return frames_left_; }
    size_t active() const { return active_; }

private:
    struct Job {
        size_t index;
        int frames;
    };
    std::deque<Job> jobs_;
    size_t active_ = kNone;
    int frames_left_ = 0;
};

// The pure state machine, without packages or objects. Unit tests drive it.
class StreamingState {
public:
    struct Level {
        std::string name;     // the streaming level key (the PackageName)
        std::string package;  // package to load
        bool loaded = false;
        bool visible = false;
        bool pending = false;  // a load is in flight
        bool failed = false;
        bool initial = false;  // loaded with the map; an initial request can be released
        bool kismet_load = false;
        bool kismet_visible = false;
        bool volume_load = false;
        bool volume_visible = false;
    };
    enum class ActionKind { kLoad, kShow, kHide, kUnload };
    struct Action {
        size_t index = 0;
        ActionKind kind = ActionKind::kLoad;
    };

    // Registers a level. `initial` marks the levels the map loaded before the
    // first frame (they start loaded and visible).
    size_t add_level(const std::string& name, const std::string& package, bool initial = false);
    // Kismet request: SetShouldBeLoaded, plus SetShouldBeVisible when visible.
    bool request(const std::string& name, bool visible);
    // Clears a Kismet/startup request; volume coverage can still keep it loaded.
    bool release_request(const std::string& name);
    void checkpoint_request(const CheckpointLevelState& row);
    // Per-frame volume coverage. clear_volume_requests() runs first.
    void clear_volume_requests();
    bool volume_request(const std::string& name, bool load, bool visible);

    // Computes the desired flags and returns the transitions the caller must
    // perform. kLoad leaves the level pending until loaded()/failed().
    std::vector<Action> update();
    // Story batches apply transitions only as their segment executes.
    std::vector<Action> plan() const;
    void begin_action(const Action& action);
    void loaded(size_t index);
    void loaded(size_t index, bool visible);
    void unloaded(size_t index);
    void failed(size_t index);
    // Applies the current desired visibility to one level without producing a
    // kLoad action; used when a deferred load completes between update passes.
    // Returns true when the visible flag changed.
    bool sync_visibility(size_t index);

    bool is_loaded(const std::string& name) const;
    bool is_visible(const std::string& name) const;
    bool wants_loaded(const std::string& name) const;
    bool wants_visible(const std::string& name) const;
    bool all_loaded(const std::vector<std::string>& names) const;
    bool all_visible(const std::vector<std::string>& names) const;
    bool any_failed(const std::vector<std::string>& names) const;
    const Level* find(const std::string& name) const;
    size_t size() const { return levels_.size(); }
    const std::vector<Level>& levels() const { return levels_; }

private:
    std::vector<Level> levels_;
    std::map<std::string, size_t, AsciiCaseInsensitiveLess> by_name_;
};

// A prediction may span several changes of the live package set. A partial
// import check is valid only for the revision in which it started.
class StreamProviders {
public:
    enum Result { Pending, Changed, Same };
    template<class Match, class Expired>
    constexpr Result check(uint64_t revision, size_t count, Match matches, Expired expired) {
        if (revision_ != revision) {
            revision_ = revision;
            next_ = 0;
        }
        while (next_ < count) {
            if (!matches(next_)) return Changed;
            ++next_;
            if (next_ < count && next_ % 16 == 0 && expired()) return Pending;
        }
        return Same;
    }

private:
    uint64_t revision_ = 0;
    size_t next_ = 0;
};

// End-of-world transitions run after this tick's latent action visits.
class StreamVisits {
public:
    using Action = StreamingState::Action;
    void begin_tick();
    bool eligible() const { return eligible_; }
    void consume();
    // A flush visits the levels without the stride (GOG 0x00b8bb10, flag 0x01ffbca8).
    void skip_wait() { wait_ = 0; }
    // make_room: a level waits for the memory of the display. Then all that must hide goes before the first clear.
    void select(std::vector<Action>& plan, bool make_room = false);
    bool visit(bool unload, bool ready);
    unsigned counter() const { return counter_; }

private:
    bool eligible_ = true;
    unsigned wait_ = 0, counter_ = 0;
};

struct StreamingEvent {
    int frame = 0;
    std::string level;    // the streaming level's PackageName
    std::string package;
    bool loaded = false;
    bool visible = false;
    size_t actors = 0;    // live actors after the change
};

struct StreamingStats {
    int levels = 0;
    int initial = 0;
    int loaded = 0;
    int transferred = 0;  // story tables installed, before grouped startup and visibility
    int failed = 0;
    int requests = 0;
    int events = 0;
    int actors_added = 0;
    int objects = 0;
    int tags_parsed = 0;
    int tags_failed = 0;
    uint64_t file_bytes = 0;
    uint64_t bytes_read = 0;
    uint64_t export_bytes = 0;
};

class NativeRetention;

// Host tests only: what the same work costs on the console. A host is faster
// by a factor that differs for each step, so its own clock and its own disk
// prove nothing about a deadline. Time in the model moves with the work alone.
struct StreamModel {
    // Ticks from request to result, and the part of its work that a read of bodies does in a tick in which the display
    // reads too. Both use one card and the same cores.
    struct Reader { unsigned bodies = 0, meshes = 0; double shared = 1; };
    std::map<std::string, double> record_us;             // by step, as the log names it
    std::map<std::string, Reader, AsciiCaseInsensitiveLess> reader;
    double now_us = 1;
    unsigned tick = 0, meshes_ready = 0;
    double bodies_left = 0, shared = 1;
    bool display_reads = false;
    void step() {
        ++tick;
        bodies_left -= display_reads ? shared : 1;
    }
};

class Streaming {
public:
    Streaming(Linker& lk, Vm& vm, World& world);
    ~Streaming();

    // A package loader: the scenario supplies the platform's load_package call.
    using Loader =
        std::function<std::unique_ptr<Package>(const std::string& name, std::string* error)>;

    void enable_package_worker(const std::string& directory, const std::string& pack_id);
    void set_loader(Loader loader) { loader_ = std::move(loader); }
    // Optional: whether the player has the package of a level. A request for one that is missing does nothing.
    void set_present(std::function<bool(const std::string&)> present) { present_ = std::move(present); }
    // Appearance assets share the package linker without being adopted as a level.
    bool load_asset_package(const std::string& name);
    bool queue_asset_package(const std::string& name, std::function<void(bool)> completion);
    void set_native_retention(const NativeRetention* manifest) { retention_ = manifest; }
    void set_release_packages(bool on) { release_packages_ = on; }
    // Frees the export bodies of every linked package and closes its file. The
    // collision build is the last reader of the cooked native tails, so the
    // scenario calls this right after it; levels that load later are released
    // as soon as they are adopted.
    void release_package_bytes();
    void set_event_sink(std::function<void(const StreamingEvent&)> sink) {
        sink_ = std::move(sink);
    }

    // Reads WorldInfo.StreamingLevels and every LevelStreamingVolume, and marks
    // the streaming levels whose package is one of `startup_levels` as loaded
    // (the map already adopted their actors).
    bool initialize(const std::vector<std::string>& startup_levels, std::string* err);

    // Frame 0 before World::begin_play routes BeginPlay: applies the starting
    // volume coverage and loads what it requests. With deferred timing the
    // requested packages are linked now (the collision build reads them before
    // their actors are adopted) and the actor adoption/visibility events follow
    // the StreamingQueue rule.
    void level_start();
    // The packages loaded by level_start plus the startup level packages; the
    // scenario builds the collision world from this list once. In deferred
    // mode the preloaded packages are included before their adoption frame:
    // their cooked geometry is already in the linker.
    std::vector<std::string> loaded_levels() const;
    // A movement agent keeps this weak reference so stream-out invalidates it.
    std::weak_ptr<const nav::Level> navigation(const std::string& package) const;
    // One frame before the actor ticks: volume coverage from the view location,
    // pending loads, visibility transitions and the streaming-level flags.
    void tick(int frame);
    void set_view_location(const Vec3& loc);
    // The view the streamer uses before the local player exists (the checkpoint
    // restore point); once the pawn/camera exists its POV wins.
    void set_start_view(const Vec3& loc);
    // Checkpoint start: packages are linked at level_start for the collision
    // build but their actors join the world on the StreamingQueue schedule.
    // False keeps the old synchronous load-on-request path.
    void set_deferred(bool on) { deferred_ = on; }
    bool deferred() const { return deferred_; }
    // Story levels share a provider set. Prepare all rows before BeginPlay,
    // finish actor-dependent bindings before notification, discard on error.
    struct ArrivalHooks {
        using Levels = std::vector<std::string>;
        std::function<void(const Levels&)> prepare, finish, discard;
        std::function<bool(const Levels&, uint64_t)> prepare_step;
        // Optional. Between `prepare` and `finish`: asks another thread for what `finish` will need. False when the
        // time was over before the last of it, then the next tick goes on.
        std::function<bool(const Levels&, uint64_t deadline)> ask;
        // Is all of it there? `wait`: comes back only then, if it can.
        std::function<bool(bool wait)> ready;
    };
    void set_arrival_hooks(ArrivalHooks hooks) { arrivals_ = std::move(hooks); }
    // Zero retains the synchronous story transaction, including checkpoint setup.
    void set_slice_units(unsigned units) { slice_units_ = units; }
    unsigned slice_units() const { return slice_units_; }
    // The most paths of an earlier level that an arriving level still had to enter.
    size_t most_late_paths() const { return most_late_paths_; }
    // A fixed time for each tick.
    void set_slice_time(unsigned microseconds) { slice_us_ = budget_us_ = microseconds; room_end_ = 0; }
    // While the game waits for a level that it asked for, that time rises by 1 ms every 60 ticks, up to this. 0: never.
    void set_wait_rise(unsigned most_us) { wait_most_us_ = most_us; }
    static constexpr unsigned kWaitMostUs = 8000;
    // The share of a tick for a wanted level while a film holds the player. Zero: no difference.
    void set_held_slice_time(unsigned microseconds) { held_slice_us_ = microseconds; }
    // Or the moment, on this object's clock, at which the frame of the coming
    // tick is full. Work for later levels then uses only what is left before it.
    // `wanted_us` is what a level that the game waits for gets, unless the room is nine tenths of it or more.
    void set_tick_end(uint64_t when, unsigned wanted_us = 0) {
        room_end_ = when ? when : 1;
        wanted_us_ = wanted_us;
    }
    unsigned slice_time() const { return slice_us_; }
    // What the last tick had before that moment, at most the longest slice.
    unsigned room() const { return room_us_; }
    uint64_t finished_at() const { return finished_at_; }  // the last tick, on activation_clock()
    void simulate(std::shared_ptr<StreamModel> console) { model_ = std::move(console); }
    bool sliced() const { return slice_units_ && arrivals_.prepare && stock_kismet_actions_; }
    // Bind the display's chapter gate before the first live demand. A host
    // without scenery uses the same protocol with immediate display readiness.
    void set_display_gate(LevelStreamGate& gate) { gate_ = &gate; }
    // Includes private reads, integration and hidden residents until clear.
    // The display may have speculative requests in the same chapter gate.
    bool owns_display_ticket(LevelStreamGate::Ticket ticket) const;
#ifdef AMR_TEST_SWITCHES
    std::vector<size_t> prepare_brushes_for_test(Package& package, const std::vector<Object*>& objects);
    void predict_imports_for_test(std::unique_ptr<Package> package,
        const std::function<void(const std::vector<Object*>&, const std::vector<Object*>&)>& inspect);
    AsyncPackageLoader& stage_mesh_batch_for_test(std::unique_ptr<Package> package);
#endif
    void set_package_files(const std::map<std::string, std::string>& files);
    void add_collision_files(const std::string& level, AsyncPackageLoader::CollisionFiles paths) {
        collision_files_.emplace(level, std::move(paths));
    }
    // A hint does not create a request, a ticket or a loaded level. The hints of
    // one trigger are prepared in the order given. With refresh, use spare time
    // to rebind a requested level if an earlier arrival changed its imports.
    // Resume continues an admitted level's startup on the tick after a costly bind.
    enum class Ahead { Normal, Refresh, Resume };
    bool prepare_after(const std::string& visible, const std::string& target, bool paced = false, Ahead option = Ahead::Normal);
    // The hints for the levels that the rest of the story does not have. Their trigger can stay to the end of the chapter,
    // so a death or a later start would prepare these levels again and keep them.
    void set_passed(std::function<bool(const std::string&)> passed);
    bool preparing() const { return !ahead_.empty(); }
    bool prepared() const;  // all that was begun
    std::shared_ptr<PrivateCollision> take_collision(const std::string& name);
    bool visit_stream_action(bool unload, bool ready);
    // Runs once for the levels that left together, after their collection and
    // before the next arrival is read: the game can free what only they used.
    void set_unloaded_hook(std::function<void()> hook) { unloaded_ = std::move(hook); }
    bool aborted() const { return aborted_; }
    bool checking_departure() const { return bool(detach_); }
    bool arrivals_idle() const {
        return !detach_ && !slice_ && !updating_ && !draining_ && !committing_ && tickets_.empty() &&
               preloaded_.empty() && !queue_.busy() && callback_requests_.empty();
    }
    // Check an entire Continue before changing even its first request.
    bool preflight_unload(const std::string& package, std::string& error) const;
    // Only a complete unload-only transition can share a final GC pass.
    void set_unload_group(std::vector<std::string> packages) {
        unload_groups_.clear();
        unload_groups_.push_back(std::move(packages));
    }
    void set_unload_groups(std::vector<std::vector<std::string>> groups) { unload_groups_ = std::move(groups); }
    // Checkpoint compatibility replays can retain the historical Kismet load path.
    void set_stock_kismet_actions(bool enabled) { stock_kismet_actions_ = enabled; }
    bool stock_kismet_actions() const { return stock_kismet_actions_; }
    // Kismet entries.
    bool request(const std::string& name, bool visible, bool count = true);
    bool release_request(const std::string& name);
    bool level_loaded(const std::string& name) const;
    bool level_visible(const std::string& name) const;
    enum class VisibilityRow { Ready, PackageOrWorldAbsent, NotAssociated, IntegrationPending };
    VisibilityRow visibility_row(const std::string& name) const;
    bool all_loaded(const std::vector<std::string>& names) const;
    bool all_visible(const std::vector<std::string>& names) const;
    bool any_failed(const std::vector<std::string>& names) const;
    bool has_level(const std::string& name) const;
    // Resolve a volume or Kismet reference against WorldInfo membership.
    // A duplicate descriptor can refer to an active package by name.
    const StreamingState::Level* descriptor_level(Object* descriptor) const;
    static uint8_t volume_usage(const Object* volume);

    const StreamingStats& stats() const { return stats_; }
    // Re-reads the loaded packages' read accounting after the collision
    // rebuilds (which read their native tails).
    void refresh_read_stats();
    const StreamingState& state() const { return state_; }
    void begin_checkpoint_restore(const std::vector<CheckpointLevelState>& rows, const Vec3& location,
                                  const std::vector<std::string>& loaded_order);
    const std::vector<std::string>& checkpoint_startup_levels() const { return startup_levels_; }
    void end_checkpoint_restore(const std::vector<CheckpointLevelState>& requests);
    void flush_checkpoint();
    // A flush that script asks for while levels arrive in slices. The PC does
    // it between two world ticks and blocks. The owner of the session gives
    // the same result: it leaves the world alone and calls flush_step once per
    // frame until nothing is left to load, show or hide.
    void request_flush() { flush_pending_ = true; }
    void end_flush() { flush_pending_ = false; }
    bool flush_pending() const { return flush_pending_; }
    bool settled() const;
    void flush_step();
    // Drop private predictions before a script reset. A level already
    // transferred still finishes its integration through flush_step().
    void begin_script_reload();
    // The level that waits for the memory of the display, while some level is still to leave the screen. Else empty.
    const std::string& waits_for_room() const;
    // Nothing leaves, and the display could hold all if it read them again. grant_reload: the loading picture is up.
    bool reload_for_room() const { return gate_->reload_wanted && waits_for_room().empty(); }
    void grant_reload() { gate_->reload_now = true; }
    // While it lives, a tick answers the requests of these levels only. The
    // other requests stay, and go on in slices afterwards.
    class Only {
    public:
        Only(Streaming& stream, const std::vector<std::string>& levels, bool group_startup = false) : stream_(stream) {
            stream.only_ = &levels;
            stream.group_startup_ = group_startup;
        }
        ~Only() { stream_.only_ = nullptr; stream_.group_startup_ = false; }
        Only(const Only&) = delete;
        Only& operator=(const Only&) = delete;

    private:
        Streaming& stream_;
    };
    // Discard the previous route's requests before computing a new restore set.
    void settle_for_restore();

    // Volume coverage for one view point, without changing any state: which
    // streaming levels the LevelStreamingVolumes request loaded/visible there,
    // in StreamingLevels order. The host census tool asks this for a walk of
    // the level; the per-frame path still uses apply_volume_coverage().
    struct Coverage {
        std::string name;
        bool load = false;
        bool visible = false;
    };
    std::vector<Coverage> coverage_at(const Vec3& point) const;
    void record_arrival(int frame, const struct ArrivalTiming& timing);
    std::vector<std::string> activation_report() const;
    void set_owner_log(void (*log)(const char*)) { owner_log_ = log; }
    void record_publication(const std::string& detail) { package_diagnostics_.push_back(detail); }
    void print_summary() const;
    const std::vector<std::string>& log() const { return log_; }

private:
    friend class Linker;
    static bool register_exports(Linker&, std::unique_ptr<Package>, std::vector<Object*>*, std::string*,
                                 bool may_leave = true);
    static bool bind_import(Linker&, size_t index, size_t i, bool batch, bool last,
                            bool& synthesized_function, const Linker* base, Object** provider = nullptr);
    static bool bind_exports(Linker&, size_t index, bool batch);
    static void link_fields(Linker&, size_t index, bool synthesized_function);
    struct Ticket {
        size_t index;
        bool visible;
        std::unique_ptr<Package> package;
    };
    ArrivalHooks arrivals_;
    unsigned slice_units_ = 0, slice_us_ = 0, held_slice_us_ = 60000, room_us_ = 0, wanted_us_ = 0;
    unsigned budget_us_ = 0, wait_most_us_ = 0;
    uint64_t room_end_ = 0, ahead_deadline_ = 0, late_deadline_ = 0, finished_at_ = 0;
    size_t most_late_paths_ = 0;
    unsigned waited_ = 0;          // ticks since the game began to ask for levels
    double navigation_us_ = 0;     // per export, as measured on the last level
    void open_slice(bool held, bool wanted);
    std::shared_ptr<StreamModel> model_;
    uint64_t clock() const;
    bool expired(uint64_t deadline) const { return deadline && clock() >= deadline; }
    void charge(const char* step, unsigned records);
    StreamVisits visits_;
    struct Slice;
    std::unique_ptr<Slice> slice_;
    std::deque<std::unique_ptr<Slice>> ahead_;  // private work, the soonest level first
    struct Hint {
        size_t trigger, target;
        bool paced;
        Ahead option;
        bool attempted = false, asked = false, shown = false, passed = false;
        int since = -1;  // the trigger is there
    };
    std::vector<Hint> hints_;
    std::function<bool(const std::string&)> passed_;
    std::set<size_t> cold_;  // cannot be prepared ahead: read when their turn comes
    uint64_t slice_deadline_ = 0, wanted_deadline_ = 0;
    bool player_held_ = false;  // this tick, by a film that locks movement and view
    bool long_tick_ = false;    // a wanted level took more than the normal share for it
    bool film_holds_player() const;
    std::unique_ptr<AsyncPackageLoader> mesh_worker_;
    void discard_preparation(size_t at, const char* reason);
    void discard_preparations(const char* reason);
    void release_reader(const Slice& job);
    bool rooted(const Slice& job) const;
    StreamProviders::Result check_admission(Slice& job, uint64_t deadline) const;
    void admit(Slice& job);
    void restart_slice(const char* reason);
    std::unique_ptr<Slice> unbind(Slice& job);
    uint64_t patience_deadline(const Slice& job);
    void note_requests(const std::vector<StreamingState::Action>& actions);
    void prepare_ahead();
    void note_reads();
    void advance_private(Slice& job, unsigned& units, uint64_t deadline, bool patient = false);
    LevelStreamGate host_gate_;
    LevelStreamGate* gate_ = &host_gate_;
    std::map<std::string, std::string, AsciiCaseInsensitiveLess> files_;
    std::map<std::string, AsyncPackageLoader::CollisionFiles, AsciiCaseInsensitiveLess> collision_files_;
    std::map<size_t, LevelStreamGate::Ticket> resident_;
    void cancel_slice();
    void restrict_actions(std::vector<StreamingState::Action>& actions) const;
    void update_slice(std::vector<StreamingState::Action>& actions, bool held);
    bool transfer_slice(unsigned remaining, uint64_t deadline);
    void settle_paths();
    void track_transfer(bool layouts_changed);
    void keep_late_bodies(Package& package, const std::vector<size_t>& kept);
    void publish_slice(unsigned remaining, uint64_t deadline = 0);
    void ask_ahead(Slice& job, const ArrivalHooks::Levels& levels, uint64_t deadline);
    bool startup_ready(Slice& job, const ArrivalHooks::Levels& levels, uint64_t deadline);
    void log_slice(const char* step, const std::string& name, unsigned units, uint64_t start);
    void note_step(const char* work, const std::string& name);

    std::function<void()> unloaded_;
    bool level_left_ = false;  // since unloaded_ ran last
    void settle_departures(bool sliced);
    uint64_t arrival_revision_ = 0;
    std::vector<Ticket> tickets_;
    struct CallbackRequest {
        std::string name;
        bool load, visible, count;
    };
    std::vector<CallbackRequest> callback_requests_;
    bool has_ticket(const StreamingState::Level* row) const;
    bool apply_request(const std::string& name, bool visible, bool count);
    void release_arrivals();
    bool updating_ = false, draining_ = false, aborted_ = false;
    bool flush_pending_ = false;
    const std::vector<std::string>* only_ = nullptr;
    bool group_startup_ = false;
    bool cancelled_ = false, committing_ = false;
    size_t stage_arrivals(const std::vector<StreamingState::Action>& actions, size_t first);
    void advance_arrivals(bool drain);
    void commit_arrivals();
    void publish_arrivals();
    void check_arrivals() const;
    void update_streaming(int frame);
    struct Volume {
        Object* actor = nullptr;
        std::vector<std::string> levels;
        // Local-space convex half-spaces: W + Nx*X + Ny*Y + Nz*Z <= 0 inside.
        struct Plane {
            float w = 0.f;
            float n[3] = {0.f, 0.f, 0.f};
        };
        // One half-space set per BrushAggGeom convex element; the volume is
        // their union (UBrushComponent point checks test each element).
        std::vector<std::vector<Plane>> elems;
        Vec3 location{0.f, 0.f, 0.f};
        Rot3 rotation{0, 0, 0};
        float scale = 1.f;
        uint8_t usage = 0;
        bool has_geometry = false;
    };

    struct LevelObject {
        Object* streaming = nullptr;  // the Engine.LevelStreaming object
        Object* level = nullptr;      // Engine.Level once loaded
    };

    // The exports of a package linked before its actors are adopted (deferred
    // checkpoint start). The collision build reads the package bytes while the
    // level is still not in the world.
    struct Preload {
        Package* package = nullptr;
        Object* level = nullptr;
        std::vector<Object*> actors;
        std::vector<Object*> objects;
        bool adopted = false;
        std::shared_ptr<const nav::Level> navigation;
        std::shared_ptr<PrivateCollision> collision;
    };

    std::shared_ptr<const nav::Level> compile_navigation(const Package& package);
    std::map<std::string, std::shared_ptr<const nav::Level>, AsciiCaseInsensitiveLess> navigation_;
    void bind();
    using PackageNames = std::set<std::string, AsciiCaseInsensitiveLess>;
    bool read_levels(const PackageNames& startup, std::string* err);
    void read_volumes();
    void apply_volume_coverage();
    bool preload_level(size_t index);
    void gather_actors(Preload& pre);
    bool adopt_preloaded(size_t index);
    void finish_load(size_t index);
    void load_level(size_t index);
    struct Collection {
        std::vector<std::string> packages;
        ObjectSet objects;
    };
    void unload_level(size_t index, Collection* batch);
    void publish_unload(size_t index);
    std::unique_ptr<Linker::DetachPlan> detach_;
    size_t detaching_ = SIZE_MAX;
    bool clear_member(size_t index, bool incremental);
    void publish_requests();
    void collect(Collection& batch, DepartureTimes* times = nullptr);
    std::vector<std::vector<std::string>> unload_groups_;
    void apply_visibility(size_t index, bool visible);
    void write_flags(size_t index);
    void emit(int frame, size_t index, bool loaded, bool visible);
    Vec3 view_location() const;
    bool point_in_volume(const Volume& v, const Vec3& p) const;
    void note(const std::string& text);
    Object* find_object(const std::string& path) const;

    Linker& lk_;
    Vm& vm_;
    World& world_;
    Loader loader_;
    std::function<bool(const std::string&)> present_;
    std::vector<std::pair<std::string, std::function<void(bool)>>> pending_assets_;
    std::unique_ptr<AsyncPackageLoader> package_worker_;
    std::unique_ptr<Package> load_package(const std::string& name, std::string* error);
    struct ActivationSample { int frame; uint64_t us; bool work; };
    std::vector<ActivationSample> activation_us_;
    std::vector<std::string> package_diagnostics_;
    void (*owner_log_)(const char*) = nullptr;
    std::map<size_t, ArrivalProfile> departures_;
    void report_owner(const char* event, size_t index, const ArrivalProfile& profile);
    uint64_t activation_work_ = 0;
    const NativeRetention* retention_ = nullptr; // Scenario owns it.
    bool release_packages_ = false;
    bool release_after_load_ = false;
    bool initialized_ = false;
    bool stock_kismet_actions_ = false;
    bool level_started_ = false;
    bool checkpoint_boot_ = false;
    std::vector<std::string> checkpoint_loaded_order_;
    bool deferred_ = false;
    int frame_ = 0;
    Vec3 view_{0.f, 0.f, 0.f};
    bool view_override_ = false;
    Vec3 start_view_{0.f, 0.f, 0.f};
    bool has_start_view_ = false;

    StreamingState state_;
    StreamingQueue queue_;
    std::map<std::string, LevelObject> objects_;
    std::map<std::string, Preload> preloaded_;
    std::vector<std::string> startup_levels_;
    PackageNames startup_packages_;
    std::vector<Volume> volumes_;
    StreamingStats stats_;
    std::vector<std::string> log_;
    std::function<void(const StreamingEvent&)> sink_;

    // Property offsets read once from the engine classes.
    struct Refs {
        Property* package_name = nullptr;
        Property* loaded_level = nullptr;
        Property* should_load = nullptr;
        Property* should_visible = nullptr;
        Property* is_visible = nullptr;
        Property* load_pending = nullptr;
        Property* unload_pending = nullptr;
        Property* should_block = nullptr;
        Property* requested_unload = nullptr;
        Property* streaming_levels = nullptr;
        Property* b_disabled = nullptr;
        Property* collision_component = nullptr;
        Property* brush_agg_geom = nullptr;
        Property* convex_elems = nullptr;
        Property* face_plane = nullptr;
        Property* editor_volumes = nullptr;
    } refs_;
};

// Host hooks, the same shape as the Kismet ones: the scenario creates the
// instance, World::begin_play calls streaming_level_start, World::tick calls
// streaming_tick and the Kismet natives reach streaming_instance().
// The scenario keeps the returned owner alive until the world is torn down.
std::unique_ptr<Streaming> register_streaming(Vm& vm, World& world, Streaming::Loader loader,
                                              bool release_packages);
Streaming* streaming_instance();
void streaming_level_start();
void streaming_tick(int frame);
void streaming_print_summary();

}  // namespace amr
