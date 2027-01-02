#include "me_training.h"
#include "me_ai.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>

#include "actor_collision.h"
#include "anim.h"
#include "animtree.h"
#include "field_row.h"
#include "me_sp01.h"
#include "me_world.h"
#include "natives_engine.h"
#include "particle_source.h"
#include "screen_film.h"
#include "pose_plan.h"
#include "ue_math.h"

namespace amr {
namespace {

void remove_from_navigation(Vm& vm, Frame& frame, Object* pickup, uint8_t*) {
    vm.finish(frame);
    auto& w = *vm.world;
    // ADroppedPickup::RemoveFromNavigation (0x00fa2e90). A newer pickup
    // may already have taken over this navigation point.
    auto* point = w.get_object(pickup, "PickupCache");
    if (point && w.get_object(point, "InventoryCache") == pickup)
        w.set_object(point, "InventoryCache", nullptr);
}

// ADroppedPickup::AddToNavigation (0x00fa7530) looks for a node that a player reaches within 1200 of the weapon and
// writes the weapon to its InventoryCache, for the search of a bot for things to pick up. No script and no other
// function of this game reads InventoryCache, InventoryDist or PickupCache, so the search is not made.
void add_to_navigation(Vm& vm, Frame& frame, Object*, uint8_t*) { vm.finish(frame); }

// UMaterialInterface::GetPhysicalMaterial (0x00d60620): 0x00e79db0 for a material, 0x00e969e0 for an instance.
void get_physical_material(Vm& vm, Frame& frame, Object* material, uint8_t* result) {
    vm.finish(frame);
    auto* physical = render_physical_material(*vm.world, material);
    if (result) std::memcpy(result, &physical, sizeof physical);
}

// The box of the cylinders that collide (0x00b965e0). A pawn of a level takes it too (0x00f36d80), a node of the
// paths has its own cylinder first (0x00eaa0e0).
void get_bounding_cylinder(Vm& vm, Frame& frame, Object* self, uint8_t*) {
    float unused[2]{};
    Property* prop = nullptr;
    auto* radius = vm.get_ref(frame, reinterpret_cast<uint8_t*>(&unused[0]), &prop);
    auto* height = vm.get_ref(frame, reinterpret_cast<uint8_t*>(&unused[1]), &prop);
    vm.finish(frame);
    auto& w = *vm.world;
    auto size = actor_bounding_cylinder(w, self);
    if (apt::is_a(self, "NavigationPoint"))
        if (auto* own = w.get_object(self, "CylinderComponent"))
            size = {w.get_float(own, "CollisionRadius"), w.get_float(own, "CollisionHeight")};
    if (radius) std::memcpy(radius, &size.radius, sizeof size.radius);
    if (height) std::memcpy(height, &size.height, sizeof size.height);
}

// ACrowdAgent::PlayDeath (0x00fbca90). One of the death animations of his spawner, blended in over its ActionBlendTime.
// He takes no other action afterwards, and stays where he is: the script then takes his collision away.
void play_crowd_death(Vm& vm, Frame& frame, Object* agent, uint8_t*) {
    vm.finish(frame);
    auto& w = *vm.world;
    auto* spawner = w.get_object(agent, "Spawner");
    auto* sequence = w.get_object(agent, "ActionSeqNode");
    auto* blend = w.get_object(agent, "ActionBlendNode");
    const auto names_of_death = apt::property(spawner, "DeathAnimNames");
    w.set_byte(agent, "AgentState", 1);
    if (const int count = names_of_death.array().num; count > 0 && sequence && blend) {
        const auto name = names_of_death.element(int(core_natives_crt_rand()) % count).as<Name>(PropKind::Name);
        const float one = 1, none = 0, time = w.get_float(spawner, "ActionBlendTime");
        const auto arg = [](Function* fn, uint8_t* parms, const char* field, const auto& value) {
            std::memcpy(parms + fn->find_prop(names().make(field))->offset, &value, sizeof value);
        };
        w.event_parms(sequence, "SetAnim", [&](Function* fn, uint8_t* p) { arg(fn, p, "Sequence", name); });
        w.event_parms(sequence, "PlayAnim", [&](Function* fn, uint8_t* p) { arg(fn, p, "InRate", one), arg(fn, p, "StartTime", none); });
        w.event_parms(blend, "SetBlendTarget", [&](Function* fn, uint8_t* p) { arg(fn, p, "BlendTarget", one), arg(fn, p, "BlendTime", time); });
    }
    w.set_float(agent, "EndActionTime", 3.4e38f);
    w.set_bool(agent, "bRotateToTargetRot", false);
}

// The state of a film for the renderer, which plays it (core/screen_film.h): the parameter "film" of the TextureMovie.
void film_state(Vm& vm, Object* movie, float state) {
    if (vm.me_state) vm.me_state->material_params.set(movie->path(), "film", state);
}
// UTextureMovie::Play (0x00f3e060), Pause (0x00f3e140) and Stop (0x00f3e200).
void movie_play(Vm& vm, Frame& frame, Object* movie, uint8_t*) {
    vm.finish(frame);
    vm.world->set_bool(movie, "Paused", false);
    vm.world->set_bool(movie, "Stopped", false);
    film_state(vm, movie, kFilmPlays);
}
void movie_pause(Vm& vm, Frame& frame, Object* movie, uint8_t*) {
    vm.finish(frame);
    vm.world->set_bool(movie, "Paused", true);
    film_state(vm, movie, kFilmPaused);
}
void movie_stop(Vm& vm, Frame& frame, Object* movie, uint8_t*) {
    vm.finish(frame);
    vm.world->set_bool(movie, "Stopped", true);
    film_state(vm, movie, kFilmStopped);
}

void set_lighting_channels(Vm& vm, Frame& frame, Object* component, uint8_t*) {
    auto* channels = vm.world->prop_of(component, "LightingChannels");
    uint32_t mask = 0;
    if (!channels || channels->pk != PropKind::Struct || channels->size() != sizeof mask ||
        !component->props)
        vm.fail(&frame, "SetLightingChannels requires a primitive component");
    // SetupTemplate disables dynamic lighting on the partner's mesh. Evaluate
    // the argument first: it may read the component's previous channel mask.
    vm.get_struct(frame, &mask, sizeof mask);
    vm.finish(frame);
    std::memcpy(component->props + channels->offset, &mask, sizeof mask);
}

// 01226E10: when he blinks, and how far his lids are shut. 0.05 s to close, four ticks closed, 0.05 s to open. One time in
// five he does it twice.
float blink(World& w, Object* control) {
    const float now = w.get_float(w.world_info(), "TimeSeconds"), time = std::max(w.get_float(control, "BlinkTime"), 1e-3f);
    const auto since = [&](const char* stamp) { return now - w.get_float(control, stamp); };
    const auto random = [] { return float(core_natives_noise_rand() & 0x7fff) / 32767.f; };
    const auto frames = apt::property(control, "ClosedFrames");
    const auto closed = frames.as<int32_t>(PropKind::Int);
    const auto count_closed = [&](int32_t n) { std::memcpy(control->props + frames.property->offset, &n, sizeof n); };
    switch (w.get_byte(control, "BlinkingState")) {
    case 0:
        if (since("BlinkStartTime") <= 0.f) return 0.f;
        w.set_byte(control, "BlinkingState", 1);
        w.set_float(control, "BlinkStartTime", now + 2.f * time + (random() < .2f ? .05f : (random() + 1.f) * 3.f) + .05f);
        w.set_float(control, "ClosingTimeStamp", now);
        count_closed(0);
        return 0.f;
    case 1:
        if (const float part = since("ClosingTimeStamp") / time; part <= 1.f) return part;
        w.set_byte(control, "BlinkingState", 2);
        return 1.f;
    case 2:
        count_closed(closed + 1);
        if (closed == 2) {
            w.set_byte(control, "BlinkingState", 3);
            w.set_float(control, "OpeningTimeStamp", now);
        }
        return 1.f;
    default:
        if (const float part = since("OpeningTimeStamp") / time; part <= 1.f) return 1.f - part;
        w.set_byte(control, "BlinkingState", 0);
        return 0.f;
    }
}

// bot_heads_off: the angles alone, as before the look had a pose.
void head_focus_angles(World& w, Object* focus) {
    w.set_bool(focus, "bHasBeenUpdatedThisFrame", false);
    auto* control = w.get_object(focus, "HeadControl");
    auto* pawn = w.get_object(focus, "AiPawn");
    if (!control || !w.get_bool(control, "bInitialized") || !w.is_live(pawn)) return;
    if (!w.get_bool(focus, "bIsActivated")) {
        w.set_rot(focus, "HeadOffset", {});
        return;
    }
    Vec3 point{};
    if (auto* actor = w.get_object(focus, "FocusActor"); actor && w.is_live(actor)) {
        auto at = w.get_vec(actor, "Location");
        auto offset = w.get_vec(focus, "ActorOffset");
        point = {at.x + offset.x, at.y + offset.y, at.z + offset.z};
    } else if (auto* player = w.get_object(focus, "FocusPlayer"); player && w.is_live(player)) {
        point = w.get_vec(player, "Location");
        point.z += w.get_float(player, "BaseEyeHeight");
    } else {
        return;
    }
    w.set_vec(focus, "PointOfInterest", point);
    for (const char* key : {"EyeControl", "LeftEyeControl", "RightEyeControl"})
        if (auto* eye = w.get_object(control, key)) w.set_vec(eye, "TargetLocation", point);

    // Use eye height for the head origin so this pre-pose tick does not build
    // a second skeletal pose. Initialize converts the template limits to UU.
    auto at = w.get_vec(pawn, "Location");
    at.z += w.get_float(pawn, "BaseEyeHeight");
    const auto facing = w.get_rot(pawn, "Rotation");
    const float dir[] = {point.x - at.x, point.y - at.y, point.z - at.z};
    int32_t aim[3];
    vector_to_rot(dir, aim);
    auto limit = [&](int32_t delta, const char* low, const char* high) {
        auto min = apt::property(focus, low).as<int32_t>(PropKind::Int);
        auto max = apt::property(focus, high).as<int32_t>(PropKind::Int);
        if (min > max) std::swap(min, max);
        return std::clamp(int32_t(int16_t(delta)), min, max);
    };
    w.set_rot(focus, "HeadOffset", {
        limit(aim[0] - facing.pitch, "MinPitchLimit", "MaxPitchLimit"),
        limit(aim[1] - facing.yaw, "MinYawLimit", "MaxYawLimit"), 0});
}

namespace head {
// TdHeadFocusHandler
namespace focus {
enum { HeadControl, AiPawn, BHasBeenUpdatedThisFrame, BIsActivated, PointOfInterest, FocusActor, ActorOffset,
       FocusPlayer, HeadOffset, MinPitchLimit, MaxPitchLimit, MinYawLimit, MaxYawLimit, Count };
FieldRows<Count> rows{{{{"HeadControl", PropKind::Object}, {"AiPawn", PropKind::Object},
    {"bHasBeenUpdatedThisFrame", PropKind::Bool}, {"bIsActivated", PropKind::Bool},
    {"PointOfInterest", PropKind::Struct}, {"FocusActor", PropKind::Object}, {"ActorOffset", PropKind::Struct},
    {"FocusPlayer", PropKind::Object}, {"HeadOffset", PropKind::Struct}, {"MinPitchLimit", PropKind::Int},
    {"MaxPitchLimit", PropKind::Int}, {"MinYawLimit", PropKind::Int}, {"MaxYawLimit", PropKind::Int}}}};
}
// The controls of a head. The eyes come first, then the eyelids.
namespace control {
enum { EyeControl, LeftEyeControl, RightEyeControl, LeftUpEyelidControl, LeftLowEyelidControl, RightUpEyelidControl,
       RightLowEyelidControl, LeftUpEyelidControl2, LeftLowEyelidControl2, RightUpEyelidControl2,
       RightLowEyelidControl2, BInitialized, HeadOffsetYawControl, HeadOffsetPitchControl, BHasEyelids,
       BShouldUseEyelidControls, BYawActivated, Count };
FieldRows<Count> rows{{{{"EyeControl", PropKind::Object}, {"LeftEyeControl", PropKind::Object},
    {"RightEyeControl", PropKind::Object}, {"LeftUpEyelidControl", PropKind::Object},
    {"LeftLowEyelidControl", PropKind::Object}, {"RightUpEyelidControl", PropKind::Object},
    {"RightLowEyelidControl", PropKind::Object}, {"LeftUpEyelidControl2", PropKind::Object},
    {"LeftLowEyelidControl2", PropKind::Object}, {"RightUpEyelidControl2", PropKind::Object},
    {"RightLowEyelidControl2", PropKind::Object}, {"bInitialized", PropKind::Bool},
    {"HeadOffsetYawControl", PropKind::Object}, {"HeadOffsetPitchControl", PropKind::Object},
    {"bHasEyelids", PropKind::Bool}, {"bShouldUseEyelidControls", PropKind::Bool}, {"bYawActivated", PropKind::Bool}}}};
}
// The policeman.
namespace body {
enum { Location, Rotation, MyController, Mesh3p, LastRenderTime, MovementState, BHeadPitchAlwaysOk,
       CurrentWalkingState, Count };
FieldRows<Count> rows{{{{"Location", PropKind::Struct}, {"Rotation", PropKind::Struct},
    {"myController", PropKind::Object}, {"Mesh3p", PropKind::Object}, {"LastRenderTime", PropKind::Float},
    {"MovementState", PropKind::Byte}, {"bHeadPitchAlwaysOk", PropKind::Bool}, {"CurrentWalkingState", PropKind::Byte}}}};
}
// His template.
namespace settings {
enum { YawLimitDrop, YawLimitActivate, HeadAimScale, MinEyesOffsetUpper, MinEyesOffsetLower, MaxEyesOffsetUpper,
       MaxEyesOffsetLower, ClosedEyeOffsetUpper, ClosedEyeOffsetLower, ShouldBlink, Count };
FieldRows<Count> rows{{{{"YawLimitDrop", PropKind::Float}, {"YawLimitActivate", PropKind::Float},
    {"HeadAimScale", PropKind::Float}, {"MinEyesOffsetUpper", PropKind::Float},
    {"MinEyesOffsetLower", PropKind::Float}, {"MaxEyesOffsetUpper", PropKind::Float},
    {"MaxEyesOffsetLower", PropKind::Float}, {"ClosedEyeOffsetUpper", PropKind::Float},
    {"ClosedEyeOffsetLower", PropKind::Float}, {"ShouldBlink", PropKind::Bool}}}};
}
}  // namespace head

// TdHeadFocusHandler.Tick (GOG 01227930, 01227270). The head and the eyes of a policeman follow an actor or the view of the
// player. The pose measures the rest: how far the clip already turns his head from his chest.
void head_focus(World& w, Object* focus) {
    namespace hf = head::focus;
    namespace hc = head::control;
    namespace hb = head::body;
    namespace hs = head::settings;
    const FieldView handler(hf::rows, w, focus, head_focus_bind_slow);
    handler.set(hf::BHasBeenUpdatedThisFrame, false);
    auto* control = handler.link(hf::HeadControl);
    auto* pawn = handler.link(hf::AiPawn);
    const FieldView parts(hc::rows, w, control, head_focus_bind_slow);
    if (!control || !parts.flag(hc::BInitialized) || !w.is_live(pawn)) return;
    const FieldView body(hb::rows, w, pawn, head_focus_bind_slow);
    auto* bot = body.link(hb::MyController);
    auto* manager = bot ? w.get_object(bot, "AIManager") : nullptr;
    if (!manager) return;
    auto* yaw = parts.link(hc::HeadOffsetYawControl);
    const auto blend = [&](Object* part, bool on, float in, float out) {
        if (part) me_set_control_strength(w, part, on ? 1.f : 0.f, on ? in : out);
    };
    bool lids = false, looks = false, nods = false;  // the eyes and the yaw of the head; its pitch
    if (handler.flag(hf::BIsActivated)) {
        Vec3 point = handler.place(hf::PointOfInterest);
        if (auto* actor = handler.link(hf::FocusActor)) {
            const auto at = w.get_vec(actor, "Location"), offset = handler.place(hf::ActorOffset);
            point = {at.x + offset.x, at.y + offset.y, at.z + offset.z};
        } else if (auto* player = handler.link(hf::FocusPlayer)) {
            auto* controller = w.get_object(player, "Controller");
            if (!controller || !apt::is_a(controller, "PlayerController")) return;
            point = w.get_vec(manager, "PlayerViewLocation");
        }
        handler.set(hf::PointOfInterest, point);
        static FieldRows<1> eye_rows{{{{"TargetLocation", PropKind::Struct}}}};
        for (int key = hc::EyeControl; key <= hc::RightEyeControl; ++key)
            if (auto* eye = parts.link(key)) FieldView(eye_rows, w, eye, head_focus_bind_slow).set(0, point);

        auto* mesh = body.link(hb::Mesh3p);
        auto* tree = animtree_runtime(w, mesh);
        auto* settings = w.get_object(bot, "myTemplate");
        const FieldView habits(hs::rows, w, settings, head_focus_bind_slow);
        const int chest = tree ? tree->head_chest() : -1;
        static const Name eyes = names().make("EyeJoint"), hand = names().make("RightWeapon");
        int eye = -1, weapon = -1;
        if (chest < 0 || !settings || !tree->find_bone_index(eyes, &eye) || eye < 0) return;
        const auto turned = body.turn(hb::Rotation);
        const float floor = body.place(hb::Location).z;
        auto chest_turn = tree->head_aim().chest_turn;
        auto eye_height = tree->head_aim().eye_height;
        // 00D24BF3: a body that nobody has seen for a second keeps its pose, and he looks from that one.
        if (!tree->head_aim().measured || w.get_bool(mesh, "bUpdateSkelWhenNotRendered") ||
            body.number(hb::LastRenderTime) > w.get_float(w.world_info(), "TimeSeconds") - 1.f) {
            // His aim asks for the weapon next. The three bones together cost little more than one.
            AnimTreeRuntime::BoneMatrices bones;
            if (!tree->bone_matrices(bones, true)) return;
            if (tree->find_bone_index(hand, &weapon) && weapon >= 0) bones.prepare({chest, eye, weapon});
            else bones.prepare({chest, eye});
            Mat4 breast, sight;
            if (!bones.get(chest, breast) || !bones.get(eye, sight)) return;
            int32_t facing[3];
            vector_to_rot(&breast.m[8], facing);
            chest_turn = facing[1] - turned.yaw, eye_height = sight.m[14] - floor;
        }
        const auto at = body.place(hb::Location);
        const float dir[] = {point.x - at.x, point.y - at.y, point.z - floor - eye_height};
        int32_t aim[3];
        vector_to_rot(dir, aim);
        const Rot3 offset{int16_t(aim[0] - turned.pitch), int16_t(aim[1] - turned.yaw - chest_turn), int16_t(aim[2])};
        handler.set(hf::HeadOffset, offset);
        const bool was = yaw && w.get_float(yaw, "StrengthTarget") == 1.f;
        looks = std::fabs(float(offset.yaw) * (360.f / 65536.f)) <
                habits.number(was ? hs::YawLimitDrop : hs::YawLimitActivate);
        // 01226440: walking and turning on the spot keep the clip's own nod.
        const int move = body.byte(hb::MovementState);
        nods = body.flag(hb::BHeadPitchAlwaysOk) || body.byte(hb::CurrentWalkingState) == 4 ||
               (move != 1 && move != 45 && move != 42 && move != 41);
        const float share = habits.number(hs::HeadAimScale);
        const int32_t pitch = std::min(std::max(int32_t(float(offset.pitch) * share), handler.whole(hf::MinPitchLimit)),
                                       handler.whole(hf::MaxPitchLimit));
        HeadAim head{pitch, int32_t(float(offset.yaw) * share), handler.whole(hf::MinYawLimit), handler.whole(hf::MaxYawLimit), point, {},
                     chest_turn, eye_height, true};
        lids = parts.flag(hc::BHasEyelids) && parts.flag(hc::BShouldUseEyelidControls);
        if (lids) {
            const auto of = [&](int key) { return habits.number(key); };
            head.lids = {{of(hs::MinEyesOffsetUpper), of(hs::MinEyesOffsetLower)}, {of(hs::MaxEyesOffsetUpper), of(hs::MaxEyesOffsetLower)},
                         {of(hs::ClosedEyeOffsetUpper), of(hs::ClosedEyeOffsetLower)}, tree->head_aim().lids.shut, tree->head_aim().lids.shut_before};
            head.lids.blink(habits.flag(hs::ShouldBlink) ? blink(w, control) : 0.f);
        }
        tree->aim_head(head);
    }
    for (int key = hc::EyeControl; key <= hc::RightEyeControl; ++key) blend(parts.link(key), looks, .05f, .2f);
    blend(yaw, looks, .2f, .2f);
    // 012267F0: a head without eyelids keeps the strengths it has.
    if (parts.flag(hc::BHasEyelids)) {
        for (int key = hc::LeftUpEyelidControl; key <= hc::RightLowEyelidControl2; ++key) blend(parts.link(key), looks && lids, .2f, .2f);
    }
    parts.set(hc::BYawActivated, looks);
    blend(parts.link(hc::HeadOffsetPitchControl), nods, .2f, .5f);
}

void tick_head_focus(Vm& vm, Frame& frame, Object* focus, uint8_t*) {
    vm.get_float(frame);
    vm.finish(frame);
    (bot_heads_off ? head_focus_angles : head_focus)(*vm.world, focus);
}

void is_child_bone_of(Vm& vm, Frame& frame, Object* component, uint8_t* result) {
    const auto child = names().str(vm.get_name(frame));
    const auto parent = names().str(vm.get_name(frame));
    vm.finish(frame);
    // UTdSkeletalMeshComponent::IsChildBoneOf follows the reference
    // skeleton's parent indices. The same bone is not its own descendant.
    const auto* tree = animtree_runtime(*vm.world, component);
    const auto* mesh = tree ? tree->mesh() : nullptr;
    uint32_t found = 0;
    if (mesh) {
        const auto& bones = mesh->bones;
        for (int i = 0; i < int(bones.size()); ++i) {
            if (bones[i].name != child) continue;
            int current = i;
            while (current > 0) {
                const int next = bones[current].parent;
                if (next < 0 || next >= current) break;
                if (bones[next].name == parent) {
                    found = 1;
                    break;
                }
                current = next;
            }
            break;
        }
    }
    if (result) std::memcpy(result, &found, sizeof found);
}

}  // namespace

void retain_me_training_assets(World& world) {
    // TdBotPawn.SetupTemplate loads these by string when the factory fires,
    // long after the tutorial packages released their export bytes.
    auto& lk = world.linker();
    auto* cls = lk.find_class("TdGame.AITemplate_Tutorial");
    if (!cls || !cls->cdo) return;
    std::vector<Object*> assets;
    const auto mesh = apt::property(cls->cdo, "SkeletalMesh").as<ScriptArray>(PropKind::Str);
    if (auto* skel = lk.find(str_get(mesh), "SkeletalMesh")) assets.push_back(skel);
    // Both the template and Kismet supply animation sets. Several actions
    // share one set, so keep each clip only once across all challenges.
    std::vector<Object*> retained_sets;
    auto retain_set = [&](Object* set) {
        if (!set || std::find(retained_sets.begin(), retained_sets.end(), set) != retained_sets.end())
            return;
        retained_sets.push_back(set);
        const auto sequences = apt::property(set, "Sequences");
        for (int j = 0; j < sequences.array().num; ++j)
            if (auto* seq = sequences.element(j).object()) assets.push_back(seq);
    };
    // TdPawn.UpdateAnimSets adds both the common set and the specific
    // weapon set. The first shot resolves StandFire from the latter.
    const auto weapon = apt::property(cls->cdo, "MainWeaponClass").as<ScriptArray>(PropKind::Str);
    if (auto* type = lk.find_class(str_get(weapon)); type && type->cdo) {
        for (auto* key : {"Mesh1p", "Mesh3p"}) {
            auto* component = apt::property(type->cdo, key).object();
            if (auto* skel = world.get_object(component, "SkeletalMesh")) assets.push_back(skel);
        }
        for (auto* key : {"AnimationSetCharacter1p", "AnimationSetFemale3p", "AnimationSetMale3p"})
            retain_set(apt::property(type->cdo, key).object());
        if (auto* pawn = lk.find_class("TdGame.TdTutorialPawn"); pawn && pawn->cdo) {
            const bool light = world.get_byte(type->cdo, "WeaponType") == 2;
            retain_set(apt::property(pawn->cdo, light ? "CommonArmedLight1p" : "CommonArmedHeavy1p").object());
            retain_set(apt::property(pawn->cdo, light ? "CommonArmedLight3p" : "CommonArmedHeavy3p").object());
        }
    }
    // AnimationSets is a fixed array of strings on AITemplate.
    const auto* sets = world.prop_of(cls->cdo, "AnimationSets");
    if (!sets || sets->pk != PropKind::Str || sets->elem_size != sizeof(ScriptArray))
        throw std::runtime_error("unexpected tutorial bot animation set layout");
    for (int i = 0; i < sets->array_dim; ++i) {
        ScriptArray path;
        std::memcpy(&path, cls->cdo->props + sets->offset + i * sets->elem_size, sizeof path);
        if (!path.data || path.num <= 1) continue;
        retain_set(lk.find(str_get(path), "AnimSet"));
    }
    // The front disarm replaces both of Faith's ordinary weapon sets
    // with the partner-specific first- and third-person clips.
    if (auto* action = lk.find_class("TdGame.SeqAct_TdAddAdditionalAnimSets")) {
        for (auto* op : lk.objects()) {
            if (!op || op->cls != action || !op->props) continue;
            const auto extra = apt::property(op, "AnimationSets");
            for (int j = 0; j < extra.array().num; ++j) retain_set(extra.element(j).object());
        }
    }
    animtree_retain_native_assets(lk, assets, "TdTutorial", true);
}

void update_me_training_opponent(World& world) {
    auto* game = world.get_object(world.world_info(), "Game");
    auto* ai = world.get_object(game, "AiTutorialController");
    if (!ai || !world.is_live(ai) || world.get_object(ai, "Team")) return;
    // At the end of a canned move ScriptActivated(false) restores
    // Team.Enemy. The tutorial actor has no Team and tracks Player
    // directly. Reacquire only when Kismet requests the next attack.
    if (world.get_bool(ai, "bAttackInitiated") && !world.get_bool(ai, "scriptingActivated") &&
        !world.get_object(ai, "Enemy")) {
        auto* player = world.get_object(ai, "Player");
        if (world.is_live(player))
            world.call_with_object(ai, names().make("SetEnemy"), player, "SetEnemy");
    }
    // TdAIController.Tick returns before PreSuperTick when Team is None.
    // IsFacingPlayer still uses EnemyDot to distinguish a hit from behind.
    me_track_player_without_team(world, ai);
}

namespace {

constexpr uint8_t kWalking = 1;
constexpr uint8_t kAnimationPlayback = 74;

bool set_training_move(World& w, Object* pawn, uint8_t state) {
    return w.event_parms(pawn, "SetMove", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("NewMove"));
        if (!p || p->pk != PropKind::Byte) throw VmError{"unexpected TdPawn.SetMove ABI"};
        args[p->offset] = state;
    }) && w.get_byte(pawn, "MovementState") == state;
}

