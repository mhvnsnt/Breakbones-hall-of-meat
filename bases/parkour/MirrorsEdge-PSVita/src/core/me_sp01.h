#pragma once

#include <cstdio>
#include <functional>
#include <iosfwd>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "me_campaign.h"
#include "me_menus.h"
#include "me_runtime.h"
#include "me_world.h"
#include "streaming.h"

namespace amr::sp01 {
using Levels = std::vector<std::string>;
#ifdef ME_VITA
inline std::FILE* boot_stream = nullptr;
#endif

// ME_LIFT_RESTART_OFF: a death or a restart while a lift holds the player leaves the level exchange running, as on the PC.
extern bool lift_restart_off;

// Resolve the equipped meshes through the same templates at cook and load.
// The pawn receiving a disarmed weapon is not necessarily a patrol bot.
inline constexpr const char* kArmedTemplates[] = {
    "TdGame.AITemplate_PatrolCop", "TdGame.AITemplate_PatrolCop2",
    "TdGame.AITemplate_PatrolCop3", "TdGame.AITemplate_Assault",
};

// The mesh of the weapon that a bot template equips, in the view of its owner or
// in the view of the others. Null while no level in memory exports it.
Object* weapon_mesh(Linker& lk, const Class* bot_template, bool local);
Object* weapon_class_mesh(Linker& lk, const Class* weapon, bool local);

// A weapon that a level gives. The one list for the cook, the memory and the check.
struct GivenWeapon {
    Object* from = nullptr;         // the action or the actor that gives it
    const Class* weapon = nullptr;  // null when `name` is not a class in memory
    std::string name;
    int bots = 0;  // policemen that one action makes with it, 0 when only the player can take it
};
// PC script TdBotPawn.SetupTemplate: MainWeaponClass, then each of OtherWeaponClasses.
void template_weapons(Linker& lk, const Class* bot_template, std::vector<GivenWeapon>& out);
std::vector<GivenWeapon> given_weapons(Linker& lk, size_t package);
// What a template makes its man look like. Null for a part that he does not have or that no package in memory holds.
struct BotLook {
    Object *body = nullptr, *head = nullptr;
    Object* shield = nullptr;  // the mesh in his other hand
    bool complete = true;      // no part is named and absent
};
BotLook template_look(Linker& lk, const Class* bot_template);

// SP00's sparring partner uses the same TdBotPawn and AI setup as story bots.
void register_bot_natives(Vm& vm);
void tick_bot_turn(World& w, Object* pawn, Object* move, float dt);
void tick_bot_legs(World& w, Object* pawn);
// TdFocusHandler.HasFocus (01239820): he looks at a point, at the player or at an actor.
bool has_focus(World& w, Object* handler);
void tick_bot_focus(World& w, Object* bot, bool in_helicopter = false);
Levels parse_levels(std::istream& stream);
Levels read_levels(const std::string& file);
Levels packages(const Levels& levels);
void boot(MeRuntime& rt, const std::string& data, const std::string& plain,
          const Levels& levels, const std::string& language);
// After instancing and before the owner packages release their native bodies.
// An empty package list selects the initial linked world.
// What the levels of the last scan will decode when they start or when they make a guard, see ask_ahead.
struct StoryAhead {
    std::vector<Object*> scenes;  // Matinee actions
    std::set<Object*> meshes;     // of the guards and of what they hold
    std::map<Object*, std::vector<Object*>> cast;  // actor and tracks, from the scenes
    size_t scene = 0, track = 0;  // the next ones
};
struct StoryTemplates {
    std::map<std::string, std::vector<size_t>> exports;
    std::map<std::string, std::string> paths;
    StoryAhead ahead;
};
void retain_story_animations(Linker& lk, const Levels& packages, StoryTemplates* cache = nullptr);
// The same work for levels that arrive, in steps. The levels stay linked
// until the last step: the cursor holds their objects.
struct StoryRetention {
    size_t package = 0, cursor = 0, kept = 0, decoded = 0, figured = 0;
    bool listed = false;
    size_t face_package = 0, face_cursor = 0;
    bool level_listed = false;
    std::vector<Object*> level_assets;
    size_t level_kept = 0;
    NativeExportEncoder encoder;
    std::set<std::string_view> template_paths;  // of StoryTemplates::paths
    std::set<Object*> sets, meshes, components;
    std::vector<Object*> roots, assets, people;  // people: bodies and clips of the pedestrians
    std::vector<Object*> figures;               // meshes of the figures that stand in a level
};
// False when the time was `over` before the last step.
bool retain_story_animations(Linker& lk, const Levels& packages, StoryTemplates& templates, StoryRetention& work,
                             const std::function<bool(const char*)>& over);
// Tells the reader thread about the clips and meshes that the scan has found. A step, one scene, track or mesh, ends
// at a look at the clock. False when the time was `over` before the last one.
bool ask_ahead(World& world, StoryAhead& ahead, const std::function<bool()>& over);
extern bool retain_whole;  // trial switch: all of an arrival in one step
Object* checkpoint(World& world, const std::string& name);
bool is_pt2_checkpoint(const std::string& name);
Levels restore_levels(World& world, Object* start);

struct StoryState : MeNativeState {
    Object* client = nullptr;
    Object* data = nullptr;
    Object* manager = nullptr;
    Levels map_files;
};

class Session {
public:
    explicit Session(MeRuntime& runtime);
    ~Session();
    // Optional installed directories indexed by chapter zone, empty for absent zones.
    void prepare(const Levels& levels, const std::string& root, Levels zone_roots = {});
    GameStartup start();
    bool advance_to_playable_start(std::string& error);
    bool resume_checkpoint(const std::string& name, std::string& error);
    bool reload_last_checkpoint();
    bool tick(const PadSample& pad);
    // The next tick will give its time to the levels and leave the world alone.
    bool awaits_levels() const;
    // The automatic player samples input before tick starts a pending restart.
    bool route_waiting();
    // The last tick did.
    bool world_held() const { return hold_.active || streaming_held_; }
    bool player_view(PlayerCameraPOV& view, std::string& error) const;
    MeHudLiveTelemetry hud_telemetry();
    float near_clip() const { return state_.near_clip; }

