#pragma once
#include "core/perf.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/drawn_poses.h"
#include "core/host_checks.h"
#include "core/me_post.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/scene_binding.h"
#include "vita/alice_file.h"
#include "vita/body_shadow.h"
#include "vita/me_audio_bridge.h"
#include "vita/me_aircraft.h"
#include "vita/me_characters.h"
#include "vita/me_crowd_draw.h"
#include "vita/me_mark_draw.h"
#include "vita/me_mesh_level.h"
#include "vita/mesh_shapes.h"
#include "vita/npc_cull.h"

namespace amr::vita {

struct FrameRecord;
// The clock between the parts of Sp01VitaCharacters::capture. tools/me_auto_player counts instead.
inline uint64_t (*capture_clock)() = perf::bench_now;
class FramePipeline;

// Immutable inputs for one render dispatch. With `bones`, the lanes skin the
// mesh's lines straight into `out`. Otherwise NPCs skin into their CPU cache
// before upload, and a null palette means the cache already holds this pose.
struct Sp01SkinSegment {
    const AliceMesh* mesh;
    const std::vector<Mat4>* palette;
    const std::vector<float>* normals;
    AliceDrawVertex* out;
    AliceDrawVertex* cache;
    const SkinPalette* bones = nullptr;
};

struct Sp01SkinBatch {
    const Sp01SkinSegment* segments;
    size_t count;
    std::atomic<size_t> next{0};
    void run_lane();
    // Both lanes, then the join. `beside` is one job that shares nothing with
    // the skin: the second lane runs it before its first chunk, or the calling
    // lane after its last one when the second lane has not started by then.
    // Each lane then takes its part of the people in the street.
    void run(SkinWorkers& workers, const std::function<void()>* beside = nullptr, MeCrowdDraw* people = nullptr);
};

// Retain the current scene while a streaming exchange is incomplete.
// The zone to draw. `active` is the last checkpoint, which the chapters after SP01b use. `quiet` says that no level
// has moved for a while, so an absent level that nothing asks for is not on its way.
int committed_render_zone(const campaign::ChapterSpec& chapter, const StreamingState& state, int current,
                          const campaign::Checkpoint* active = nullptr,
                          const campaign::Levels& volume_packages = {}, bool quiet = false);
// The zone whose levels the story asks for while `current` is drawn, or -1. Of
// the zones with such a level, the one that is nearest to complete.
int arriving_zone(const campaign::ChapterSpec& chapter, const StreamingState& state, int current);

// Direct boot remains opt-in via live.flag in each chapter's stage.
bool chapter_live_flag_present(const std::string& root, const std::string& chapter);
bool sp01_live_flag_present(const std::string& root);

struct Sp01VitaOptions {
    // Root keeps the existing game/{Engine,TdGame}/{Config,Localization} layout.
    std::string root;
    // Empty selects sp01_z0 for Edge, otherwise the chapter folder. Tests pass the
    // cook output explicitly because it must not be written into the GOG tree.
    std::string stage;
    std::string language = "FRA";
    bool hud = true;
    std::string chapter = "SP01a";
    bool continue_to_next = false;
    // Vm::set_strict. The program of the player turns it off.
    bool strict_scripts = true;
    // A preload hint only. resume_checkpoint still validates and restores the save.
    std::string audio_checkpoint;
    // Where the mixer says which voices can be heard, for a record. It must outlive the session.
    AudioHeardRing* heard = nullptr;
};

enum class Sp01RenderZone { Zone0, Zone2 };

struct Sp01VitaTelemetry {
    std::vector<std::string> active_maps;
    std::vector<std::string> visible_maps;
    std::vector<std::string> pending_loads;
    std::vector<std::string> pending_unloads;
    size_t mover_bindings = 0;
    size_t resolved_movers = 0;
    size_t visible_movers = 0;
    size_t pt1_resident = 0;
    size_t pt2_arrivals_resident = 0;
    uint64_t linker_graph_bytes = 0;
    uint64_t collision_bytes = 0;
    uint64_t movement_volume_bytes = 0;
    uint64_t audio_frames_submitted = 0;
    uint64_t audio_frames_queued = 0;
    int audio_voices = 0;
    std::string checkpoint;
    Sp01RenderZone active_zone = Sp01RenderZone::Zone0;
    int active_zone_index = 0;
    bool pending_zone_swap = false;
    size_t zone_mover_bindings = 0;
    size_t zone_resolved_movers = 0;
};

enum class Sp01NpcMeshKind {
    Celeste,
    PatrolCop,
    PatrolCopHead4,
    PatrolCopHead5,
    Swat,
    Helicopter,
    Bag,
    Pigeon,
    Kate,
    HelicopterGunner,
    PatrolCopRiot,  // the officer with a shotgun
    Cast,  // a character known only from cast.list
    Prop,  // a small object known only from cast.list
    Listed,  // a man known only from bodies.list
};

// One live actor currently occupying a skinnable NPC slot. `mesh` indexes the
// dense `npcs` vector; use npc_mesh_kind()/npc_mesh_name() for its rig identity.
struct Sp01LiveNpc {
    Object* actor = nullptr;
    Object* component = nullptr;
    int mesh = -1;
    Sp01NpcMeshKind kind = Sp01NpcMeshKind::Celeste;
    Mat4 placement;
    float distance_sq = 0;
    bool visible = false;
    bool live_pose = false;
    bool fallback_pose = false;
    bool matinee = false;
    int level = 0;  // of `mesh`, as the distance asks
    // The vertices are in world space and some frames old. With `carried` the renderer moves them
    // by `carry`, from the place of that skin to the place of now.
    bool carried = false;
    Mat4 carry;
    float red = 0;  // Runner Vision on this body, 0 to 1
};

// Who gets one of `rows` rows of the renderer, as indices in ascending order. First those who reach
// the picture, the nearest before the others, then those who have a row already. A row changes hands
// only for somebody in the picture, and between two of them only when he is a fifth nearer.
struct RowClaim {
    bool in_picture = false, holds = false, shown = false;
    float distance_sq = 0;
};
std::vector<size_t> choose_rows(const std::vector<RowClaim>& claims, size_t rows);

// The motion of a rigid body from one place and rotation to another, for points in world space.
Mat4 rigid_carry(Vec3 from, const Rot3& from_rot, Vec3 to, const Rot3& to_rot);

// Build the paths of the meshes and look at the fields of the classes again in each search for the drawn
// actors, as before. npc_scan_slow.flag on the console, ME_NPC_SCAN_SLOW on the host.
extern bool npc_scan_slow;

// Pose every placed object that plays a looping clip, also out of view, as before.
// prop_clips_slow.flag on the console, ME_PROP_CLIPS_SLOW on the host.
extern bool prop_clips_slow;
extern bool distant_levels;

// What a search for the drawn actors knows from the one before. Every actor is still read as it is now.
class NpcScan {
public:
    // Call first. Classes leave memory only with a package.
    void begin(uint64_t binding_revision);
    // Whether actors of this class can be drawn. `ask` runs once per class.
    template <class Ask> bool possible(const Class* cls, Ask ask) {
        if (last_.cls != cls) {  // actors of one class often follow one another
            last_ = classes_[slot(cls)];
            if (last_.cls != cls) add(last_ = {cls, ask()});
        }
        if (kChecking) check(last_.possible == ask());
        return last_.possible;
    }
    // The path of a mesh in lower case, empty without one. The names are compared each time.
    const std::string& path(const Object* mesh);

private:
    struct Row { const Class* cls = nullptr; bool possible = false; };
    struct Path { std::vector<Name> names; std::string lower; };
    std::vector<Row> classes_ = std::vector<Row>(512);  // open addressing, a power of two
    Row last_;
    size_t used_ = 0;
    std::unordered_map<const Object*, Path> paths_;
    uint64_t revision_ = ~uint64_t(0);
    size_t slot(const Class* cls) const;
    void add(const Row& row);
#if ME_HOST_CHECKS
    static const bool kChecking;  // ME_CHECK_NPC_SCAN=1
#else
    static constexpr bool kChecking = false;
#endif
    static void check(bool same);
};

// SP01 first-person and NPC rig capture. Faith remains required once load() is
// requested. Celeste, the factory cops and the helicopter are optional cooked
// assets; missing rigs are simply not bound, while incomplete pairs are
// reported instead of silently drawing the wrong skeleton.
class Sp01VitaCharacters {
public:
    static constexpr size_t kMaxLiveBots = 8;
    static constexpr size_t kMaxLiveNpcs = 10;  // shared by live and cinematic actors
    static constexpr size_t kNpcSkinBudget = 3;
    // The local view and a full squad must not displace a body or a
    // cinematic actor. Older packs without weapons use just the body rows.
    static constexpr size_t kPlayerWeapon = kMaxLiveNpcs;
    // Small animated objects of a cinematic (a sheet of paper, flags) have
    // rows of their own, so that they never displace a character.
    // A shield is in the other hand of a man who has a weapon too. Its rows have no size in a chapter without one.
    static constexpr size_t kFirstShield = kPlayerWeapon + 1 + kMaxLiveBots;
    static constexpr size_t kMaxShields = 2;  // the most that one zone of the game makes
    static constexpr size_t kFirstProp = kFirstShield + kMaxShields;
    static constexpr size_t kLargeWeaponRows = 1;
    // A body that is larger than the others and that at most so many men of a zone have gets one row, the first.
    static constexpr int kRareMen = 3;
    static constexpr size_t kMaxProps = 40;
    static constexpr size_t kPropVertices = 1200;
    static constexpr size_t kMaxDraws = kFirstProp + kMaxProps;
    void cache_prop_bounds(bool enabled) { cache_prop_bounds_ = enabled; }
    // Before load(). Split keeps the 52-byte vertices, their kernel and the
    // CPU copy of every skinned body. Both layouts give the same picture.
    void skin_layout(SkinLayout layout) { skin_layout_ = layout; }
    SkinLayout skin_layout() const { return skin_layout_; }
    // Before load(). Never read the lighter levels: every body keeps its detailed mesh.
    void full_meshes(bool enabled) { full_meshes_ = enabled; }
    // Before load(). For a renderer that lives through several zones: every
    // weapon of the pack is read at load(), and no row of `npcs` moves later.
    void keep_weapons(bool enabled) { keep_weapons_ = enabled; }
    int draw_mesh(size_t slot) const;
    // The detailed mesh that `mesh`, as given by draw_mesh, is a level of.
    int base_mesh(int mesh) const;
    // The live mesh component in a row, or null.
    const Object* draw_component(size_t slot) const;
    // Owner of a prop row. Its light must be sampled again when this changes.
    const Object* prop_component(size_t slot) const;
    // What the renderer last took from a row. The light of a row is sampled once, for the man, the
    // weapon or the prop in it: take_row says when there is another one, and keeps the light when only
    // the level of detail changes.
    struct TakenRow {
        int mesh = -1;
        const Object* component = nullptr;
        uint64_t made = 0;   // which dropped weapon: the address of one that went can come back
        bool rests = false;  // a dropped weapon: where it lies has another light than the hand it left
    };
    bool take_row(size_t slot, TakenRow& taken, bool* keep_light) const;
    static constexpr size_t kMaxDropped = 4;
    size_t dropped_rows = kMaxDropped;  // a test lowers it, as armed guards in the picture do
    // Where the picture has a dropped weapon.
    Vec3 dropped_place(const Object* component) const {
        for (const auto& own : dropped_)
            if (own.drawn && own.pose.component() == component) return {own.pose.placement.m[12], own.pose.placement.m[13], own.pose.placement.m[14]};
        return {};
    }
    // Null when the vertices of this row are already in their place.
    const Mat4* draw_carry(size_t slot) const;
    // How red a weapon is, 0 to 1: the sign that she can take it. 0 for every other row.
    float draw_red(size_t slot) const;
    // The light of the levels on the body, the weapon or the prop of a slot; null for the constant of before.
    const CharacterShade* draw_shade(size_t slot) const;
    const PlayerShade& player_light() const { return player_shade_; }
    // The shadow that the body or the weapon of a slot throws on the floor, and the slot of the body that it belongs to.
    // Null for most: people_shadows is off, no lamp makes one, no floor is near, or four others are nearer.
    const BodyShadow* draw_shadow(size_t slot, size_t* body = nullptr) const;
    const MeshShapes& arm_shapes() const { return arm_shapes_; }
    // Bots and cinematic actors with a mesh that this pack cannot draw, one line each.
    // Anything here is missing from the picture.
    const std::vector<std::string>& undrawn() const { return undrawn_; }
    std::vector<size_t> draw_capacities() const;
    // Without weapons.list every weapon row takes the largest weapon.
    void size_weapon_rows(const std::string& dir);