bool place_animation_pawn(World& w, Object* action, Object* pawn) {
    // PC 012594A7 passes (bTest=false, bNoCheck=true, bAttachedMove=false).
    // The first SWAT take starts against the wall, before collision is disabled.
    if (w.get_bool(action, "bOverridePosition") &&
        !actor_animation_far_move(w, pawn, w.get_vec(action, "PawnLocation"))) return false;
    if (w.get_bool(action, "bOverrideRotation")) {
        const auto rotation = w.get_rot(action, "PawnRotation");
        w.set_rot(pawn, "Rotation", rotation);
        w.set_rot(pawn, "DesiredRotation", rotation);
        if (auto* legs = w.prop_of(pawn, "LegRotation")) std::memcpy(pawn->props + legs->offset, &rotation.yaw, sizeof rotation.yaw);  // 012595a5
    }
    return true;
}

bool configure_animation(World& w, Object* ai, Object* action, const char* event) {
    return w.event_parms(ai, event, [&](Function* fn, uint8_t* args) {
        for (auto* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
            const auto param = p->name == names().make("OverrideAll") ? names().make("bForcePlay") : p->name;
            auto* source = action->cls->find_prop(param);
            if (!source) throw VmError{"missing bot animation argument " + names().str(param)};
            const auto* data = action->props + source->offset;
            if (p->pk == PropKind::Bool && source->pk == PropKind::Bool)
                bool_set(p, args + p->offset, bool_get(source, data));
            else if (p->pk == PropKind::Int && source->pk == PropKind::Byte) {
                const int32_t state = *data;
                std::memcpy(args + p->offset, &state, sizeof state);
            } else if (p->pk == source->pk && p->size() == source->size())
                std::memcpy(args + p->offset, data, p->size());
            else
                throw VmError{"unexpected bot animation argument " + names().str(param)};
        }
    });
}

