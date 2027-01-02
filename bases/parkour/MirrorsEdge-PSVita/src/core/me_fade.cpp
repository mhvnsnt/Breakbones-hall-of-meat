#include "me_fade.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

#include "linker.h"
#include "me_post.h"
#include "names.h"
#include "player.h"
#include "props.h"
#include "vfs.h"
#include "vm.h"
#include "world.h"

namespace amr {
bool white_fades_off = std::getenv("ME_WHITE_FADES_OFF") != nullptr;
bool death_flat = false;

bool me_hit_pictures_enabled(const vfs::BootFlags* flags) {
    const char* off = std::getenv("ME_NO_HIT_PICTURES");
    if (off && std::strcmp(off, "1") == 0) return false;
    // The old hit_pictures.flag now requests the default. Explicit off switches win.
    return !flags || (!flags->has("no_hit_pictures.flag") && !flags->has("effects_off.flag"));
}
bool hit_pictures = me_hit_pictures_enabled();

namespace {
Object* fading_hud(World& w) {
    auto* player = w.local_player();
    auto* hud = player ? w.get_object(player->controller(), "myHUD") : nullptr;
    return w.get_object(hud, "FadeEffect") ? hud : nullptr;
}

// A parameter that no script has set keeps the value of the material, which is zero for both effects.
void read_parameter(World& w, Object* instance, const char* values_name, const char* parameter, float* out, int count) {
    auto* list = w.prop_of(instance, values_name);
    auto* inner = list && list->pk == PropKind::Array ? prop_inner(list) : nullptr;
    auto* row = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    auto* name = row ? row->find_prop(names().make("ParameterName")) : nullptr;
    auto* value = row ? row->find_prop(names().make("ParameterValue")) : nullptr;
    if (!name || !value || name->pk != PropKind::Name || value->elem_size < count * int(sizeof *out)) return;
    ScriptArray values{};
    std::memcpy(&values, instance->props + list->offset, sizeof values);
    const auto key = names().make(parameter);
    for (int i = 0; values.data && i < values.num; ++i) {
        const auto* at = static_cast<const uint8_t*>(values.data) + size_t(i) * prop_element_stride(inner);
        Name current;
        std::memcpy(&current, at + name->offset, sizeof current);
        if (current == key) std::memcpy(out, at + value->offset, size_t(count) * sizeof *out);
    }
}
}  // namespace

float MeScreenFade::power() const { return amount * std::sqrt(amount); }

void MeScreenFade::apply(float rgb[3]) const {
    if (amount <= 0.f) return;
    float distance = 0.f, away[3];
    for (int i = 0; i < 3; ++i) {
        away[i] = color[i] - rgb[i];
        distance += away[i] * away[i];
    }
    // Colours close to the one of the fade go first.
    const float near = std::clamp((1.f - std::clamp(.577f * distance, 0.f, 1.f)) * gain(), 0.f, 1.f);
    const float p = power(), step = near + p * (p - near);
    for (int i = 0; i < 3; ++i) rgb[i] += away[i] * step;
}

void MeScreenFade::death_terms(float out[3]) const {
    out[0] = 1.f - death;
    out[1] = 1.f - death * death;
    out[2] = death * (1.f - death);
}

void me_give_screen_effects(World& w, Vm& vm, Object* local_player) {
    if (white_fades_off) return;
    auto make = [&](const char* type, Object* outer, const char* name) {
        auto* cls = vm.linker().find_class(type);
        auto* object = cls ? vm.new_object(cls, outer, names().make(name)) : nullptr;
        if (!object) throw VmError{std::string("cannot make ") + type};
        return object;
    };
    auto* chain = make("Engine.PostProcessChain", local_player, "FX_PostProcess");
    auto* list = w.prop_of(chain, "Effects");
    auto* inner = list && list->pk == PropKind::Array ? prop_inner(list) : nullptr;
    if (!inner || inner->pk != PropKind::Object) throw VmError{"unexpected post process chain"};
    // The order of the PC. The fade and the death are drawn, me_hit_picture has the values of the others.
    std::vector<const char*> held{nullptr, "DeathEffect", "HealthEffect", "TaserEffect", "MeleeEffect", "FallDamageEffect",
                                  "FlashbangEffect", "ScopeEffect", "FadeInEffect", "SaturationFilter"};
    if (screen_effects) {
        held.insert(held.begin() + 2, "ReactionTimeEffect");
        held.insert(held.end() - 3, "UncontrolledFallingEffect");
    }
    // Without a picture of its own: the scripts hold the blur of a fast run in it, and me_speed_blur_settings reads that.
    const int count = int(held.size()) + screen_effects;
    ScriptArray effects{};
    array_resize(effects, count, prop_element_stride(inner));
    if (effects.num != count) throw VmError{"post process chain allocation failed"};
    std::memcpy(chain->props + list->offset, &effects, sizeof effects);
    const auto put = [&](int i, Object* effect) {
        auto* at = static_cast<uint8_t*>(effects.data) + size_t(i) * prop_element_stride(inner);
        std::memcpy(at, &effect, sizeof effect);
        note_reference(chain, effect);
    };
    if (screen_effects) put(count - 1, make("TdGame.TdMotionBlurPostProcess", chain, "TdMotionBlurPostProcess"));
    for (int i = 0; i < int(held.size()); ++i) {
        auto* effect = held[i] ? make("Engine.MaterialEffect", chain, held[i])
                               : make("Engine.DOFAndBloomEffect", chain, "DOFAndBloomEffect");
        if (held[i]) {
            w.set_name(effect, "EffectName", names().make(held[i]));
            w.set_bool(effect, "bShowInGame", false);
        } else {  // the values of the chain, not the ones of the class
            w.set_float(effect, "MaxNearBlurAmount", 0.f);
            w.set_float(effect, "MaxFarBlurAmount", 0.f);
            w.set_float(effect, "FocusDistance", MeHitPicture{}.focus);
            // UpdateDOF of the scripts focuses by itself on what is this near, and takes a blur away at this speed. The
            // class has 400 and 1.5.
            w.set_float(effect, "AutofocusMaxDistance", 150.f);
            w.set_float(effect, "AutofocusSpeedDown", 6.f);
        }
        put(i, effect);
    }
    w.set_object(local_player, "PlayerPostProcess", chain);
}

float me_material_scalar(World& w, Object* instance, const char* parameter) {
    float value = 0.f;
    if (instance) read_parameter(w, instance, "ScalarParameterValues", parameter, &value, 1);
    return value;
}

float me_death_amount(World& w, Object* hud) {
    auto* manager = w.get_object(hud, "EffectManager");
    if (!w.get_bool(w.get_object(manager, "DeathEffect"), "bShowInGame")) return 0.f;
    return std::clamp(me_material_scalar(w, w.get_object(manager, "DeathEffectMaterialInstance"), "DeathAmount"), 0.f, 1.f);
}

MeHitPicture me_hit_picture(World& w) {
    auto* player = w.local_player();
    return me_hit_picture(w, player ? w.get_object(w.get_object(player->controller(), "myHUD"), "EffectManager") : nullptr);
}

MeHitPicture me_hit_picture(World& w, Object* manager) {
    MeHitPicture picture;
    if (!manager) return picture;
    if (auto* lens = w.get_object(manager, "DOFAndBloomPP")) {
        picture.blur = w.get_float(lens, "MaxFarBlurAmount");
        picture.near_blur = w.get_float(lens, "MaxNearBlurAmount");
        picture.focus = w.get_float(lens, "FocusDistance");
        const auto runs = [&](const char* timer) { return w.get_float(manager, timer) > 0.f; };
        const bool of_a_hit = runs("HitEffectBlurFadeInTimer") || runs("HitEffectBlurTimer") || runs("HitEffectBlurFadeOutTimer") ||
                              w.get_bool(manager, "bReactionTimeActivated");
        // Each use of the lens has a key of its own.
        if (!(of_a_hit ? hit_pictures : near_focus)) picture.blur = picture.near_blur = 0.f;
    }
    if (!hit_pictures) return picture;
    // An instance without a value of its own shows the one of its parent: the taser and the electric fence share one
    // effect, and the instance of the fence is the child.
    auto read = [&](Object* effect, const char* parameter, float& out) {
        if (!effect || !w.get_bool(effect, "bShowInGame")) return;
        float value = std::numeric_limits<float>::quiet_NaN();
        for (auto* at = w.get_object(effect, "Material"); at && std::isnan(value) && w.prop_of(at, "Parent");
             at = w.get_object(at, "Parent"))
            read_parameter(w, at, "ScalarParameterValues", parameter, &value, 1);
        if (!std::isnan(value)) out = value;
    };
    auto shown = [&](const char* hud_effect) { return w.get_object(w.get_object(manager, hud_effect), "Effect"); };
    read(w.get_object(manager, "HealthEffect"), "Health", picture.health);
    // The material: minus the tangent of .65 of the time, a turn being 1.33333 long.
    if (picture.health <= .4f) {
        const double turns = double(w.get_float(w.world_info(), "TimeSeconds")) * .65 / 1.33333;
        picture.beat = std::clamp(float(-std::tan(6.283185307179586 * (turns - std::floor(turns)))), 0.f, 1.f);
    }
    read(shown("TaserHitEffect"), "FXFScreen_TaserDamage", picture.taser);
    // Every movement of the material comes back to its start after 20 seconds.
    if (picture.taser > 0.f) picture.taser_time = std::fmod(w.get_float(w.world_info(), "TimeSeconds"), 20.f);
    read(shown("MeleeHitEffect"), "FXFScreen_MeleeDamage", picture.melee);
    read(shown("MeleeHitEffect"), "FXFScreen_MeleeHitDirection", picture.melee_side);
    read(shown("FallDamageEffect"), "FXFScreen_FallDamage", picture.fall);
    read(shown("FlashbangEffect"), "FXFScreen_FlashBangOutlineStrength", picture.flash);
    read(shown("SaturationEffect"), "SaturationAmount", picture.saturation);
    return picture;
}

MeScreenFade me_screen_fade(World& w) {
    MeScreenFade fade;
    if (white_fades_off) return fade;
    // 0x011c6040 plays LoadingSimple.bik, white, over the reload of 0x011c6360.
    if (w.get_bool(w.world_info(), "bReloadScriptLevels")) return {1.f, {1.f, 1.f, 1.f}, true};
    auto* hud = fading_hud(w);
    fade.death = me_death_amount(w, hud);
    if (!hud || !w.get_bool(w.get_object(hud, "FadeEffect"), "bShowInGame")) return fade;
    // The material has the value of the last tick. A respawn sets only this one.
    const float t = std::clamp(w.get_float(hud, "FadeAmount"), 0.f, 1.f);
    fade.amount = 1.f - t * t * (3.f - 2.f * t);
    if (fade.amount > 0.f)
        read_parameter(w, w.get_object(hud, "FadeEffectMaterialInstance"), "VectorParameterValues", "FadeColor",
                       fade.color, 3);
    return fade;
}

// M_FX_FullScreenFX_Reactiontime_01: lerp(scene, scene * (1, 1.2, 1.75), FXFScreen_ReactionTime) and the flash of a full one,
// before the tone mapping.
void me_slow_time_picture(World& w, Object* manager, MeCameraFade& out) {
    auto* effect = manager ? w.get_object(manager, "ReactionTimeEffect") : nullptr;
    if (!effect || !w.get_bool(w.get_object(effect, "Effect"), "bShowInGame")) return;
    auto* instance = w.get_object(effect, "MaterialInstance");
    const auto value = [&](const char* name) { return std::clamp(me_material_scalar(w, instance, name), 0.f, 1.f); };
    const float slow = value("FXFScreen_ReactionTime");
    out.scene[1] = 1.f + .2f * slow, out.scene[2] = 1.f + .75f * slow;
    out.charged = value("FXFScreen_ReactionTimeCharged");
}

MeOverPicture me_over_picture(World& w, Object* player_controller) {
    MeOverPicture out;
    auto* manager = w.get_object(w.get_object(player_controller, "myHUD"), "EffectManager");
    const auto shows = [&](Object* effect) { return effect && w.get_bool(effect, "bShowInGame"); };
    if (manager && shows(w.get_object(manager, "UncontrolledFallingEffect"))) {
        const float fall = me_material_scalar(w, w.get_object(manager, "UncontrolledFallingMaterialInstance"), "FXFScreen_UncontrolledFalling");
        out.fall = std::clamp(fall, 0.f, 1.f);
        out.time = w.get_float(w.world_info(), "TimeSeconds");
    }
    // The rifle shows this one by itself, without the manager.
    auto* chain = w.get_object(w.get_object(player_controller, "Player"), "PlayerPostProcess");
    auto* list = chain ? w.prop_of(chain, "Effects") : nullptr;
    if (!list || list->pk != PropKind::Array) return out;
    ScriptArray effects{};
    std::memcpy(&effects, chain->props + list->offset, sizeof effects);
    const Name scope = names().make("ScopeEffect");
    for (int i = 0; effects.data && i < effects.num; ++i) {
        auto* effect = static_cast<Object* const*>(effects.data)[i];
        if (effect && w.get_name(effect, "EffectName") == scope) out.scope = shows(effect);
    }
    return out;
}

MeSpeedBlurSettings me_speed_blur_settings(World& w, Object* manager) {
    MeSpeedBlurSettings s;
    auto* effect = manager ? w.get_object(manager, "MotionBlur") : nullptr;
    s.forced = effect && w.get_bool(effect, "TdMotionBlurForce");
    if (!s.forced) return s;
    s.forced_amount = w.get_float(effect, "TdMotionBlurForcedAmount");
    const auto way = w.get_vec(effect, "TdMotionBlurForcedDirection");
    s.forced_way[0] = way.x, s.forced_way[1] = way.y, s.forced_way[2] = way.z;
    return s;
}

MeCameraFade me_camera_fade(World& w) {
    MeCameraFade fade;
    auto* player = w.local_player();
    if (screen_effects && player)
        me_slow_time_picture(w, w.get_object(w.get_object(player->controller(), "myHUD"), "EffectManager"), fade);
    auto* camera = player ? w.get_object(player->controller(), "PlayerCamera") : nullptr;
    if (white_fades_off || !camera || !w.get_bool(camera, "bEnableFading")) return fade;
    fade.amount = std::clamp(w.get_float(camera, "FadeAmount"), 0.f, 1.f);
    if (auto* p = w.prop_of(camera, "FadeColor"); p && p->elem_size == 4) {  // B, G, R, A
        const uint8_t* bytes = camera->props + p->offset;
        for (int i = 0; i < 3; ++i) fade.color[i] = float(bytes[2 - i]) / 255.f;
    }
    return fade;
}

void me_track_camera_fade(World& w, Object* controller, float at) {
    auto* camera = controller && !w.get_bool(controller, "bDeleteMe") ? w.get_object(controller, "PlayerCamera") : nullptr;
    if (!camera || w.get_bool(camera, "bDeleteMe")) return;
    w.set_bool(camera, "bEnableFading", true);
    w.set_float(camera, "FadeAmount", std::clamp(at, 0.f, 1.f));
}

void me_end_camera_fade(World& w, Object* controller, bool persist) {
    auto* camera = controller && !persist ? w.get_object(controller, "PlayerCamera") : nullptr;
    if (!camera || w.get_bool(camera, "bDeleteMe")) return;
    w.set_bool(camera, "bEnableFading", false);
    w.set_float(camera, "FadeAmount", 0.f);
}

bool me_fade_nodes_follow_hud(World& w) { return !white_fades_off && fading_hud(w); }

bool me_fade_node_ended(World& w, Object* node) {
    return !w.get_object(node, "PlayerPawn") || !w.get_object(node, "TargetDisplay") || w.get_bool(node, "bFadeCompleted");
}

void me_restart_start_fade(World& w) {
    auto* hud = fading_hud(w);
    if (!hud || white_fades_off) return;
    auto* defaults = w.linker().find_class("TdGame.TdHUD")->cdo;
    const float seconds = w.get_float(defaults, "FadeInTime");
    const bool full = true;
    w.event_parms(hud, "TriggerCustomColorFadeIn", [&](Function* fn, uint8_t* args) {
        // The colour stays zero: PostBeginPlay sets none, and this is the default of the material.
        if (auto* p = fn->find_prop(names().make("Time"))) std::memcpy(args + p->offset, &seconds, sizeof seconds);
        if (auto* p = fn->find_prop(names().make("bForceFullFadeAmount"))) bool_set(p, args + p->offset, full);
    });
}

}  // namespace amr