    // `zone` lists the levels of the zone to draw, or is null for all in memory.
    bool load(World& world, const std::string& dir, std::string& error, const campaign::Levels* zone = nullptr);
    // The meshes of the armed templates stay for the whole chapter. A weapon that
    // only the bots of one zone hold comes and goes with that zone. Call this
    // between two renderers: it changes the tail of `npcs`, the weapons and the
    // levels. With keep_weapons() only the first call does.
    bool load_weapons(World& world, const std::string& dir, const campaign::Levels* zone, std::string& error);
    bool capture(World& world, FrameRecord* cost = nullptr);
    bool first_person_visible() const { return first_person_visible_; }
    const MeAircraftSurface& aircraft() const { return aircraft_; }
    bool skin(AliceDrawVertex* arms, AliceDrawVertex* legs, AliceDrawVertex* npc);
    // With alternate storage, each row owns two streams. Only the last
    // submitted stream may still be in flight. Reset on storage replacement.
    struct NpcSkinSlot {
        struct Row {
            AliceDrawVertex* output = nullptr;
            uint64_t serial = 0;

            AliceDrawVertex* select(AliceDrawVertex* a, AliceDrawVertex* b, uint64_t pose) const {
                if (!a || !b || a == b) return nullptr;
                if (pose && pose == serial && (output == a || output == b)) return output;
                return output == a ? b : a;
            }
        };
        Row rows[kMaxDraws]{};
    };
    bool skin_multi(AliceDrawVertex* arms, AliceDrawVertex* legs,
                    AliceDrawVertex* const* npc_outputs, size_t npc_output_count,
                    NpcSkinSlot* retained = nullptr, AliceDrawVertex* const* alternate = nullptr,
                    const std::function<void()>* beside = nullptr);  // Sp01SkinBatch::run
    bool npc_available() const { return !npc_rigs_.empty(); }
    size_t npc_mesh_count() const { return npc_rigs_.size(); }
    size_t weapon_mesh_count() const { return weapon_exports_.size(); }
    size_t live_npc_count() const { return live_npcs_.size(); }
    size_t last_npc_skin_vertices() const { return last_npc_skin_vertices_; }
    size_t last_npc_bodies() const { return last_npc_bodies_; }  // drawn, skinned again or not
    size_t last_npc_upload_vertices() const { return last_npc_upload_vertices_; }
    uint64_t npc_skin_serial(size_t index) const { return npc_runtime_[index].skinned_serial; }
    const Sp01LiveNpc& live_npc(size_t index) const { return live_npcs_[index]; }
    const std::vector<Sp01LiveNpc>& live_npcs() const { return live_npcs_; }
    Sp01NpcMeshKind npc_mesh_kind(size_t mesh) const;
    const std::string& npc_mesh_name(size_t mesh) const;
    int bot_rig(const std::string& body, const std::string& head) const;
    int helicopter_rig(const std::string& body) const;