void start_me_training_anim(World& w, Object* action, Object* pawn) {
    w.set_bool(action, "bStartedAnimation", false);
    w.set_bool(action, "bStoppedAnimation", true);
    auto* ai = w.get_object(pawn, "Controller");
    if (!w.is_live(ai) || w.get_object(ai, "myPawn") != pawn) return;
    if (w.get_byte(pawn, "MovementState") == kAnimationPlayback &&
        !set_training_move(w, pawn, kWalking)) return;
    if (!place_animation_pawn(w, action, pawn)) return;
    // SetAnimationProperties configures TdMove_AnimationPlayback from
    // the authored action. SetMove then plays the actual custom slot and
    // the animation end event returns the pawn to walking.
    if (!configure_animation(w, ai, action, "SetAnimationProperties")) return;
    if (!set_training_move(w, pawn, kAnimationPlayback)) return;
    w.set_bool(action, "bStartedAnimation", true);
    w.set_bool(action, "bStoppedAnimation", false);
}

MeActionAnim update_me_training_anim(World& w, Object* action, bool stop) {
    auto* game = w.get_object(w.world_info(), "Game");
    auto* ai = w.get_object(game, "AiTutorialController");
    auto* pawn = w.get_object(ai, "myPawn");
    auto* slot = w.get_object(pawn, "CustomCannedNode3p");
    auto* tree = slot ? animtree_runtime_for_object(w, slot) : nullptr;
    auto* seq = tree ? tree->custom_sequence(slot) : nullptr;
    bool complete = false;
    if (w.is_live(pawn) && seq && w.get_bool(action, "bStartedAnimation") &&
        tree->played_animation(slot) == w.get_name(action, "AnimationName")) {
        if (w.get_byte(pawn, "MovementState") == kAnimationPlayback) {
            if (!stop && w.get_bool(seq, "bPlaying")) return MeActionAnim::Playing;
            set_training_move(w, pawn, kWalking);
        }
        complete = !stop && !w.get_bool(seq, "bPlaying") &&
                   tree->normalized_position(seq) >= 1.f - 1.e-4f;
    }
    w.set_bool(action, "bStartedAnimation", false);
    w.set_bool(action, "bStoppedAnimation", true);
    return complete ? MeActionAnim::Finished : MeActionAnim::Aborted;
}