    using CheckpointObserver = std::function<void(const std::string&)>;
    using ActionObserver = std::function<void(Object*, int)>;
    void set_checkpoint_observer(CheckpointObserver observer) { checkpoint_observer_ = std::move(observer); }
    void set_action_observer(ActionObserver observer) { action_observer_ = std::move(observer); }
    MeHud& enable_hud(MeHudLanguage language);
    MeHudAction press_hud(MeHudKey key);
    MeHud* hud() { return hud_.get(); }
    // The menus of the player's packages, which must be linked. After prepare, before start.
    // `options` are the ones of the command that starts this chapter, "?AllowCPSaving=TRUE".
    void enable_menus(MeProfile* profile, const std::string& save_dir, const std::string& options);
    MeMenus* menus() { return menus_.get(); }

    MeWorld scene;
    std::unique_ptr<Streaming> streaming;
    std::vector<StreamingEvent> changes;
    std::vector<std::pair<int, int>> actions;
    std::string active_checkpoint() const;
    const campaign::Destination* level_completed() const { return completion_; }

private:
    MeRuntime& runtime_;
    const campaign::ChapterSpec* chapter_ = nullptr;
    const campaign::Destination* completion_ = nullptr;
    campaign::Destination end_;  // of a chapter whose table names none
    std::string initial_checkpoint_;
    std::string root_;
    Levels zone_roots_;
    LevelCollisionSourceHashes hashes_;
    StoryTemplates templates_;
    StoryState state_;
    std::unique_ptr<MeMatineeCast> matinee_cast_;
    // Rollback owns only rows attached by the current arrival hooks.
    Levels attached_arrivals_;
    size_t cast_attempts_ = 0;
    MeParkourInput input_;
    std::unique_ptr<MeParkourInput> pt2_input_;
    std::unique_ptr<LocalPlayer> player_;
    std::unique_ptr<MeMenus> menus_;
    std::string menu_options_;
    std::string going_to_;  // the checkpoint that the menus asked for, until the story is there
    std::unique_ptr<MeHud> hud_;
    Class* tutorial_messages_ = nullptr;
    CheckpointObserver checkpoint_observer_;
    ActionObserver action_observer_;
    bool reloads_scripts();
    bool finish_checkpoint_reload(bool wait = true, bool live = false);
    bool notify_checkpoint_reload();
    // The levels of the active checkpoint that are wanted and not there yet.
    Levels missing_checkpoint_levels();
    // The last word of the lift scripts (SeqAct_TdInElevator): it holds the
    // player, also when she is dead and no pawn hears it.
    bool lift_holds_ = false;
    bool end_lift_script(std::string& error);
    std::vector<Levels> unload_groups() const;
    bool drop_levels(const Levels& levels, std::string& error, bool checked = false);
    bool load_levels(const Levels& levels, std::string& error);
    bool level_can_unload(const std::string& level);
    bool reload_script_levels(std::string& error, bool live);
    struct ScriptReload {
        explicit ScriptReload(Linker& lk) : natives(lk) {}
        Linker::HoldNatives natives;
        Levels levels;
        bool loading = false;
        unsigned steps = 0;
        uint64_t peak_us = 0;
    };
    std::unique_ptr<ScriptReload> script_reload_;
    bool streaming_held_ = false;
    bool step_script_reload();
    // Startup and Continue run ResetLevel on levels that have just arrived.
    bool script_levels_fresh_ = false;
    struct Hold {
        bool active = false;
        int ticks = 0;
        uint64_t since = 0;
        std::string place;
    } hold_;
    std::string blocking_action_;
    Levels respawn_levels_;  // a respawn waits for them
    bool hold_for_levels(float dt);
    bool reloading_scripts_ = false;
    std::unordered_set<std::string> left_;  // packages of the levels that left
    void tutorial_action(Object* op, int input);
    void stream_changed(const StreamingEvent& change);
    void levels_left();
    size_t release_sounds();
    int sounds_wait_ = 0;  // ticks that the release may still wait for the mixer
    struct ArrivalWork;
    std::shared_ptr<ArrivalWork> arrival_;
    bool prepare_arrivals(const Levels& levels, uint64_t deadline = 0);
    bool ask_ahead(uint64_t deadline = 0);
    void select_checkpoint(Object* start);
    void pass_levels();
};
}  // namespace amr::sp01