    // The people in the street, null without crowd.flag. Give them their vertices before skin_multi().
    MeCrowdDraw* people() const { return people_.get(); }
    // The marks of shots, null without marks.tsv.
    MeMarkDraw* marks() const { return marks_.get(); }

    AliceMesh upper;
    std::vector<AliceMesh> parts, npcs;
    std::vector<uint8_t> visible;

private:
    friend struct Sp01SkinPoses;  // tools/me_route_draws.h records the palettes and the levels
    friend struct Sp01LevelTrace;
    struct NpcRig {
        Sp01NpcMeshKind kind;
        std::string mesh_file;
        std::string anim_file;
        AliceAnim anim;
        bool has_anim = false;
        int glass_bone = -1;
        NpcSphere bounds;  // bind pose, props only
    };
    // Bounds of what is drawn and its level. A pose that waits for its turn
    // keeps its bounds, and still changes level when the camera moves.
    struct Level {
        const Object* component = nullptr;
        MePhysicsBounds physics;
        NpcSphere bounds;
        int drawn = 0;
    };
    struct NpcRuntime {
        std::unique_ptr<RetainedPose> retained_pose;
        std::vector<BoneXform> pose;
        std::vector<Mat4> palette;
        std::vector<float> normals;
        std::vector<AliceDrawVertex> cached;
        SkinPalette bones;  // of the pose in skinned_serial, to fill another stream
        MeWeaponPose weapon, shield;
        uint64_t pose_serial = 0;
        uint64_t skinned_serial = 0;
        double next_capture = 0;
        bool selected = false;
        bool needs_refresh = true;
        bool component_pose = false;
        Level body, gun;
        uint64_t gun_serial = 0;
        int gun_level = 0;  // what its row had room for: gun.drawn or lighter
        int body_level = 0;  // the same for the body
        bool relevel = false;  // the same bones move another level
        Vec3 skin_at{};
        Rot3 skin_rot{};
    };