void bot_animation_collision(World& w, Object* pawn, bool enabled) {
    // 012595B9 / 01259836. Keep bCollideActors so the pawn can still
    // receive touches while the authored action owns its movement.
    w.set_bool(pawn, "bCollideWorld", enabled);
    w.set_bool(pawn, "bBlockActors", enabled);
    w.set_bool(pawn, "bIgnoreEncroachers", true);
    actor_refresh_collision_components(pawn);
    w.event(pawn, "CollisionChanged");
    actor_set_physics(w, pawn, enabled ? 1 : 4);
}

bool in_playback(World& w, Object* ai) {
    bool playing = false;
    w.event_parms(ai, "IsInAnimationPlaybackState", {}, [&](Function* fn, const uint8_t* p) {
        if (auto* r = fn->return_prop) playing = bool_get(r, p + r->offset);
    });
    return playing;
}

bool start_patrol_animation(World& w, Object* action, Object* pawn) {
    auto* mesh = w.get_object(pawn, "Mesh");
    auto* sets = w.prop_of(mesh, "AnimSets");
    if (!sets || sets->pk != PropKind::Array || !prop_inner(sets) ||
        prop_element_stride(prop_inner(sets)) != sizeof(Object*)) return false;
    auto& list = *reinterpret_cast<ScriptArray*>(mesh->props + sets->offset);
    const auto extra = apt::property(action, "AdditionalAnimSets");
    for (int i = 0, n = extra.array().num; i < n; ++i) {
        auto* set = extra.element(i).object();
        if (!set || (list.num && static_cast<Object**>(list.data)[list.num - 1] == set)) continue;
        const int idx = list.num;
        array_resize(list, idx + 1, sizeof(Object*));
        static_cast<Object**>(list.data)[idx] = set;
        note_reference(mesh, set);
    }
    if (!place_animation_pawn(w, action, pawn)) return false;
    auto* ai = w.get_object(pawn, "myController");  // 012595ab: a guard without a mind still gets its place
    if (!w.is_live(ai) || w.get_object(ai, "myPawn") != pawn) return false;
    if (w.get_bool(action, "bDisableCollision")) bot_animation_collision(w, pawn, false);
    // OnStartCustomAnimation enters the controller state. Its script
    // decides whether to interrupt another action and when to leave move 74.
    if (configure_animation(w, ai, action, "OnStartCustomAnimation")) return true;
    if (w.get_bool(action, "bDisableCollision")) bot_animation_collision(w, pawn, true);
    return false;
}
}  // namespace

