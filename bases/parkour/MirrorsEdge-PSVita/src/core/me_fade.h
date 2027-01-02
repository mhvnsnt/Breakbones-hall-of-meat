#pragma once

#include "names.h"

namespace amr {

class Vm;
class World;
struct Object;
struct Vec3;

// ME_WHITE_FADES_OFF: a death and a respawn in black, a restart from the menu at once and no fade of the game drawn.
extern bool white_fades_off;
// death_flat.flag: the picture of a death without the part that reads the depth of the scene.
extern bool death_flat;

// What the effects of a hit ask of the picture in this frame, in the order in which the PC draws them. At its first
// value a member asks for nothing. The rule rule-hud-hit-effects says what the PC draws from each.
struct MeHitPicture {
    float blur = 0.f, focus = 1600.f;      // MaxFarBlurAmount and FocusDistance of the lens
    float near_blur = 0.f;                 // MaxNearBlurAmount: before the focus, while the time is slow
    float health = 1.f;                    // what she has left, 1: whole
    float beat = 0.f;                      // the red of a deep wound, 0 to 1, by the time of the world
    float taser = 0.f, taser_time = 0.f;   // a taser or an electric fence, and the time that moves its picture
    float melee = 0.f, melee_side = 0.f;   // the side is a part of a full turn: ahead 0, right .25, behind .5, left .75
    float fall = 0.f;
    float flash = 0.f;
    float saturation = 0.f;                // the pale blue picture of ActivateSaturationEffect

    bool lens() const { return blur > 0.f || near_blur > 0.f; }
    // Something that the console draws. The saturation is not written.
    bool shown() const { return lens() || health < 1.f || taser > 0.f || melee > 0.f || fall > 0.f || flash > 0.f; }
};
// Enabled unless explicitly disabled at boot. The host has no loose console flags.
namespace vfs { class BootFlags; }
bool me_hit_pictures_enabled(const vfs::BootFlags* flags = nullptr);
extern bool hit_pictures;
// near_focus.flag: draw the lens when the display focuses by itself, on a near thing or on what a scene asks for.
inline bool near_focus = false;
MeHitPicture me_hit_picture(World& w);
MeHitPicture me_hit_picture(World& w, Object* manager);  // the TdHudEffectManager of a display

// The fade of TdHUD as the last step on the picture, under the HUD and the menus.
struct MeScreenFade {
    float amount = 0.f;  // 0: nothing to draw, 1: the colour alone
    float color[3]{};
    // The picture that hides a reload of the level scripts. It covers the HUD too.
    bool movie = false;
    // DeathAmount of the effect that darkens the scene before the grade and before this fade. 0: no effect.
    float death = 0.f;

    // FadeInEffect, the material of the PC, on a finished display colour.
    float power() const;
    float gain() const { return 2.5f * amount; }
    void apply(float rgb[3]) const;