    struct WeaponDraw {
        MeWeaponPose* pose = nullptr;
        int mesh = -1;
        uint64_t serial = 0;
        size_t row = kMaxLiveNpcs;
        bool rests = false;
        uint64_t made = 0;
    };
    // Dropped weapons take the last free rows of the weapons. The policemen come first and fill theirs from the first.
    struct Dropped {
        uint64_t made = 0;  // which weapon, 0 for none
        Object* actor = nullptr;  // of the last capture: only while `drawn`
        MeWeaponPose pose;
        Level level;
        uint64_t serial = 0;
        size_t row = 0;  // of weapons_
        int shown = 0;   // the level that its row had room for
        bool drawn = false;
    };
    std::array<Dropped, kMaxDropped> dropped_;
    void capture_dropped(World& w, size_t guns);
    void weapon_not_drawn(const Object* weapon, const Object* asset, const char* why);
    int weapon_mesh_of(const Object* asset, size_t bones, const Object* weapon);
    struct WeaponCache {
        std::vector<AliceDrawVertex> vertices;
        uint64_t serial = 0;
    };
    std::array<WeaponCache, kMaxLiveBots + kMaxShields> weapon_cache_;
    MeWeaponPose player_weapon_;
    std::vector<MeWeaponExport> weapon_exports_;
    std::vector<size_t> weapon_rows_;  // vertices that fit in each weapon row, the player's first and the shields last
    std::vector<size_t> body_rows_;    // and in each body row
    std::vector<MeCookedBody> bodies_;  // bodies.list
    void size_body_rows();
    int body_men(size_t rig) const;
    void seat_large_body();
    bool keep_weapons_ = false;
    std::vector<const Object*> undrawn_weapons_;  // already in undrawn_
    std::array<WeaponDraw, 1 + kMaxLiveBots + kMaxShields> weapons_{};
    void capture_weapons(World& w, Object* player_mesh);