void start_me_action_anim(World& w, Object* action, const std::vector<Object*>& targets) {
    for (auto* pawn : targets) {
        if (!w.is_live(pawn) || !apt::is_a(pawn, "TdBotPawn")) continue;
        if (apt::is_a(pawn, "TdBotPawn_Tutorial")) {
            start_me_training_anim(w, action, pawn);
            return;
        }
        start_patrol_animation(w, action, pawn);
    }
    // 012596a1: started, even when no pawn could play it. The next update then finishes it.
    w.set_bool(action, "bStartedAnimation", true);
    w.set_bool(action, "bStoppedAnimation", false);
}

MeActionAnim update_me_action_anim(World& w, Object* action, bool stop) {
    if (auto* controller = w.get_object(w.get_object(w.world_info(), "Game"), "AiTutorialController");
        controller && apt::is_a(controller, "TdAI_Tutorial"))
        return update_me_training_anim(w, action, stop);
    const auto targets = apt::property(action, "Targets");
    const int count = targets.array().num;
    if (!w.get_bool(action, "bStartedAnimation")) {
        w.set_bool(action, "bStoppedAnimation", false);
        return MeActionAnim::Idle;
    }
    bool interrupted = stop;
    bool active = false;
    for (int i = 0; i < count; ++i) {
        auto* pawn = targets.element(i).object();
        auto* ai = w.is_live(pawn) ? w.get_object(pawn, "myController") : nullptr;
        if (!w.is_live(ai) || w.get_object(ai, "myPawn") != pawn) continue;
        if (stop) w.event(ai, "OnStopCustomAnimation");  // 01258b80, whatever the controller does
        else active |= in_playback(w, ai);
        interrupted |= w.get_bool(ai, "bAnimationPlaybackInterrupted");
    }
    if (active) return MeActionAnim::Playing;
    // Explicit Stop takes the alternate terminal branch at 012598F5.
    if (!stop && w.get_bool(action, "bDisableCollision")) {
        for (int i = 0; i < count; ++i) {
            auto* pawn = targets.element(i).object();
            if (w.is_live(pawn) && apt::is_a(pawn, "TdBotPawn")) bot_animation_collision(w, pawn, true);
        }
    }
    w.set_bool(action, "bStartedAnimation", false);
    w.set_bool(action, "bStoppedAnimation", false);
    return interrupted ? MeActionAnim::Aborted : MeActionAnim::Finished;
}

