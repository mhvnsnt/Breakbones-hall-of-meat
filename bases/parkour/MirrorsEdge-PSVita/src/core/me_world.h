#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "game.h"
#include "level_collision.h"
#include "me_flare.h"
#include "me_hud.h"
#include "me_menus.h"
#include "me_nav_octree.h"
#include "me_parkour.h"
#include "me_post.h"
#include "me_fade.h"
#include "me_material_params.h"
#include "me_force_field.h"
#include "me_scene_lamps.h"
#include "me_rigid_body.h"
#include "character_light.h"
#include "me_runner_vision.h"
#include "player.h"
#include "world.h"

namespace amr {
struct MeRuntime;
void instance_me_meshes(World& world, const std::vector<Object*>& objects);
class MeMatineeCast;
void register_me_pc_startup_natives(Vm& vm);
void register_me_player_natives(Vm& vm);
// Shared TdGame actions for both the tutorial and the story HUD.
uint32_t me_hud_milliseconds(double seconds);
void me_tutorial_message_action(World& world, MeHud& hud, Object* op, int input);
bool me_cutscene_menu(World& world, MeHudKey key, MeHudMenu menu);
// TdPlayerController.IsLoadingLevel: a wanted level is not visible yet.
bool me_loading_level(World& world);
bool me_level_on_its_way(World& world, Object* level);  // the test of one of them
// The native Tick of TdUIScene_LoadIndicator (GOG 0x0129f3c0). It alone gives
// the controls back after TdHUD.NotifyDiskAccess(true, 10).
void me_tick_load_indicator(World& world);
void me_tick_load_indicator(World& world, Object* scene);
void me_set_control_strength(World& w, Object* control, float strength, float blend);
void me_walk_off_ledge(World& w, Object* pawn);
// TdHeadFocusHandler.Tick: the head and the eyes of a policeman.
void me_tick_head_focus(World& w, Object* focus);
double me_move_speed_scale(World& w, Object* pawn, Object* move);  // unrounded: the PC multiplies it by a speed first
// What ATdPawn::PostBeginPlay does after the script event.
void me_pawn_begin(World& w, Object* pawn);
Vec3 me_walk_velocity(World& w, Object* pawn, Vec3 velocity, Vec3 acceleration,
                      Vec3 floor, float ground_speed, float dt, bool bot);
bool me_movement_trace_for_blocking(World& w, Object* pawn, Vec3 end, Vec3 start, Vec3 extent,
                                    SweepHit* out_hit = nullptr);

// Unit-disc response for a pair of normalized Vita stick axes.
std::array<float, 2> me_stick(float x, float y);
// The same for the stick that walks: a pushed corner stays longer than 1, as on the PC.
std::array<float, 2> me_walk_stick(float x, float y);

struct MeNativeState {
    std::array<float, 4> stick_axes{};
    struct Tilt {
        bool only = false, forward_back = false, desired = false;
    };
    std::unordered_map<Object*, Tilt> tilt;
    MeParkourInput* input = nullptr;
    Object* ts_system = nullptr;
    MeHud* hud = nullptr;
    MeMatineeCast* matinee_cast = nullptr;
    MeRunnerVision runner_vision;
    CharacterLights character_lights;
    MeMaterialParams material_params;
    MeSceneLamps scene_lamps;
    MeRigidBodies rigid_bodies;
    MeForceFields force_fields;
    NavOctree navigation;
    Object* scene_client = nullptr;
    Object* tutorial_message = nullptr;
    Object* load_indicator = nullptr;
    Object* last_movement_trace_actor = nullptr;
    float near_clip = 10.f;
    uint8_t side_hint = 0;  // forward_hint.flag made this side of the stick (1 left, 2 right) "forward" in this tick
    double hit_flash_time = -1.0;
    float bot_turn_delay = 0.f;  // 020563F4: seconds before every bot turns at full speed again
    // Client+44 (SetGamma 011c2a80) and Client+48, zero until the profile is applied. The screen follows the gamma alone.
    float display_gamma = 0.f, display_contrast = 0.f;
};

struct MeHudLiveTelemetry {
    float health_ratio = 1.f;
    float hit_flash = 0.f;
    float reaction_ratio = 0.f;
    bool reaction_active = false;
    bool enemy_targeted = false;
    int32_t weapon_ammo = -1;
    MePopUp popup;
    int8_t reticle = -1;  // 0 hidden, 1 shown, -1 while the menus of the PC are not in use: profile.sav decides
    MeReticleMark reticle_mark;
    MeScreenFade fade;
    MeCameraFade camera_fade;
    MeHitPicture hit;
    MeOverPicture over;
    std::vector<MeFlare> flares;
    float speed_blur = 0.f;  // what MeSpeedBlur gives to the shader
    float display_gamma = 0.f;  // 0: the profile has not spoken, the renderer keeps its own
    std::string active_objective_id;
    std::string active_checkpoint;
};

inline void me_volume_key(std::vector<uint8_t>& key) {
    key.insert(key.end(), {'M','E','V','O','L','0','0','1'});
}

// Construct after the runtime and destroy before it. The active collision
// provider must outlive all script callbacks, including player teardown.
class MeWorld {
public:
    explicit MeWorld(MeRuntime& runtime);
    ~MeWorld();
    bool prepare(const std::string& directory, std::string& error);
    MeHud& enable_hud(MeHudLanguage language);
    MeHudAction press_hud(MeHudKey key);
    // The menus of the player's packages, which must be linked. After prepare, before start.
    void enable_menus(MeProfile* profile, const std::string& save_dir, const std::string& options);
    MeMenus* menus() { return menus_.get(); }
    GameStartup start();
    bool tick_pad(const PadSample& sample);
    bool player_view(PlayerCameraPOV& view, std::string& error);
    MeHudLiveTelemetry hud_telemetry();
    float near_clip() const { return state_.near_clip; }

    LevelCollisionWorld collision, volumes;
    World world;
    const std::vector<std::string>& levels() const { return levels_; }

private:
    MeRuntime& runtime_;
    MeNativeState state_;
    MeSpeedBlur speed_blur_;
    std::vector<std::string> levels_;
    std::unique_ptr<LocalPlayer> player_;
    std::unique_ptr<MeMenus> menus_;
    std::string menu_options_;
    MeParkourInput input_;
    std::unique_ptr<MeHud> hud_;
    std::unique_ptr<MeMatineeCast> matinee_cast_;
    bool previous_extent_;
};
}  // namespace amr