    // npcs holds the rigs, the weapons, then the lighter levels of both.
    struct MeshLevels {
        int first = -1;  // level 1
        std::vector<AliceLevelRule> rules;
    };
    std::vector<MeshLevels> levels_;
    LevelView level_view_;
    std::vector<BoneXform> level_pose_;
    bool full_meshes_ = false;
    bool load_levels(size_t row, const std::string& detailed, std::string& error);
    int level_mesh(int mesh, int level) const { return level ? levels_[size_t(mesh)].first + level - 1 : mesh; }
    bool bind_level(World& w, Level& level, Object* component, int mesh) const;
    void measure(World& w, Level& level, Object* component, int mesh, const std::vector<BoneXform>& pose,
                 const Mat4& placement) const;
    bool choose_level(Level& level, int mesh) const;

    // One line of cast.list. No Matinee moves a placed actor: it loops its
    // own clip, and the mesh import basis comes from the list.
    struct CastActor {
        int rig = -1;
        int clip = -1;
        bool placed = false;
        size_t dedicated_row = kMaxProps;
        float rate = 1;
        Vec3 origin;
        Rot3 rotation;
        NpcSphere reach;  // holds every frame of the clip
    };
    struct PropActor {
        Object* actor;
        Object* component;
        int mesh;
        const CastActor* placed;
        Mat4 last_frame;
        NpcPoseBounds bounds;
        std::vector<BoneXform> last_pose;
    };
    struct PropDraw {
        float red = 0;
        const Object* component = nullptr;
        int mesh = -1;
        int level = 0;  // absolute mesh rows move when the weapon set changes
        std::vector<Mat4> palette;
        std::vector<float> normals;
        SkinPalette bones;
        uint64_t serial = 0;
    };
    bool cache_prop_bounds_ = true;
    SkinLayout skin_layout_ = SkinLayout::Lines;
    std::vector<PropActor> props_;
    // By slot. The light follows the body in every tick, also in one that keeps the vertices.
    struct Shade { bool lit = false; CharacterShade shade; };
    std::array<Shade, kMaxDraws> shades_;
    PlayerShade player_shade_;
    void capture_light(World& w, Object* arms);
    static constexpr size_t kMaxShadows = 4;
    std::array<BodyShadow, kMaxLiveNpcs> shadows_;
    void capture_shadows(World& w);
    // Ordinary props share the first rows. Each oversized placed actor owns one
    // of the last rows, sized at load even if the actor starts hidden.
    size_t shared_prop_rows_ = kMaxProps;
    std::array<PropDraw, kMaxProps> prop_draws_;
    std::vector<Mat4> prop_palette_;
    // Level and export number of a cinematic actor, to its rig.
    bool has_cast_rows_ = false;
    std::map<std::pair<std::string, int>, CastActor> cast_;
    // What the factories of the levels make, by its mesh.
    std::map<std::string, CastActor> made_;
    std::vector<AliceAnim> cast_clips_;
    std::vector<BoneXform> prop_pose_;
    std::vector<std::string> undrawn_;
    bool load_cast(const std::string& dir, const campaign::ChapterSpec* chapter, std::string& error);
    void note_undrawn(const Object* actor, const Object* mesh, const char* why);
    void capture_props(World& w, const Frustum* frustum, const Vec3& anchor);