void me_tick_head_focus(World& w, Object* focus) { head_focus(w, focus); }

void register_me_gameplay_natives(Vm& vm) {
    sp01::register_bot_natives(vm);
    if (!vm.register_native("Engine.DroppedPickup.RemoveFromNavigation", remove_from_navigation) ||
        !vm.register_native("Engine.DroppedPickup.AddToNavigation", add_to_navigation) ||
        !vm.register_native("Engine.MaterialInterface.GetPhysicalMaterial", get_physical_material) ||
        !vm.register_native("Engine.Actor.GetBoundingCylinder", get_bounding_cylinder) ||
        !vm.register_native("Engine.Pawn.GetBoundingCylinder", get_bounding_cylinder) ||
        !vm.register_native("Engine.CrowdAgent.PlayDeath", play_crowd_death) ||
        !vm.register_native("Engine.TextureMovie.Play", movie_play) ||
        !vm.register_native("Engine.TextureMovie.Pause", movie_pause) ||
        !vm.register_native("Engine.TextureMovie.Stop", movie_stop) ||
        !vm.register_native("Engine.PrimitiveComponent.SetLightingChannels", set_lighting_channels) ||
        !vm.register_native("TdGame.TdSkeletalMeshComponent.IsChildBoneOf", is_child_bone_of) ||
        !vm.register_native("TdGame.TdHeadFocusHandler.Tick", tick_head_focus))
        throw std::runtime_error("missing shared ME gameplay native declaration");
}
}  // namespace amr
