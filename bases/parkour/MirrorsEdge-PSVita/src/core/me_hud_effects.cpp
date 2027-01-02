// What the screen shows when she is hit: the values of the TdHudEffect classes, tick by tick. Nothing is drawn here.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "field_row.h"
#include "host_checks.h"
#include "me_fade.h"
#include "me_hud_sparks.h"
#include "names.h"
#include "props.h"
#include "ue_math.h"
#include "vm.h"
#include "world.h"

namespace amr {
namespace {
// A strength that goes up, holds and goes down. Each effect has one, some have a second one.
struct Envelope {
    const char *settings, *in, *start, *peak, *out, *target, *current;
};
constexpr Envelope plain{"PPStrength", "PPFadeInTimer", "PPFadeInStart", "PPPeakDurationTimer", "PPFadeOutTimer",
                         "PPTargetStrength", "PPCurrentStrength"};
constexpr Envelope shock{"PPInstantShock", "PPIFadeInTimer", "PPIFadeInStart", "PPIPeakDurationTimer", "PPIFadeOutTimer",
                         "PPITargetStrength", "PPICurrentStrength"};
constexpr Envelope distortion{"PPDistortion", "PPDFadeInTimer", "PPDFadeInStart", "PPDPeakDurationTimer",
                              "PPDFadeOutTimer", "PPDTargetStrength", "PPDCurrentStrength"};
// The heavy grenade adds to the plain strength: it starts from there and keeps no strength of its own.
constexpr Envelope heavy{"PPStrengthHeavy", "PPFadeInTimerHeavy", "PPFadeInStartHeavy", "PPPeakDurationTimerHeavy",
                         "PPFadeOutTimerHeavy", "PPTargetStrengthHeavy", nullptr};
// The charge of the reaction time always starts from zero.
constexpr Envelope charged{"PPStrengthCharged", "PPFadeInTimerCharged", nullptr, "PPPeakDurationTimerCharged",
                           "PPFadeOutTimerCharged", "PPTargetStrengthCharged", "PPCurrentStrengthCharged"};
// The colour that a wound takes away: the manager holds this one itself.
constexpr Envelope wound{"PPHealthSaturationSettings", "PPHSSFadeInTimer", "PPHSSFadeInStart", "PPHSSPeakDurationTimer",
                         "PPHSSFadeOutTimer", "PPHSSTargetStrength", "PPHSSCurrentStrength"};

struct Settings {
    Name parameter;
    float in = 0.f, peak = 0.f, out = 0.f;
};
// Reads the members of one struct of an effect.
auto reader_of(World& w, Object* effect, const char* settings) {
    auto* p = w.prop_of(effect, settings);
    auto* type = p && p->pk == PropKind::Struct ? prop_struct_type(p) : nullptr;
    if (!type) throw VmError{std::string("invalid HUD effect settings: ") + settings};
    return [type, at = effect->props + p->offset](const char* name, void* out, int size) {
        auto* f = type->find_prop(names().make(name));
        if (!f || f->size() != size) throw VmError{std::string("invalid HUD effect settings: ") + name};
        std::memcpy(out, at + f->offset, size_t(size));
    };
}
// Where the four values lie in the objects of one class, found once.
struct SettingsPlace {
    const Class* cls = nullptr;
    const char* settings = nullptr;
    int32_t parameter = 0, in = 0, peak = 0, out = 0;
};
const SettingsPlace* settings_place(World& w, Object* effect, const Envelope& e) {
    static std::array<SettingsPlace, 16> kept;
    static size_t next = 0;
    static uint64_t generation = 0;
    if (world_ticks_slow) return nullptr;
    if (generation != class_generation()) {
        kept.fill({});
        generation = class_generation();
    }
    for (const auto& place : kept)
        if (place.cls == effect->cls && place.settings == e.settings) return &place;
    auto* p = w.prop_of(effect, e.settings);
    auto* type = p && p->pk == PropKind::Struct ? prop_struct_type(p) : nullptr;
    SettingsPlace place{effect->cls, e.settings};
    bool whole = type != nullptr;
    const auto find = [&](const char* name, size_t size, int32_t& at) {
        const auto* f = apt::find_property(type, name);
        if (!f || f->size() != int(size)) whole = false;
        else at = p->offset + f->offset;
    };
    find("ParameterName", sizeof(Name), place.parameter);
    find("FadeInDuration", sizeof(float), place.in);
    find("Duration", sizeof(float), place.peak);
    find("FadeOutDuration", sizeof(float), place.out);
    if (!whole) return nullptr;
    auto& slot = kept[next++ % kept.size()];
    slot = place;
    return &slot;
}
Settings settings_by_name(World& w, Object* effect, const Envelope& e) {
    const auto read = reader_of(w, effect, e.settings);
    Settings s;
    read("ParameterName", &s.parameter, sizeof s.parameter);
    read("FadeInDuration", &s.in, sizeof s.in);
    read("Duration", &s.peak, sizeof s.peak);
    read("FadeOutDuration", &s.out, sizeof s.out);
    return s;
}
Settings settings_of(World& w, Object* effect, const Envelope& e) {
    const auto* place = settings_place(w, effect, e);
    if (!place) return settings_by_name(w, effect, e);
    Settings s;
    std::memcpy(&s.parameter, effect->props + place->parameter, sizeof s.parameter);
    std::memcpy(&s.in, effect->props + place->in, sizeof s.in);
    std::memcpy(&s.peak, effect->props + place->peak, sizeof s.peak);
    std::memcpy(&s.out, effect->props + place->out, sizeof s.out);
#if ME_HOST_CHECKS
    static const bool check = std::getenv("ME_CHECK_FIELD_ROWS") != nullptr;
    if (check) {
        const auto named = settings_by_name(w, effect, e);
        if (s.parameter != named.parameter || std::memcmp(&s.in, &named.in, 4) || std::memcmp(&s.peak, &named.peak, 4) || std::memcmp(&s.out, &named.out, 4))
            throw std::logic_error(std::string("other HUD effect settings: ") + e.settings);
    }
#endif
    return s;
}

// 0x00d0fd90 with zero tangents: from `from` at 0 to `to` at 1. The PC sums it in 53 bits.
double curve(float from, float to, float t) {
    const float t2 = t * t;
    const float t3 = t * t2;
    const double three = float(3. * t2), two = 2. * t3;
    return double(from) * ((two - three) + 1.) + double(to) * (three - two);
}

void begin(World& w, Object* effect, const Envelope& e, float strength) {
    const auto s = settings_of(w, effect, e);
    const float now = w.get_float(effect, e.current ? e.current : plain.current);
    w.set_float(effect, e.in, s.in);
    w.set_float(effect, e.peak, s.peak);
    w.set_float(effect, e.out, s.out);
    w.set_float(effect, e.start, now);
    w.set_float(effect, e.target, std::min(1.f, now + strength));
}

// Gives the strength of this tick. The heavy grenade adds it before it is rounded.
double step(World& w, Object* effect, const Envelope& e, const Settings& s, float dt) {
    const float target = w.get_float(effect, e.target);
    double value = 0.;
    auto count = [&](const char* timer, float duration, auto strength) {
        const float left = w.get_float(effect, timer);
        if (left <= 0.f || duration <= 0.f) return false;
        value = strength(left / duration);
        w.set_float(effect, timer, left - dt);
        return true;
    };
    const bool running =
        count(e.in, s.in, [&](float t) {
            const double up = curve(target, e.start ? w.get_float(effect, e.start) : 0.f, t);
            return up <= .001f ? double(.001f) : double(float(up));
        }) ||
        count(e.peak, s.peak, [&](float) { return double(target); }) ||
        count(e.out, s.out, [&](float t) { return curve(0.f, target, t); });
    if (e.current) {
        w.set_float(effect, e.current, float(value));
        if (!running) w.set_float(effect, e.target, 0.f);
    }
    return value;
}

float unit(float value) { return value >= 0.f ? std::min(1.f, value) : 0.f; }  // no number gives 0, as on the PC
void show(World& w, Object* effect, bool visible) {
    if (auto* pp = w.get_object(effect, "Effect")) w.set_bool(pp, "bShowInGame", visible);
}
void set_scalar(World& w, Object* effect, Name parameter, float value) {
    if (auto* instance = w.get_object(effect, "MaterialInstance")) me_set_material_scalar(instance, parameter, value);
}
Name direction_name(World& w, Object* effect) {
    auto* p = w.prop_of(effect, "DirectionName");
    Name name;
    std::memcpy(&name, effect->props + p->offset, sizeof name);
    return name;
}
bool has(World& w, Object* effect, const char* field) { return w.prop_of(effect, field) != nullptr; }

// 0x01262ab0.
void step_plain(World& w, Object* effect, float dt) {
    const auto s = settings_of(w, effect, plain);
    const float now = float(step(w, effect, plain, s, dt));
    set_scalar(w, effect, s.parameter, unit(now));
    show(w, effect, now > 0.f);
    if (!(now > 0.f)) w.set_bool(effect, "bIsActive", false);
}
void keep_shown(World& w, Object* effect) {
    show(w, effect, true);
    w.set_bool(effect, "bIsActive", true);
}

// 0x01262db0.
void step_charged(World& w, Object* effect, float dt) {
    const auto s = settings_of(w, effect, charged);
    const float now = float(step(w, effect, charged, s, dt));
    set_scalar(w, effect, s.parameter, now);
    if (now > 0.f) keep_shown(w, effect);
    else w.set_bool(effect, "bIsActive", false);
}
}  // namespace

// The slot 0x114 of the class: 0x01262a60, the taser 0x01262f80, a fall 0x01263220, a blow 0x012634b0, a grenade
// 0x01263530.
void me_start_hud_effect(World& w, Object* effect, float strength, float direction) {
    if (has(w, effect, "DirectionName")) set_scalar(w, effect, direction_name(w, effect), direction);
    if (has(w, effect, distortion.settings)) begin(w, effect, distortion, strength);
    if (has(w, effect, shock.settings)) begin(w, effect, shock, strength);
    const uint8_t type = has(w, effect, heavy.settings) ? w.get_byte(effect, "Type") : 0;
    if (type < 2) begin(w, effect, type ? heavy : plain, strength);
    w.set_bool(effect, "bIsActive", true);
}

// The slot 0x118 of the class.
void me_step_hud_effect(World& w, Object* effect, float dt) {
    if (has(w, effect, charged.settings)) return step_charged(w, effect, dt);
    if (has(w, effect, shock.settings)) {  // 0x01263020
        const auto s = settings_of(w, effect, shock);
        const float now = float(step(w, effect, shock, s, dt));
        set_scalar(w, effect, s.parameter, unit(now));
        step_plain(w, effect, dt);
        if (now > 0.f) keep_shown(w, effect);
    } else if (has(w, effect, distortion.settings)) {  // 0x012632e0
        const auto s = settings_of(w, effect, distortion);
        set_scalar(w, effect, s.parameter, float(step(w, effect, distortion, s, dt)));
        step_plain(w, effect, dt);
        if (w.get_float(effect, distortion.target) > 0.f) keep_shown(w, effect);
    } else if (has(w, effect, heavy.settings)) {  // 0x012648b0
        step_plain(w, effect, dt);
        const auto s = settings_of(w, effect, heavy);
        const double sum = step(w, effect, heavy, s, dt) + double(w.get_float(effect, plain.current));
        w.set_float(effect, plain.current, float(sum));
        if (sum > 0.) {
            set_scalar(w, effect, s.parameter, float(sum));
            keep_shown(w, effect);
        } else {
            show(w, effect, false);
            w.set_bool(effect, "bIsActive", false);
        }
    } else {
        step_plain(w, effect, dt);
    }
}

// 0x01263760. It goes down from the strength of the tick before, not from its target.
void me_step_saturation_effect(World& w, Object* effect, float dt) {
    const auto s = settings_of(w, effect, plain);
    float now = w.get_float(effect, plain.current);
    auto count = [&](const char* timer, float duration, const char* from, const char* to) {
        const float left = w.get_float(effect, timer);
        if (left <= 0.f || duration <= 0.f) return false;
        const float rest = std::max(0.f, left - dt);
        w.set_float(effect, timer, rest);
        now = float(curve(w.get_float(effect, from), w.get_float(effect, to), rest / duration));
        w.set_float(effect, plain.current, now);
        return true;
    };
    if (!count(plain.in, s.in, plain.target, plain.start)) count(plain.out, s.out, plain.target, plain.current);
    if (now > 0.f) set_scalar(w, effect, s.parameter, now);
    show(w, effect, now > 0.f);
    if (!(now > 0.f)) w.set_bool(effect, "bIsActive", false);
}

namespace {
// 0x01261330. A weaker blur never takes the place of a stronger one, and the strongest is kept after its end.
void start_blur(World& w, Object* manager, Object* effect, const char* settings) {
    auto* lens = w.get_object(manager, "DOFAndBloomPP");
    if (!lens || !w.get_bool(manager, "bEnableHitEffectBlur")) return;
    float in, peak, out, focus, amount;
    const auto read = reader_of(w, effect, settings);
    read("FadeInDuration", &in, sizeof in);
    read("Duration", &peak, sizeof peak);
    read("FadeOutDuration", &out, sizeof out);
    read("FocusDistance", &focus, sizeof focus);
    read("MaxFarBlurAmount", &amount, sizeof amount);
    if (!(amount >= w.get_float(manager, "HitEffectMaxFarBlurAmount"))) return;
    w.set_float(manager, "HitEffectMaxFarBlurAmount", amount);
    w.set_float(manager, "HitEffectBlurTimer", peak);
    w.set_float(manager, "HitEffectBlurFadeInDuration", in);
    w.set_float(manager, "HitEffectBlurFadeInTimer", in);
    w.set_float(manager, "HitEffectBlurFadeInStart", w.get_float(lens, "MaxFarBlurAmount"));
    w.set_float(manager, "HitEffectBlurFadeOutDuration", out);
    w.set_float(manager, "HitEffectBlurFadeOutTimer", out);
    w.set_float(manager, "HitEffectFocusDistance", focus);
    w.set_float(manager, "HitEffectFocusDistanceStart", w.get_float(lens, "FocusDistance"));
}

// 0x01261e00.
void step_blur(World& w, Object* manager, float dt) {
    auto* lens = w.get_object(manager, "DOFAndBloomPP");
    if (!lens) return;
    const float amount = w.get_float(manager, "HitEffectMaxFarBlurAmount");
    const float focus = w.get_float(manager, "HitEffectFocusDistance");
    const float up = w.get_float(manager, "HitEffectBlurFadeInTimer");
    const float up_all = w.get_float(manager, "HitEffectBlurFadeInDuration");
    if (up > 0.f && up_all > 0.f) {
        const double now = curve(amount, w.get_float(manager, "HitEffectBlurFadeInStart"), up / up_all);
        w.set_float(lens, "MaxFarBlurAmount", now <= .001f ? .001f : float(now));
        w.set_float(manager, "HitEffectBlurFadeInTimer", up - dt);
        w.set_float(lens, "FocusDistance",
                    float(curve(focus, w.get_float(manager, "HitEffectFocusDistanceStart"), (up - dt) / up_all)));
        return;
    }
    if (const float left = w.get_float(manager, "HitEffectBlurTimer"); left > 0.f) {
        w.set_float(lens, "MaxFarBlurAmount", amount);
        w.set_float(manager, "HitEffectBlurTimer", left - dt);
        w.set_float(lens, "FocusDistance", focus);
        return;
    }
    const float down = w.get_float(manager, "HitEffectBlurFadeOutTimer");
    const float down_all = w.get_float(manager, "HitEffectBlurFadeOutDuration");
    if (!(down > 0.f && down_all > 0.f)) return;
    w.set_float(lens, "MaxFarBlurAmount", float(curve(0.f, amount, down / down_all)));
    w.set_float(manager, "HitEffectBlurFadeOutTimer", down - dt);
    const float rest = w.get_float(lens->cls->cdo, "FocusDistance");
    w.set_float(lens, "FocusDistance", float(curve(rest, focus, (down - dt) / down_all)));
}

// 0x01261be0: the picture of a wounded Faith, while she has less than her full health.
void step_health(World& w, Object* manager, float dt) {
    auto* effect = w.get_object(manager, "HealthEffect");
    auto* instance = w.get_object(manager, "HealthEffectMaterialInstance");
    if (!effect || !instance) return;
    auto* pawn = w.get_object(manager, "ThePlayerPawn");
    int32_t health = 0;
    std::memcpy(&health, pawn->props + w.prop_of(pawn, "Health")->offset, sizeof health);
    w.set_bool(effect, "bShowInGame", health < 100);
    if (health >= 100) return;
    me_set_material_scalar(instance, names().make("Health"), float(health) * .01f);
    const auto s = settings_of(w, manager, wound);
    me_set_material_scalar(instance, s.parameter, float(step(w, manager, wound, s, dt)));
}
}  // namespace

// 0x01262930. The part of the direction in her plane is not made a unit again (0x011714a0), so a hit from above or below
// counts as one from the side.
float me_hit_side(World& w, Object* pawn, Vec3 dir) {
    float x[3], y[3], z[3];
    const auto r = w.get_rot(pawn, "Rotation");
    rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
    const float square = dir.x * dir.x + dir.y * dir.y + dir.z * dir.z;
    const float unit = square < 1e-8f ? 0.f : 1.f / std::sqrt(square);
    dir = {dir.x * unit, dir.y * unit, dir.z * unit};
    const float up = dir.x * z[0] + dir.y * z[1] + dir.z * z[2];
    dir = {dir.x - up * z[0], dir.y - up * z[1], dir.z - up * z[2]};
    const float ahead = dir.x * x[0] + dir.y * x[1] + dir.z * x[2];
    const bool left = dir.x * y[0] + dir.y * y[1] + dir.z * y[2] < 0.f;
    const float angle = float(std::acos(double(std::min(std::fabs(ahead), 1.f))));
    const float turn = float(double(angle) * 57.29578f * (1.f / 360.f));
    if (ahead >= 0.f) return left && turn > 0.f ? 1.f - turn : turn;
    return left ? .5f + turn : .5f - turn;
}

// DisplayHit 0x01264410 without the view, the particles and the fade, which the answer names. `side` is where the hit
// came from, a full turn is 1.
MeHitOrder me_start_hit(World& w, Object* manager, int damage, uint8_t kind, float side) {
    MeHitOrder order;
    if (kind > 7) return order;
    damage = std::min(damage, 100);
    const float strength = float(damage) * .01f;
    const bool drawn = w.get_bool(manager, "bEnableHitEffectPP");
    auto* pawn = w.get_object(manager, "ThePlayerPawn");
    auto effect_of = [&](const char* name) {
        auto* effect = w.get_object(manager, name);
        if (!effect) throw VmError{std::string("no HUD effect ") + name};
        return effect;
    };
    auto start = [&](Object* effect, float amount, float direction) {
        if (drawn && w.get_bool(effect, "bEnablePPEffect")) me_start_hud_effect(w, effect, amount, direction);
    };
    // The next bullet or taser waits for the end of the last one.
    auto throttled = [&] {
        if (w.get_float(manager, "SpazzElapse") != 0.f) return true;
        w.set_float(manager, "SpazzElapse", w.get_float(manager, "SpazzThrottle"));
        return false;
    };
    // 0x012624e0.
    auto wounded = [&] {
        if (w.get_bool(manager, "bEnableHealthEffect")) begin(w, manager, wound, strength);
    };
    auto level = [&](const char* field) { return w.get_float(pawn, field) * .01f; };
    Object* effect = nullptr;
    const char* blur = "Blur";
    switch (kind) {
    case 0:
        if (throttled()) return order;
        wounded();
        effect = effect_of("BulletHitEffect");
        order.view = order.particles = true;
        break;
    case 1:
        if (throttled()) return order;
        effect = effect_of("TaserHitEffect");
        start(effect, level("TaserDamageLevel"), 0.f);
        order.view = order.particles = order.taser = true;
        break;
    case 2:
        effect = effect_of("ElectricShockHitEffect");
        start(effect, level("TaserDamageLevel"), 0.f);
        break;
    case 3:
        wounded();
        effect = effect_of("ExplosionDamageEffect");
        order.view = true;
        break;
    case 4:
        wounded();
        effect = effect_of("FallDamageEffect");
        if (drawn && w.get_bool(manager, "bEnableFallDamageEffect")) {
            if (damage < 100) start(effect, strength, .5f);
            else order.black = true;
        }
        order.view = true;
        break;
    case 5:
        wounded();
        effect = effect_of("MeleeHitEffect");
        start(effect, strength, side);
        break;
    default:
        effect = effect_of("FlashbangEffect");
        if (drawn && w.get_bool(effect, "bEnablePPEffect")) w.set_byte(effect, "Type", uint8_t(kind - 6));
        start(effect, level("StunDamageLevel"), 0.f);
        if (kind == 7) blur = "BlurHeavy";
        break;
    }
    start_blur(w, manager, effect, blur);
    return order;
}

namespace {
bool shown(World& w, Object* effect) { return effect && w.get_bool(effect, "bShowInGame"); }
void show_effect(World& w, Object* effect, bool visible) {
    if (effect) w.set_bool(effect, "bShowInGame", visible);
}
void set_named(Object* instance, const char* parameter, float value) {
    if (instance) me_set_material_scalar(instance, names().make(parameter), value);
}

// 0x01262080: the picture of a death goes to black, and the health with it.
void step_death(World& w, Object* manager, float dt) {
    auto* instance = w.get_object(manager, "DeathEffectMaterialInstance");
    const float amount = w.get_float(manager, "DeathEffectSpeed") * dt + me_material_scalar(w, instance, "DeathAmount");
    set_named(instance, "DeathAmount", std::min(1.f, amount));
    if (!w.get_bool(manager, "bEnableHealthEffect")) return;
    show_effect(w, w.get_object(manager, "HealthEffect"), true);
    set_named(w.get_object(manager, "HealthEffectMaterialInstance"), "Health", 0.f);
}

// 0x01262ca0: how much time is slowed, and what she aims at.
void step_reaction_time(World& w, Object* effect, float time_dilation) {
    if (!w.get_bool(effect, "bEnablePPEffect")) return;
    const float strength = std::clamp(1.f - time_dilation, 0.f, 1.f);
    w.set_float(effect, "PPCurrentStrength", strength);
    auto* pp = w.get_object(effect, "Effect");
    if (!(strength > 0.f)) {
        show_effect(w, pp, false);
        w.set_float(effect, "UsedTargetingDistance", -1.f);
        return;
    }
    float used = w.get_float(effect, "NormalizedTargetingDistance");
    if (const float before = w.get_float(effect, "UsedTargetingDistance"); !(before < 0.f))
        used = (used - before) * w.get_float(effect, "TargetingDistanceFilter") + before;
    w.set_float(effect, "UsedTargetingDistance", used);
    auto* instance = w.get_object(effect, "MaterialInstance");
    if (instance) me_set_material_scalar(instance, settings_of(w, effect, plain).parameter, strength);
    set_named(instance, "FXFScreen_PlayerAimingDistance", used);
    show_effect(w, pp, true);
}

// 0x01264300. The focus of the camera is kept while the time is slow, and given back after.
void step_slow_time(World& w, Object* manager, float dt) {
    auto* effect = w.get_object(manager, "ReactionTimeEffect");
    auto* focus = w.get_object(manager, "DOFAndBloomPP");
    if (!effect) return;
    const auto give = [&](Object* to, const char* name, Object* from, const char* value) {
        if (to && from) w.set_float(to, name, w.get_float(from, value));
    };
    if (w.get_bool(manager, "bReactionTimeActivated")) {
        if (!shown(w, w.get_object(effect, "Effect"))) {
            give(effect, "MaxNearBlurAmountBackUp", focus, "MaxNearBlurAmount");
            give(effect, "MaxFarBlurAmountBackUp", focus, "MaxFarBlurAmount");
        }
        step_reaction_time(w, effect, w.get_float(w.get_object(w.get_object(manager, "ThePlayerPawn"), "WorldInfo"), "TimeDilation"));
        give(focus, "MaxNearBlurAmount", effect, "DOFMaxNearBlurAmount");
        give(focus, "MaxFarBlurAmount", effect, "DOFMaxFarBlurAmount");
        if (focus) w.set_float(focus, "FocusDistance", w.get_float(w.get_object(manager, "TheHUD"), "TargetingMaxDistance") * w.get_float(effect, "UsedTargetingDistance"));
    } else if (w.get_bool(effect, "bIsActive")) {
        me_step_hud_effect(w, effect, dt);
    } else if (auto* pp = w.get_object(effect, "Effect"); shown(w, pp)) {
        show_effect(w, pp, false);
        give(focus, "MaxNearBlurAmount", effect, "MaxNearBlurAmountBackUp");
        give(focus, "MaxFarBlurAmount", effect, "MaxFarBlurAmountBackUp");
    }
}
}  // namespace

namespace {
struct ManagerFields {
    enum { Spazz, DeathOn, Death, SaturationOn, Saturation, Pawn, HitOn, BlurOn, Effects, ParticlesOn, HealthOn, Health, HealthInstance, SlowOn,
           Slow, SlowNow, Lens, BlurIn, BlurInAll, BlurHold, BlurOut, BlurOutAll, SparksOn, Count };
};
struct EffectFields {
    enum { Active, Enabled, Count };
};

// The same tick with the places of the fields. A part with something to do goes on by name. False: nothing was done.
bool step_bound(World& w, Object* manager, float dt, float real) {
    using M = ManagerFields;
    static FieldRows<M::Count> manager_rows{{{{"SpazzElapse", PropKind::Float}, {"bEnableDeathEffect", PropKind::Bool},
        {"DeathEffect", PropKind::Object}, {"bEnableSaturationEffect", PropKind::Bool}, {"SaturationEffect", PropKind::Object},
        {"ThePlayerPawn", PropKind::Object}, {"bEnableHitEffect", PropKind::Bool}, {"bEnableHitEffectBlur", PropKind::Bool},
        {"HudImpactEffects", PropKind::Array}, {"bEnableHitEffectPP", PropKind::Bool}, {"bEnableHealthEffect", PropKind::Bool},
        {"HealthEffect", PropKind::Object}, {"HealthEffectMaterialInstance", PropKind::Object},
        {"bEnableReactionTimeEffect", PropKind::Bool}, {"ReactionTimeEffect", PropKind::Object},
        {"bReactionTimeActivated", PropKind::Bool}, {"DOFAndBloomPP", PropKind::Object}, {"HitEffectBlurFadeInTimer", PropKind::Float},
        {"HitEffectBlurFadeInDuration", PropKind::Float}, {"HitEffectBlurTimer", PropKind::Float},
        {"HitEffectBlurFadeOutTimer", PropKind::Float}, {"HitEffectBlurFadeOutDuration", PropKind::Float},
        {"bEnableHitEffectParticles", PropKind::Bool}}}};
    static FieldRows<EffectFields::Count> effect_rows{{{{"bIsActive", PropKind::Bool}, {"bEnablePPEffect", PropKind::Bool}}}};
    static FieldRows<1> picture_rows{{{{"bShowInGame", PropKind::Bool}}}};
    static FieldRows<1> shown_rows{{{{"Effect", PropKind::Object}}}};
    static FieldRows<1> pawn_rows{{{{"Health", PropKind::Int}}}};
    const auto* at = manager_rows.of(w, manager, world_ticks_slow);
    if (!at) return false;
    const auto on = [&](int field) { return at[field].flag(manager); };
    const auto runs = [&](Object* effect) {
        const auto* flags = effect_rows.of(w, effect, world_ticks_slow);
        return flags ? flags[EffectFields::Active].flag(effect) && flags[EffectFields::Enabled].flag(effect)
                     : w.get_bool(effect, "bIsActive") && w.get_bool(effect, "bEnablePPEffect");
    };
    const auto seen = [&](Object* picture) {
        const auto* flag = picture_rows.of(w, picture, world_ticks_slow);
        return flag ? flag->flag(picture) : shown(w, picture);
    };
    const float wait = at[M::Spazz].number(manager) - dt;
    at[M::Spazz].set(w, manager, wait >= 0.f ? wait : 0.f);
    if (on(M::DeathOn) && seen(at[M::Death].link(manager))) step_death(w, manager, dt);
    auto* saturation = at[M::Saturation].link(manager);
    if (saturation && on(M::SaturationOn) && runs(saturation)) me_step_saturation_effect(w, saturation, real);
    auto* pawn = at[M::Pawn].link(manager);
    if (!pawn) return true;
    if (on(M::HitOn)) {
        if (on(M::BlurOn) && at[M::Lens].link(manager)) {
            const auto running = [&](int left, int all) { return at[left].number(manager) > 0.f && at[all].number(manager) > 0.f; };
            if (running(M::BlurIn, M::BlurInAll) || at[M::BlurHold].number(manager) > 0.f || running(M::BlurOut, M::BlurOutAll))
                step_blur(w, manager, dt);
        }
        if (on(M::ParticlesOn)) {
            const auto effects = at[M::Effects].read<ScriptArray>(manager);
            for (int i = 0; effects.data && i < effects.num; ++i)
                if (auto* effect = static_cast<Object* const*>(effects.data)[i]; effect && runs(effect))
                    me_step_hud_effect(w, effect, dt);
        }
        if (on(M::SparksOn)) me_step_hit_sparks(w, manager);
    }
    if (on(M::HealthOn)) {
        auto* effect = at[M::Health].link(manager);
        const auto* health = pawn_rows.of(w, pawn, world_ticks_slow);
        const auto* picture = picture_rows.of(w, effect, world_ticks_slow);
        // Unhurt, the picture is only kept away.
        if (health && picture && at[M::HealthInstance].link(manager) && health->read<int32_t>(pawn) >= 100) picture->set_flag(w, effect, false);
        else step_health(w, manager, dt);
    }
    if (on(M::SlowOn)) {
        auto* effect = at[M::Slow].link(manager);
        const auto* flags = effect_rows.of(w, effect, world_ticks_slow);
        const auto* picture = shown_rows.of(w, effect, world_ticks_slow);
        const bool rests = flags && picture && !on(M::SlowNow) && !flags[EffectFields::Active].flag(effect) && !seen(picture->link(effect));
        if (!rests) step_slow_time(w, manager, dt);
    }
    return true;
}
}  // namespace

// The tick of the manager, 0x01265490 with 0x01262030. An effect that the chain does not hold is off.
void me_step_hud_effects(World& w, Object* hud, float dt, float real) {
    auto* manager = w.get_object(hud, "EffectManager");
    if (!manager || step_bound(w, manager, dt, real)) return;
    const auto on = [&](const char* name) { return w.get_bool(manager, name); };
    const auto runs = [&](Object* effect) { return w.get_bool(effect, "bIsActive") && w.get_bool(effect, "bEnablePPEffect"); };
    const float wait = w.get_float(manager, "SpazzElapse") - dt;
    w.set_float(manager, "SpazzElapse", wait >= 0.f ? wait : 0.f);
    if (on("bEnableDeathEffect") && shown(w, w.get_object(manager, "DeathEffect"))) step_death(w, manager, dt);
    auto* saturation = w.get_object(manager, "SaturationEffect");
    if (saturation && on("bEnableSaturationEffect") && runs(saturation)) me_step_saturation_effect(w, saturation, real);
    if (!w.get_object(manager, "ThePlayerPawn")) return;
    if (on("bEnableHitEffect")) {
        if (on("bEnableHitEffectBlur")) step_blur(w, manager, dt);
        auto* list = w.prop_of(manager, "HudImpactEffects");
        if (on("bEnableHitEffectPP") && list && list->pk == PropKind::Array) {
            ScriptArray effects{};
            std::memcpy(&effects, manager->props + list->offset, sizeof effects);
            for (int i = 0; effects.data && i < effects.num; ++i)
                if (auto* effect = static_cast<Object* const*>(effects.data)[i]; effect && runs(effect))
                    me_step_hud_effect(w, effect, dt);
        }
        if (on("bEnableHitEffectParticles")) me_step_hit_sparks(w, manager);
    }
    if (on("bEnableHealthEffect")) step_health(w, manager, dt);
    if (on("bEnableReactionTimeEffect")) step_slow_time(w, manager, dt);
}
}  // namespace amr