    struct StageVisibility {
        Object* component;
        bool hidden;
    };
    std::vector<StageVisibility> stage_visibility_;
    MeAircraftSurface aircraft_;
    std::vector<NpcRig> npc_rigs_;
    std::vector<Sp01LiveNpc> live_npcs_;
    std::vector<NpcRuntime> npc_runtime_;
    size_t npc_cursor_ = 0;
    size_t last_npc_skin_vertices_ = 0, last_npc_bodies_ = 0;
    size_t last_npc_upload_vertices_ = 0;
    uint64_t pose_serial_ = 0;
    bool first_person_visible_ = false;
    std::vector<BoneXform> next_pose_;
    std::vector<BoneXform> pose_;
    std::unique_ptr<MeCrowdDraw> people_;
    std::unique_ptr<MeMarkDraw> marks_;
    DrawnPoses drawn_;  // writes to pose_, to the poses of npc_runtime_ and to those of people_
    Mat4 placement_;
    std::vector<Mat4> palette_;
    std::vector<float> normals_;
    SkinPalette bones_;
    MeshShapes arm_shapes_;  // of `upper`
    std::vector<ActiveMorph> active_shapes_;
    std::unique_ptr<SkinWorkers> workers_;
    uint64_t revision_ = ~uint64_t(0);
    NpcScan scan_;
    // Every guard that this pack can draw, when they are more than their rows. The rows of the guards
    // stand together in live_npcs_.
    std::vector<Sp01LiveNpc> guards_;
    size_t first_guard_ = 0, guard_rows_ = 0;
    struct PictureView {
        bool camera = false;
        Frustum frustum{};
        Vec3 anchor{};
    } picture_;
    bool in_frustum(World& w, const Sp01LiveNpc& row, Vec3 at, float distance_sq, const Mat4* frame) const;
    std::vector<size_t> choose_guards(World& w, std::vector<Sp01LiveNpc>& guards, const std::vector<Sp01LiveNpc>& holders,
                                      size_t rows) const;
    RowClaim claim_row(World& w, Sp01LiveNpc& guard, bool holds) const;
    void share_guard_rows(World& w);
    int npc_rescan_frames_ = 0;
    void bind_npcs(World& world, bool force = false);
};

// Trial switch: look for the scene files and resolve a copy of the movers at
// every zone change, as before.
extern bool zone_commit_slow;

// Owning SP01 story adapter. It keeps the boot order in one place so the
// renderer entry point only selects this object instead of SP00 and forwards
// pad/camera/binding calls. The adapter is platform-neutral except for the
// audio port bridge, whose host tests use the usual audio_out stub.
class Sp01VitaSession {
public:
    // The bridge of the program, whose port plays on from world to world; without one the session has its own.
    explicit Sp01VitaSession(MeAudioBridge* shared = nullptr)
        : own_audio_(shared ? nullptr : std::make_unique<MeAudioBridge>()), audio_(shared ? *shared : *own_audio_) {}
    ~Sp01VitaSession();
    Sp01VitaSession(const Sp01VitaSession&) = delete;
    Sp01VitaSession& operator=(const Sp01VitaSession&) = delete;