    // DeathMaterial on the linear colour of the scene, a = death, x and y from the middle of the screen in widths
    // and heights: min(1, out[0] + a depth / death_reach) (out[1] - out[2] (x^2 + (1.5 y)^2)).
    static constexpr float death_reach = 16777215.f / 8500.f;
    void death_terms(float out[3]) const;
};

// The fade of the camera of the player, from a scene (InterpTrackFade) or from SeqAct_CameraFade. The PC mixes it in its
// tone mapping, 0x012d64e0, on the linear colour after the desaturation and before the display gamma and the colour
// curves: colour (1 - amount) + color amount.
struct MeCameraFade {
    float amount = 0.f;  // 0: nothing to draw
    float color[3]{};    // FadeColor / 255 as it is, linear
    // Before all of that: what the slow time makes of the light of the scene, colour by colour.
    float scene[3]{1.f, 1.f, 1.f};
    float charged = 0.f;  // the flash when the slow time is full again: FXFScreen_ReactionTimeCharged
    bool tints() const { return scene[0] != 1.f || scene[1] != 1.f || scene[2] != 1.f; }
};
MeCameraFade me_camera_fade(World& w);
// Drawn over the finished picture. fall: how strongly a long fall pulls it, FXFScreen_UncontrolledFalling. scope: she looks
// through the scope of a rifle.
struct MeOverPicture {
    float fall = 0.f;
    double time = 0;  // of the world
    bool scope = false;
};
MeOverPicture me_over_picture(World& w, Object* player_controller);
// screen_effects.flag: the slow time and the flash when it is full again, the long fall, the blur of a scene. The scope belongs to the weapon.
inline bool screen_effects = false;
void me_slow_time_picture(World& w, Object* manager, MeCameraFade& out);  // the manager of a display
// The blur of a fast run, and the direction in which a scene holds it (chapters 4 and 9).
struct MeSpeedBlurSettings;
MeSpeedBlurSettings me_speed_blur_settings(World& w, Object* manager);
// 0x00e46c20: a scene moves the fade. `at` is the value of its curve.
void me_track_camera_fade(World& w, Object* controller, float at);
// 0x00e50570: the scene ends.
void me_end_camera_fade(World& w, Object* controller, bool persist);

// The PC gives its player the chain Startup_INT.FX_PostProcess. The scripts of the HUD look there for the effects
// they show, and show nothing without them. The fade and the death of that chain are drawn. The values of a hit are
// ready in MeHitPicture.
void me_give_screen_effects(World& w, Vm& vm, Object* local_player);
// DeathAmount of TdHudEffectManager, 0 while the effect does not show.
float me_death_amount(World& w, Object* hud);
// ATdHUD::TickSpecial 0x012679d0, the parts that move the fade and the death.
void me_tick_hud(Vm& vm, Object* hud, float dt);
// 0x01267670: what is under the crosshair, for the aim help of a gun, the focus and the Runner Vision.
void me_look_ahead(World& w, Object* hud);
// The game reads the distance of that look in the next script tick of the HUD. Called before it: a line that was left out
// is cast here when the distance will be read after all.
void me_settle_look(World& w, Object* hud);
extern bool look_ahead_slow;  // the whole line every tick
// look_lens_slow.flag: look for what is near also when no picture of the lens is drawn. ME_LOOK_LENS_SLOW on the host.
extern bool look_lens_slow;
// ATdDirectionalFlareEmitter::TickSpecial 0x011b3270.
void me_tick_flare(World& w, Object* flare, Object* camera);
MeScreenFade me_screen_fade(World& w);
void me_set_material_scalar(Object* instance, Name parameter, float value);
float me_material_scalar(World& w, Object* instance, const char* parameter);  // 0 when no script has set it
// The TdHudEffect classes, me_hud_effects.cpp: a hit starts one, each tick moves the ones that run. `direction` is where
// the blow or the fall came from, for the effects that have a DirectionName.
void me_start_hud_effect(World& w, Object* effect, float strength, float direction);
void me_step_hud_effect(World& w, Object* effect, float dt);
void me_step_saturation_effect(World& w, Object* effect, float real);
void me_step_hud_effects(World& w, Object* hud, float dt, float real);
// TdHudEffectManager.DisplayHit starts the effects itself, and names here what is not on the screen of the HUD: the view
// that jerks, a cloud of particles before the eye, the black after a deadly fall.
struct MeHitOrder {
    bool view = false, taser = false, particles = false, black = false;
};
MeHitOrder me_start_hit(World& w, Object* manager, int damage, uint8_t kind, float side);
float me_hit_side(World& w, Object* pawn, Vec3 dir);
// True when each SeqAct_TdFadeEffect ends with the fade of the HUD, and not after its own FadeTime.
bool me_fade_nodes_follow_hud(World& w);
// 01258da0: a node without a player or a HUD does not wait.
bool me_fade_node_ended(World& w, Object* node);
// The fade of a HUD that starts, for a checkpoint that the PC enters through LoadMap.
void me_restart_start_fade(World& w);

}  // namespace amr