    // Boots, prepares collision/streaming/natives, creates the optional HUD and
    // binds localized audio. Login is start(), so a boot failure never leaves a
    // half-signed-in player behind. A failed object is not reusable.
    bool boot(const Sp01VitaOptions& options, std::string& error);
    bool start(std::string& error);
    bool advance_to_playable_start(std::string& error);
    bool resume_checkpoint(const std::string& name, std::string& error);
    bool started() const { return started_; }

    bool tick_pad(const PadSample& sample);
    bool player_view(PlayerCameraPOV& view, std::string& error) const;
    float near_clip() const;
    MeHudAction press_hud(MeHudKey key);
    void tick_hud(float dt);

    void set_checkpoint_observer(sp01::Session::CheckpointObserver observer);
    void set_stream_observer(std::function<void(const StreamingEvent&)> observer);
    void poll_stream_events();

    // SceneBindingPlan remains owned by the renderer because it is compiled
    // against that scene's immutable draw list. The adapter supplies the live
    // world and streaming state, and validates the loaded binding count instead
    // of SP00's fixed 29-mover gate.
    const std::vector<SceneBindingState>& sync_bindings(SceneBindingPlan& plan);
    const std::vector<SceneBindingState>* capture_snapshot(SceneBindingPlan& plan, FramePipeline& render,
                                                           std::string& error, FrameRecord* cost);
    bool bindings_complete() const;
    Sp01RenderZone active_zone() const {
        return active_zone_ == 2 ? Sp01RenderZone::Zone2 : Sp01RenderZone::Zone0;
    }
    int active_zone_index() const { return active_zone_; }
    int target_zone_index() const;
    std::string zone_scene_path(int zone) const;
    std::string zone_texture_dir(int zone) const;
    std::string zone_audio_dir(int zone) const;
    // Leaves the plan bound to the live movers, so the next view does not
    // resolve them again. The const form checks a copy.
    bool commit_zone_swap(int zone, SceneBindingPlan& plan, std::string& error);
    bool commit_zone_swap(int zone, const SceneBindingPlan& plan, std::string& error);
    std::string chapter_id() const { return chapter_ ? chapter_->id : "SP01a"; }
    bool chapter_transition_pending() const;
    // True from the first request to retire Pt1, before the blocking
    // package teardown. pending_zone_swap waits for all the Pt2 arrivals.
    bool leaving_first_zone() const;
    bool pending_zone_swap() const;
    // Explicit qualification path only. Streaming still runs in the normal frame loop.
    bool begin_pt2_probe(std::string& error);
    bool finish_pt2_probe(std::string& error);
    std::string zone_scene_path(Sp01RenderZone zone) const;
    std::string zone_audio_dir(Sp01RenderZone zone) const;
    std::string zone_texture_dir(Sp01RenderZone zone) const {
        return zone_texture_dir(zone == Sp01RenderZone::Zone2 ? 2 : 0);
    }
    bool commit_zone_swap(Sp01RenderZone zone, const SceneBindingPlan& plan, std::string& error);
    struct SwapTiming {
        double sync_ms = 0, weapons_ms = 0, sounds_ms = 0;  // parts of a commit that keeps the audio bank
        double files_ms = 0, validate_ms = 0, shutdown_ms = 0, init_ms = 0, register_ms = 0, bind_ms = 0;
    };
    const SwapTiming& swap_timing() const { return swap_timing_; }
    // The parts of the last tick_pad: the game, the HUD, the levels that changed, the sounds of a level.
    struct TickLaps { uint64_t start_us = 0, story_us = 0, hud_us = 0, events_us = 0, sounds_us = 0; };
    const TickLaps& tick_laps() const { return laps_; }
    Sp01VitaTelemetry telemetry() const;

    bool load_characters(std::string& error);
    bool capture_characters(std::string& error, FrameRecord* cost = nullptr);

    MeRuntime& runtime() { return runtime_; }
    void connect_display(std::shared_ptr<LevelStreamGate> gate) {
        story_->streaming->set_display_gate(*gate);
        display_gate_ = std::move(gate);
    }
    sp01::Session& story() { return *story_; }
    MeHud* hud() { return story_ ? story_->hud() : nullptr; }
    MeAudioBridge& audio() { return audio_; }
    Sp01VitaCharacters& characters() { return characters_; }
    const MePost& post() const { return post_; }
    const sp01::Levels& levels() const { return levels_; }
    std::string character_directory() const { return stage_ + (edge() ? "/scene/characters" : "/characters"); }
    const std::string& stage() const { return stage_; }
    const campaign::ChapterSpec& chapter() const { return *chapter_; }

private:
    MeRuntime runtime_;
    sp01::Levels levels_;
    // The renderer can go away first. Streaming still releases its tickets at shutdown.
    std::shared_ptr<LevelStreamGate> display_gate_;
    std::unique_ptr<sp01::Session> story_;
    std::unique_ptr<MeAudioBridge> own_audio_;
    MeAudioBridge& audio_;
    Sp01VitaCharacters characters_;
    MePost post_;
    std::string stage_;
    MeHudLanguage language_ = MeHudLanguage::FRA;
    const campaign::ChapterSpec* chapter_ = nullptr;
    campaign::Levels volume_packages_;
    bool edge() const { return !chapter_ || chapter_->id == "SP01a"; }
    int active_zone_ = 0;
    // Zones whose scene files were found at boot. An open during play waits
    // behind the level reads of the other threads.
    std::vector<char> zone_files_;
    bool zone_files_present(int zone) const;
    bool continue_to_next_ = false;
    unsigned audio_zone_ = 0;
    std::vector<uint8_t> audio_levels_;  // the requests at the last look
    void warm_arriving_sounds();
    std::string zone_root(int zone) const;
    const campaign::Levels* zone_levels(int zone) const;
    void prepare_chapter_content();
    bool started_ = false;
    size_t stream_cursor_ = 0;
    std::function<void(const StreamingEvent&)> stream_observer_;
    double hud_ms_ = 0;
    void count_bindings(const std::vector<SceneBindingState>& states);
    size_t mover_bindings_ = 0, resolved_movers_ = 0, visible_movers_ = 0;
    size_t zone_mover_bindings_ = 0, zone_resolved_movers_ = 0;
    bool zone_has_no_movers_ = false;
    SwapTiming swap_timing_;
    TickLaps laps_;
    bool restart_audio(const std::string& dir, const SoundDeviceState* before, std::string& error);
    void install_caption_observer();
};

}  // namespace amr::vita
