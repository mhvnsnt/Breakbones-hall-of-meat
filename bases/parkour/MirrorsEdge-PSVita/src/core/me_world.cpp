#include "core/vfs.h"
#include "me_world.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <utility>

#include "actor_collision.h"
#include "activation_timing.h"
#include <cstdio>
#include "animtree.h"
#include "face_anim.h"
#include "audio_runtime.h"
#include "kismet.h"
#include "me_matinee.h"
#include "me_placement.h"
#include "ui/ui.h"
#include "me_runtime.h"
#include "me_training.h"
#include "movement.h"
#include "natives_engine.h"
#include "props.h"
#include "ue_math.h"

namespace amr {
std::array<float, 2> me_stick(float x, float y) {
    // The PC bindings cut 30% off each axis independently. On the short
    // Vita sticks use one circular centre region so a small diagonal and
    // the same travel along an axis produce the same response.
    constexpr float deadzone = .15f;
    const float radius = std::sqrt(x*x + y*y);
    if (radius <= deadzone) return {};
    const float scale = (std::min(radius, 1.f) - deadzone) / ((1.f - deadzone) * radius);
    return {x * scale, y * scale};
}

std::array<float, 2> me_walk_stick(float x, float y) {
    // The bindings of the PC cut each axis alone, so a pushed corner leaves them longer than 1. TdPlayerInput.PlayerInput
    // calls SetInputHint first, which asks for .96 on one axis (a dodge jump), and shortens the pair to 1 after it.
    // Beyond the unit circle the script gets the pair as it is and shortens it itself: the walk is the same.
    return x*x + y*y > 1.f ? std::array<float, 2>{x, y} : me_stick(x, y);
}

namespace {
void from_rotator(Vm& vm, Frame& f, Object*, uint8_t* result) {
    Rot3 angles{};
    vm.get_struct(f, &angles, sizeof angles);
    vm.finish(f);
    // PC 0x01147d10 constructs a rotation matrix, then an XYZW quaternion.
    static_assert(sizeof(Quat) == 16);
    const Quat value = quat_from_rot(angles);
    if (result) std::memcpy(result, &value, sizeof value);
}

void online_subsystem(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    if (!vm.world) vm.fail(&f, "missing game world for online subsystem query");
    auto* engine = vm.world->game_engine();
    auto* value = vm.world->get_object(engine, "OnlineSubsystem");
    if (result) std::memcpy(result, &value, sizeof value);
}

void physx_enhanced(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    // 0x00eedf10 returns the hardware PhysX flag. Our CPU collision provider
    // does not implement the optional accelerated PC effects backend.
    const uint32_t available = 0;
    if (result) std::memcpy(result, &available, sizeof available);
}

MeNativeState& state(Vm& vm, Frame& f) {
    if (!vm.me_state) vm.fail(&f, "no active PC session");
    return *vm.me_state;
}

// The PC wrappers at 0x01198690/0x01198700 store/load the same pointer
// (0x020553d0). Keep the script-selected service local to its owning VM.
void set_ts(Vm& vm, Frame& f, Object*, uint8_t*) {
    auto* system = vm.get_object(f);
    vm.finish(f);
    state(vm, f).ts_system = system;
}

void get_ts(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    auto* system = state(vm, f).ts_system;
    if (result) std::memcpy(result, &system, sizeof system);
}

void get_scene_client(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    auto* client = state(vm, f).scene_client;
    if (result) std::memcpy(result, &client, sizeof client);
}

// Kismet renders tutorial messages through MeHud, not the PC scene stack.
// Keep a single VM-owned scene handle for the script's find/close sequence.
bool message_active(const MeNativeState& s) {
    return s.hud && !s.hud->state().prompt.empty();
}

void find_scene(Vm& vm, Frame& f, Object* client, uint8_t* result) {
    const auto tag = vm.get_name(f);
    auto* owner = vm.get_object(f);
    vm.finish(f);
    const auto& s = state(vm, f);
    Object* scene = nullptr;
    if (client == s.scene_client && !owner && tag == names().make("TutorialMessage") && message_active(s))
        scene = s.tutorial_message;
    if (result) std::memcpy(result, &scene, sizeof scene);
}

void scene_active(Vm& vm, Frame& f, Object* scene, uint8_t* result) {
    const bool top = vm.get_bool(f);
    vm.finish(f);
    const auto& s = state(vm, f);
    const uint32_t active = scene == s.tutorial_message && message_active(s) &&
                            (!top || s.hud->state().menu == MeHudMenu::None);
    if (result) std::memcpy(result, &active, sizeof active);
}

void previous_scene(Vm& vm, Frame& f, Object* scene, uint8_t* result) {
    vm.get_bool(f);  // bRequireMatchingPlayerOwner
    vm.finish(f);
    // The training overlay is the only scene. Pause and objectives are
    // menu states in the same HUD, not underlying PC scene instances.
    if (scene != state(vm, f).tutorial_message) vm.fail(&f, "unknown PC scene stack");
    Object* previous = nullptr;
    if (result) std::memcpy(result, &previous, sizeof previous);
}

// MeHud has no PC scene instances for chapter supers. InstantOpenScene
// checks the output handle before it installs delegates or calls OpenScene.
void initialize_scene(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.get_object(f);  // SceneToOpen
    vm.get_object(f);  // Player
    Object* scene = nullptr;
    auto* out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&scene));
    vm.finish(f);
    if (out) put_object(out, nullptr);
    if (result) put_bool(result, false);
}

void close_scene(Vm& vm, Frame& f, Object* client, uint8_t* result) {
    auto* scene = vm.get_object(f);
    vm.finish(f);
    const auto& s = state(vm, f);
    const uint32_t closed = client == s.scene_client && scene == s.tutorial_message && message_active(s);
    if (closed) s.hud->clear_prompt();
    if (result) std::memcpy(result, &closed, sizeof closed);
}

// GOG 0x011e6740. The client has one place for this scene, outside the scene
// stack: when it is taken, the caller gets the scene that is there. MeHud draws
// the panel, so one object that script can write to is enough for the session.
void open_disk_access_scene(Vm& vm, Frame& f, Object* client, uint8_t* result) {
    auto* source = vm.get_object(f);
    Object* unused = nullptr;
    auto* opened = vm.get_ref(f, reinterpret_cast<uint8_t*>(&unused));
    vm.finish(f);
    auto& w = *vm.world;
    auto* scene = w.get_object(client, "DiskAccessScene");
    if (!scene) {
        auto& kept = state(vm, f).load_indicator;
        if (!kept) {
            auto* type = source ? source->cls : vm.linker().find_class("TdGame.TdUIScene_LoadIndicator");
            if (type) kept = vm.new_object(type, client, names().make("TdDiskAccessIndicator"));
            if (kept) w.set_object(kept, "SceneClient", client);
        }
        scene = kept;
        w.set_object(client, "DiskAccessScene", scene);
    }
    if (opened) put_object(opened, scene);
    if (result) put_bool(result, scene != nullptr);
}

// GOG 0x011e6810 answers true with or without a scene.
void close_disk_access_scene(Vm& vm, Frame& f, Object* client, uint8_t* result) {
    vm.finish(f);
    vm.world->set_object(client, "DiskAccessScene", nullptr);
    if (result) put_bool(result, true);
}

// GOG 0x00c58f90: without an index, the player of the scene, else the first one.
// We have one player, so an index can only be 0.
void player_owner(Vm& vm, Frame& f, Object*, uint8_t* result) {
    int32_t index = vm.get_int(f);
    if (!vm.last_parm_given()) index = -1;
    vm.finish(f);
    auto* player = vm.world->local_player();
    if (result) put_object(result, player && (index == -1 || index == 0) ? player->object() : nullptr);
}

// GOG 0x011c2b20 raises the priority of the PC loader thread. Script cannot
// see it, and a held world already gives the whole frame to the levels.
void enable_high_priority_loading(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_bool(f);
    vm.finish(f);
}

template<bool MeNativeState::Tilt::*option>
void tilt_option(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool requested = vm.get_bool(f);
    vm.finish(f);
    state(vm, f).tilt[self].*option = requested;
}

void tilt_active(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    // The current input path supplies SceCtrl axes, not SceMotion samples.
    const uint32_t active = 0;
    if (result) std::memcpy(result, &active, sizeof active);
}

// 011b7800 hands the wish to the pad, and one without a motion sensor leaves it. The profile asks for tilt from
// the start, so this comes on every read of it; IsControllerTiltActive then tells the script no.
void activate_tilt(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_bool(f);
    vm.finish(f);
}

void check_view_target(Vm& vm, Frame& f, Object* self, uint8_t*) {
    uint8_t scratch[512]{};
    Property* ref = nullptr;
    auto* value = vm.get_ref(f, scratch, &ref);
    vm.finish(f);
    auto* type = ref && ref->pk == PropKind::Struct ? prop_struct_type(ref) : nullptr;
    auto* target = type ? type->find_prop(names().make("Target")) : nullptr;
    if (!value || !target || target->pk != PropKind::Object || !vm.world)
        vm.fail(&f, "expected Camera.TViewTarget by reference");
    auto& world = *vm.world;
    auto* controller = world.get_object(self, "PCOwner");
    Object* actor = nullptr;
    std::memcpy(&actor, value + target->offset, sizeof actor);
    // Same offline fallback as PlayerController.GetViewTarget. During the
    // first camera update the owner has not yet possessed a pawn.
    if (!world.is_live(actor)) {
        auto* pawn = world.get_object(controller, "Pawn");
        actor = world.is_live(pawn) ? pawn : controller;
        if (!world.is_live(actor)) vm.fail(&f, "no live camera owner or target");
        std::memcpy(value + target->offset, &actor, sizeof actor);
    }
    auto* current = world.prop_of(self, "ViewTarget");
    if (current && self->props && value == self->props + current->offset)
        world.set_object(controller, "ViewTarget", actor);
}

void set_audio_group_volume(Vm& vm, Frame& f, Object*, uint8_t*) {
    const auto group = vm.get_name(f);
    const float gain = vm.get_float(f);
    vm.finish(f);
    // PC 0x00fa2e30 forwards the group and gain to the current audio device.
    // Updating mixer settings does not make an unconfigured backend ready.
    if (auto* audio = audio_instance(vm)) audio->set_group_volume(names().str(group), gain);
}

// 00fa96e0. The PC leaves the players after the first of a split screen out; there is one here.
void set_show_subtitles(Vm& vm, Frame& f, Object* controller, uint8_t*) {
    const bool wanted = vm.get_bool(f);
    vm.finish(f);
    auto* engine = vm.world ? vm.world->game_engine() : nullptr;
    if (!engine || !vm.world->get_object(controller, "Player")) return;
    vm.world->set_bool(engine, "bSubtitlesEnabled", wanted && !vm.world->get_bool(engine, "bSubtitlesForcedOff"));
}

// 00fa44f0
void showing_subtitles(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    auto* engine = vm.world ? vm.world->game_engine() : nullptr;
    const uint32_t on = engine && vm.world->get_bool(engine, "bSubtitlesEnabled");
    if (result) std::memcpy(result, &on, sizeof on);
}

// 011c2a80, factors at 01ac97a0 and 01c8e8ec
void set_gamma(Vm& vm, Frame& f, Object*, uint8_t*) {
    const float value = vm.get_float(f);
    vm.finish(f);
    state(vm, f).display_gamma = value * 1.5f + 1.25f;
}

// 011c2ac0, factors at 01b96b04 and 01c97630
void set_contrast(Vm& vm, Frame& f, Object*, uint8_t*) {
    const float value = vm.get_float(f);
    vm.finish(f);
    state(vm, f).display_contrast = value * 0.6f + 0.7f;
}

void stop_sounds(Vm& vm, Frame& f, Object* controller, uint8_t*) {
    const float fade = vm.get_float(f);
    const auto group = vm.get_name(f);
    vm.finish(f);
    if (auto* audio = audio_instance(vm)) audio->stop_controller_sounds(controller, group, fade);
}

void set_near_clip(Vm& vm, Frame& f, Object*, uint8_t*) {
    const float value = vm.get_float(f);
    vm.finish(f);
    state(vm, f).near_clip = value;
}

void modified_post(Vm& vm, Frame& f, Object* info, uint8_t* result) {
    vm.finish(f);
    if (!result) return;
    auto* base = vm.world->prop_of(info, "DefaultPostProcessSettings");
    auto* pc = vm.world->prop_of(info, "DefaultPostProcessSettingsModifierPC");
    auto* settings = prop_struct_type(base);
    auto* modifier = prop_struct_type(pc);
    if (!settings || !modifier) vm.fail(&f, "missing PC post-process settings");
    const auto* src = info->props + base->offset;
    const auto* changes = info->props + pc->offset;
    struct_copy(settings, result, src);
    // GOG 0x00c0f820: offsets are additive; the 16 RGB slopes have
    // identity 1 rather than 0. Never accumulate changes on WorldInfo.
    auto add = [](uint8_t* dst, const uint8_t* delta, int count, float identity) {
        for (int i = 0; i < count; ++i) {
            float a, b;
            std::memcpy(&a, dst + i*4, 4);
            std::memcpy(&b, delta + i*4, 4);
            a = a + b - identity;
            std::memcpy(dst + i*4, &a, 4);
        }
    };
    for (auto* p : modifier->all_props) {
        auto* target = settings->find_prop(p->name);
        if (!target || target->pk != p->pk || target->size() != p->size())
            vm.fail(&f, "invalid PC post-process modifier: " + names().str(p->name));
        auto* dst = result + target->offset;
        const auto* delta = changes + p->offset;
        if (p->name == names().make("Curves")) {
            auto* curve = prop_struct_type(p);
            if (!curve || curve != prop_struct_type(target)) vm.fail(&f, "incompatible curve types");
            for (const char* name : {"Ms", "Bs"}) {
                auto* part = curve->find_prop(names().make(name));
                if (!part || part->size() < 16 * 12) vm.fail(&f, "invalid PC color curves");
                add(dst + part->offset, delta + part->offset, 16*3, name[0] == 'M' ? 1.f : 0.f);
            }
        } else if (p->pk == PropKind::Float || (p->pk == PropKind::Struct && p->size() == 12)) {
            add(dst, delta, p->size()/4, 0.f);
        } else {
            vm.fail(&f, "unknown PC post-process modifier type");
        }
    }
}

void set_sound_mode(Vm& vm, Frame& f, Object*, uint8_t*) {
    const uint8_t mode = vm.get_byte(f);
    const float fade = vm.get_float(f);
    vm.finish(f);
    // 0x011c2980 does not create a device when sound is disabled.
    auto* audio = audio_instance(vm);
    if (!audio || !audio->ready()) return;
    auto& w = *vm.world;
    Object* device = audio->device_object();
    if (!device && !w.event_parms(w.game_engine(), "GetAudioDevice", {},
            [&](Function* fn, const uint8_t* args) {
                std::memcpy(&device, args + fn->return_prop->offset, sizeof device);
            }, true)) vm.fail(&f, "cannot resolve active audio device");
    if (!device) vm.fail(&f, "missing active audio device");
    if (w.get_byte(device, "CurrentMode") == mode) return;
    // The PC device stores absolute double-precision fade endpoints.
    const double start = w.time(), end = start + fade;
    auto* a = w.prop_of(device, "SoundModeStartTime");
    auto* b = w.prop_of(device, "SoundModeEndTime");
    if (!a || !b || a->size() != sizeof start || b->size() != sizeof end)
        vm.fail(&f, "unexpected PC sound mode clock");
    std::memcpy(device->props + a->offset, &start, sizeof start);
    std::memcpy(device->props + b->offset, &end, sizeof end);
    w.set_byte(device, "CurrentMode", mode);
}

int32_t object_int(Object* o, const char* name, int32_t fallback = 0) {
    if (!o || !o->cls || !o->props) return fallback;
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Int) return fallback;
    int32_t value = fallback;
    std::memcpy(&value, o->props + p->offset, sizeof value);
    return value;
}

float object_float(Object* o, const char* name, float fallback = 0.f) {
    if (!o || !o->cls || !o->props) return fallback;
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Float) return fallback;
    float value = fallback;
    std::memcpy(&value, o->props + p->offset, sizeof value);
    return value;
}

}  // namespace

void register_me_pc_startup_natives(Vm& vm) {
    register_me_runner_vision(vm);
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"Core.Object.QuatFromRotator", from_rotator},
        {"Engine.Camera.CheckViewTarget", check_view_target},
        {"Engine.UIRoot.GetSceneClient", get_scene_client},
        {"Engine.GameUISceneClient.FindSceneByTag", find_scene},
        {"Engine.UIScene.IsSceneActive", scene_active},
        {"Engine.UIScene.GetPreviousScene", previous_scene},
        {"Engine.UISceneClient.InitializeScene", initialize_scene},
        {"Engine.UISceneClient.CloseScene", close_scene},
        {"Engine.UIScreenObject.GetPlayerOwner", player_owner},
        {"TdGame.TdGameUISceneClient.OpenDiskAccessScene", open_disk_access_scene},
        {"TdGame.TdGameUISceneClient.CloseDiskAccessScene", close_disk_access_scene},
        {"TdGame.TdPlayerController.EnableHighPrioLoading", enable_high_priority_loading},
        {"Engine.GameInfo.IsPhysXEnhanced", physx_enhanced},
        {"Engine.WorldInfo.GetModifiedPostProcessSettings", modified_post},
        {"TdGame.TdPlayerController.SetNearClippingPlane", set_near_clip},
        {"Engine.PlayerController.SetAudioGroupVolume", set_audio_group_volume},
        {"Engine.PlayerController.SetShowSubtitles", set_show_subtitles},
        {"Engine.PlayerController.IsShowingSubtitles", showing_subtitles},
        {"TdGame.TdPlayerController.SetGamma", set_gamma},
        {"TdGame.TdPlayerController.SetContrast", set_contrast},
        {"TdGame.TdPlayerController.SetSoundModeNative", set_sound_mode},
        {"TdGame.TdPlayerController.StopSounds", stop_sounds},
        {"Engine.GameEngine.GetOnlineSubsystem", online_subsystem},
        {"Tp.TpSystemBase.Get", online_subsystem},
        {"Ts.TsSystem.GetTsSystem", get_ts},
        {"Ts.TsSystem.SetTsSystem", set_ts},
    };
    for (const auto& entry : entries)
        if (!vm.register_native(entry.path, entry.fn))
            throw std::runtime_error(std::string("missing PC declaration: ") + entry.path);
    // Both classes register the same five PC wrappers (0x00ade710..950).
    using Tilt = MeNativeState::Tilt;
    for (const std::string owner : {"Engine.PlayerController.", "TdGame.TdPlayerController."}) {
        if (!vm.register_native(owner + "SetOnlyUseControllerTiltInput", tilt_option<&Tilt::only>) ||
            !vm.register_native(owner + "SetUseTiltForwardAndBack", tilt_option<&Tilt::forward_back>) ||
            !vm.register_native(owner + "SetControllerTiltDesiredIfAvailable", tilt_option<&Tilt::desired>) ||
            !vm.register_native(owner + "SetControllerTiltActive", activate_tilt) ||
            !vm.register_native(owner + "IsControllerTiltActive", tilt_active))
            throw std::runtime_error("incomplete PC tilt input bindings for " + owner);
    }
}

void instance_me_meshes(World& world) {
    instance_me_meshes(world, world.linker().objects());
}

void instance_me_meshes(World& world, const std::vector<Object*>& objects) {
    auto& lk = world.linker();
    auto* mesh_class = lk.find_class("Engine.StaticMeshComponent");
    if (!mesh_class || lk.profile() != GameProfile::MirrorsEdge)
        throw std::logic_error("expected PC mesh metadata");
    auto* ambient = lk.find_class("Engine.AmbientSound");
    auto* sound_class = lk.find_class("Engine.AudioComponent");
    // Check the cheap archetype flags before consulting Level metadata.
    for (auto* actor : objects) {
        if (!actor || !actor->archetype || !(actor->archetype->flags & RF_ArchetypeObject) ||
            !me_placed_actor(actor)) continue;
        // The PC gives a loaded object its own copy of every component of its template (0x011106a0). Without one, all the
        // machines of a prefab are one sound. Only placed sounds need it here: no other shared component is heard or seen.
        if (ambient && own_sounds && actor->is_a(ambient)) {
            auto* sound = world.get_object(actor, "AudioComponent");
            if (sound && sound->outer != actor) {
                world.instance_template_children(actor, actor->archetype, sound_class);
                sound = world.get_object(actor, "AudioComponent");
                if (!sound || sound->outer != actor) throw std::runtime_error("cannot instance inherited sound: " + actor->path());
                sound->package = actor->package;
            }
            continue;
        }
        auto* source = me_primary_mesh(actor);
        if (!source || source->outer == actor) continue;
        if (source->outer != actor->archetype || !source->is_a(mesh_class) ||
            !(source->flags & RF_ArchetypeObject))
            throw std::runtime_error("invalid inherited mesh owner: " + actor->path());
        world.instance_template_children(actor, actor->archetype, mesh_class);
        auto* instance = me_inherited_mesh(actor);
        if (!instance || instance->archetype != source)
            throw std::runtime_error("cannot instance inherited mesh: " + actor->path());
        instance->package = actor->package;
    }
}

// Every start of a Mirror's Edge level goes through here, the tutorial as the chapters.
MeWorld::MeWorld(MeRuntime& runtime)
    : world(runtime.linker, *runtime.vm), runtime_(runtime), previous_extent_(retail_extent_enabled()) {
    set_retail_extent(true);
    world.set_game_config(runtime.config);
}

MeWorld::~MeWorld() {
    if (hud_) {
        world.kismet()->set_action_observer({});
        if (auto* audio = audio_instance(*runtime_.vm)) {
            audio->set_voice_observer({});
            audio->set_caption_observer({});
        }
    }
    menus_.reset();
    player_.reset();
    if (runtime_.vm->me_state == &state_) runtime_.vm->me_state = nullptr;
    if (collision_world() == &collision) {
        set_collision_world(nullptr);
        actor_collision_reset();
    }
    set_retail_extent(previous_extent_);
}

bool MeWorld::prepare(const std::string& directory, std::string& error) {
    auto& lk = runtime_.linker;
    if (lk.profile() != GameProfile::MirrorsEdge || collision_world() || !levels_.empty()) {
        error = "expected a fresh PC world and no active collision provider";
        return false;
    }
    const auto prepare_begin = activation_clock();
    instance_me_meshes(world);
    const auto collision_begin = activation_clock();
    uint64_t hashed = 0, sampled = 0;
    LevelCollisionSourceHashes hashes;
    for (const auto& package : lk.packages()) {
        const auto& src = package->source_path();
        const auto slash = src.find_last_of("/\\");
        if (slash == std::string::npos) continue;
        auto stamp = amr::vfs::input(src.substr(0, slash) + "/me-boot.id");
        std::string pack_id;
        if (std::getline(stamp, pack_id)) {
            while (!pack_id.empty() && (pack_id.back() == '\r' || pack_id.back() == '\n'))
                pack_id.pop_back();
            hashes.open_me_sources(directory, pack_id);
        }
        break;
    }
    for (const auto& package : lk.packages()) {
        const auto& name = package->name();
        if (name.compare(0, 9, "Tutorial_")) continue;
        if (package->released()) {
            error = "level actor arrays must be read before releasing " + name;
            return false;
        }
        LevelCollisionIdentity id;
        if (!level_collision_identity(lk, name, "", &id, &error, &hashes, 3)) return false;
        hashed += id.cost.package_bytes;
        sampled += id.cost.sample_bytes;
        auto load = [&](LevelCollisionWorld& target, const char* suffix) {
            auto image = std::make_unique<CollisionGeometry>();
            const std::string file = directory + "/" + name + suffix;
            if (!image->load_level_cooked(file, lk, id.key, id.sources, &error, 3) ||
                (&target == &collision && !image->require_solids(name, &error)) ||
                !target.adopt(name, std::move(image))) {
                error = file + ": cannot adopt ALC3: " + error;
                return false;
            }
            return true;
        };
        if (!load(collision, ".alc")) return false;
        // Only the persistent SP00 level has authored movement brushes.
        if (name == "Tutorial_p") {
            me_volume_key(id.key);
            if (!load(volumes, ".volumes.alc")) return false;
        }
        levels_.push_back(name);
    }
    hashes.save_receipt();
    const auto collision_end = activation_clock();
    std::printf("SP00 meshes_us=%llu collision_us=%llu hash_bytes=%llu sample_bytes=%llu\n",
                (unsigned long long)(collision_begin - prepare_begin),
                (unsigned long long)(collision_end - collision_begin),
                (unsigned long long)hashed, (unsigned long long)sampled);
    if (levels_.size() != 7 || levels_.front() != "Tutorial_p") {
        error = "incomplete SP00 level closure";
        return false;
    }
    if (!world.adopt_levels(levels_, &error)) return false;
    // TouchingActors reads the live trigger bounds after package release.
    // The separate ALC3 query hulls are not part of the actor touch pass.
    world.capture_volume_model_bounds(world.actors());
#ifdef __vita__
    world.configure_touch_broadphase(TouchBroadphaseMode::On);
#else
    // Compare ordered touch and volume queries with full scans on the host.
    world.configure_touch_broadphase(TouchBroadphaseMode::Check);
#endif
    // Root extraction reads the export once. Do it before preload reserves
    // the one-shot native bodies for the pose graph after package release.
    input_ = MeParkourInput(lk);
    // Enumerate the placed actor's Matinee bindings while the referenced
    // sequence exports are still available. No game-time package reads.
    register_kismet_natives(*runtime_.vm, world);
    matinee_cast_ = std::make_unique<MeMatineeCast>();
    if (!matinee_cast_->prepare(world, error)) return false;
    state_.matinee_cast = matinee_cast_.get();
    animtree_preload(lk);
    retain_me_training_assets(world);
    for (size_t i = 0; i < lk.packages().size(); ++i) animtree_faces(lk).keep(lk, lk.package_exports(i));
    const auto failures = take_native_export_errors();
    if (!failures.empty()) {
        error = failures.front();
        return false;
    }
    release_me_packages(lk, SceneUse::Often);

    actor_collision_reset();
    actor_collision_bind(lk);
    set_collision_world(&collision);
    world.register_natives();
    register_engine_actor_natives(*runtime_.vm, world);
    register_anim_natives(*runtime_.vm, world);
    register_audio_natives(*runtime_.vm, world);
    // The plan of the cook, in its order. Without one a sound is read when it starts.
    if (auto* audio = audio_instance(*runtime_.vm); audio && audio->ready() && !audio->preload_zone(0))
        world.note_once("the sound bank has no plan");
    register_me_pc_startup_natives(*runtime_.vm);
    register_me_gameplay_natives(*runtime_.vm);
    register_me_player_natives(*runtime_.vm);
    register_me_parkour_natives(world, *runtime_.vm);
    state_.input = &input_;
    runtime_.vm->me_state = &state_;
    return true;
}

bool me_cutscene_menu(World& world, MeHudKey key, MeHudMenu menu) {
    // GBA_InGameMenu executes SkipCutscene before OpenInGameMenu.
    // The cinematic button lock suppresses the objectives screen.
    if (key != MeHudKey::Select || menu != MeHudMenu::None || !world.local_player()) return false;
    auto* pc = world.local_player()->controller();
    if (!world.get_bool(pc, "bCinematicMode")) return false;
    if (!world.event(pc, "SkipCutscene")) throw std::runtime_error("cutscene skip failed");
    return world.get_byte(pc, "bIgnoreButtonInput") != 0;
}

void me_tick_load_indicator(World& world) {
    const auto* state = world.vm().me_state;
    me_tick_load_indicator(world, state && state->scene_client ? world.get_object(state->scene_client, "DiskAccessScene") : nullptr);
}
void me_tick_load_indicator(World& world, Object* scene) {
    if (!scene || !world.get_bool(scene, "bIsLoadingLevel")) return;
    auto* pc = world.get_object(scene, "PlayerController");
    if (!pc || me_loading_level(world)) return;
    if (!world.event_parms(world.get_object(pc, "myHUD"), "NotifyDiskAccess", [](Function* fn, uint8_t* args) {
        auto* access = fn->find_prop(names().make("IsAccessing"));
        auto* type = fn->find_prop(names().make("AccessType"));
        if (!access || access->pk != PropKind::Bool || !type || type->pk != PropKind::Byte)
            throw std::runtime_error("invalid disk access ABI");
        bool_set(access, args + access->offset, false);
        args[type->offset] = 10;
    })) throw std::runtime_error("could not release the player after a level load");
}

uint32_t me_hud_milliseconds(double seconds) {
    // The tutorial uses 100,000,000 seconds for "until the next action".
    if (!(seconds > 0) || seconds > UINT32_MAX / 1000.) return 0;
    return uint32_t(std::max(1., std::round(seconds * 1000.)));
}

void me_tutorial_message_action(World& world, MeHud& hud, Object* op, int input) {
    auto* p = world.prop_of(op, "TutorialMessage");
    if (!p || p->pk != PropKind::Str) return;
    const auto key = str_get(*reinterpret_cast<const ScriptArray*>(op->props + p->offset));
    // BeginShowTutorialMessage either reuses the scene (replace) or closes
    // it and opens the new one in OnPrevScene_Deactivated. Both paths give
    // ownership of the one HUD panel and its expiry timer to this action.
    if (input != 0 || key.empty()) hud.clear_prompt();
    else hud.prompt(key, me_hud_milliseconds(world.get_float(op, "Duration")));
}

MeHud& MeWorld::enable_hud(MeHudLanguage language) {
    auto* audio = audio_instance(*runtime_.vm);
    auto* messages = runtime_.linker.find_class("TdGame.SeqAct_TdTutorialMessage");
    if (!audio || !messages || !world.kismet() || hud_ || (player_ && !menus_))
        throw std::logic_error("HUD requires a prepared tutorial before login");
    hud_ = std::make_unique<MeHud>(runtime_.config, language);
    auto* client = runtime_.linker.find_class("TdGame.TdGameUISceneClient");
    auto* message = runtime_.linker.find_class("TdGame.TdUIScene_TutorialHUDMessage");
    if (!client || !message) throw std::runtime_error("missing tutorial HUD classes");
    if (!menus_) {
        state_.scene_client = runtime_.vm->new_object(client, world.game_engine(), names().make("SceneClient"));
        state_.tutorial_message = runtime_.vm->new_object(message, state_.scene_client, names().make("TutorialMessage"));
        world.set_object(state_.tutorial_message, "SceneClient", state_.scene_client);
    }
    state_.hud = hud_.get();
    hud_->enter_game();
    hud_->set_resume_only(true);
    world.kismet()->set_action_observer([this, messages](Object* op, int input) {
        if (op && op->cls == messages && op->props && !menus_) me_tutorial_message_action(world, *hud_, op, input);
    });
    hud_->observe_captions(*audio);
    return *hud_;
}

MeHudAction MeWorld::press_hud(MeHudKey key) {
    if (!hud_ || !player_) throw std::logic_error("no active ME HUD");
    if (me_cutscene_menu(world, key, hud_->state().menu)) return MeHudAction::None;
    auto* game = world.get_object(world.world_info(), "Game");
    if (key == MeHudKey::Start && hud_->state().menu == MeHudMenu::None) {
        const auto track = world.get_byte(game, "ActiveMovementChallenge");
        // ReStartCurrentMovementChallengeLight resolves the challenge start
        // even before the first checkpoint volume has been reached. During
        // ButtonWalkThrough and transitions there is no course to restart.
        hud_->set_checkpoint_available(track && track != 36);
    }
    const auto action = hud_->press(key);
    if (action == MeHudAction::Objectives) {
        auto* pawn = world.get_object(player_->controller(), "Pawn");
        const bool buttons = world.get_byte(game, "ActiveMovementChallenge") == 36;
        // ETutorialEvents.ETE_ObjectivesShown is an int in the v536 pawn ABI.
        // Let the listener test its own checkpoint, including volume membership.
        if (pawn && !world.event_parms(pawn, "OnTutorialEvent", [](Function* fn, uint8_t* args) {
            auto* p = fn->find_prop(names().make("TutorialEvent"));
            if (!p || p->pk != PropKind::Int) throw std::runtime_error("invalid tutorial event ABI");
            constexpr int32_t shown = 20;
            std::memcpy(args + p->offset, &shown, sizeof shown);
        })) throw std::runtime_error("could not notify the tutorial of the objectives screen");
        // A landing can enter Walking inside Landing.StartMove. Both
        // TdTutorialPawn.SetMove calls then notify ButtonWalkThrough and
        // increment IgnoreMoveInput, but EndState releases only one count.
        // Only finish the unlock after the listener accepted Objectives.
        if (buttons && pawn && world.get_byte(game, "ActiveMovementChallenge") != 36 &&
            world.get_byte(pawn, "MovementState") == 1 &&
            world.get_byte(player_->controller(), "bIgnoreMoveInput") &&
            !world.event(pawn, "StopIgnoreMoveInput"))
            throw std::runtime_error("could not release tutorial movement input");
    } else if (action == MeHudAction::LastCheckpoint) {
        hud_->press(MeHudKey::Circle);
        hud_->clear_prompt();
        hud_->stop_subtitles();
        if (auto* audio = audio_instance(*runtime_.vm)) audio->invalidate_captions();
        if (!world.event(game, "ReStartCurrentMovementChallengeLight"))
            throw std::runtime_error("tutorial checkpoint restart failed");
    }
    return action;
}

void MeWorld::enable_menus(MeProfile* profile, const std::string& save_dir, const std::string& options) {
    if (player_ || menus_) throw std::logic_error("menus require a prepared world before login");
    player_ = std::make_unique<LocalPlayer>(world, *runtime_.vm);
    menus_ = std::make_unique<MeMenus>(world, *runtime_.vm, *player_);
    std::string error;
    if (!menus_->start(profile, save_dir, error)) throw std::runtime_error("menus: " + error);
    state_.scene_client = menus_->runtime().client;
    state_.tutorial_message = nullptr;  // that of our HUD, when it was there first
    menu_options_ = options;
}

GameStartup MeWorld::start() {
    if (collision_world() != &collision || (player_ && !menus_) || world.kismet()->initialized())
        throw std::logic_error("expected a prepared world before Kismet startup");
    if (!player_) player_ = std::make_unique<LocalPlayer>(world, *runtime_.vm);
    auto game = start_game(world, *runtime_.vm, "?Name=Player" + menu_options_, player_.get());
    if (menus_) menus_->login();
    if (game.error.empty()) state_.runner_vision.start(world, game.player_controller);
    return game;
}

bool MeWorld::tick_pad(const PadSample& sample) {
    if (!player_ || world.local_player() != player_.get() || !player_->player_input())
        throw std::logic_error("no active PC input");
    if (sample.context_down || sample.left_click)
        throw std::invalid_argument("expected ME pad buttons, not legacy pointer input");
    update_me_training_opponent(world);
    return input_.tick(*this, sample);
}

bool MeWorld::player_view(PlayerCameraPOV& view, std::string& error) {
    const bool strict = runtime_.vm->strict();
    if (strict && !world.event_errors().empty()) error = world.event_errors().begin()->first;
    else if (strict && !runtime_.vm->missing_natives().empty()) error = "missing " + *runtime_.vm->missing_natives().begin();
    else if (auto failures = take_native_export_errors(); !failures.empty()) error = failures.front();
    else if (!player_ || world.local_player() != player_.get()) error = "missing active player";
    else {
        auto* pc = player_->controller();
        auto* pawn = world.get_object(pc, "Pawn");
        if (!world.is_live(pc) || (pawn && (!world.is_live(pawn) ||
            world.get_object(pc, "myPawn") != pawn || world.get_object(pawn, "Controller") != pc)) ||
            world.get_object(player_->player_camera(), "PCOwner") != pc)
            error = "lost tutorial possession or camera owner";
        else if (!player_->camera_pov(&view) || !std::isfinite(state_.near_clip) || state_.near_clip <= 0)
            error = "invalid player camera cache or near clip";
        else return true;
    }
    return false;
}

// TdSPHUD.DrawLivingHUD: when the centre of the screen has its mark. SetDrawCrosshairFlag brings the option.
static bool shows_reticle(World& world, Object* controller, Object* pawn) {
    auto* hud = world.get_object(controller, "myHUD");
    if (!hud || object_int(pawn, "Health", 0) <= 0) return false;
    const int option = world.get_byte(hud, "DrawReticuleFlag");
    if (option == 0 || world.get_bool(controller, "bCinematicMode") || world.get_byte(controller, "bIgnoreButtonInput") > 0 ||
        world.get_bool(hud, "bIsInZoomState") || world.get_bool(hud, "bDisableDrawCrossHair")) return false;
    auto* weapon = world.get_object(pawn, "Weapon");
    if (weapon && apt::is_a(weapon, "TdWeapon_Sniper_BarretM95")) return false;
    return option == 2 || (option == 1 && weapon);
}

MeHudLiveTelemetry MeWorld::hud_telemetry() {
    MeHudLiveTelemetry out;
    out.display_gamma = (runtime_.vm && runtime_.vm->me_state ? *runtime_.vm->me_state : state_).display_gamma;
    LocalPlayer* lp = world.local_player();
    if (!lp) return out;
    out.fade = me_screen_fade(world);
    out.camera_fade = me_camera_fade(world);
    if (hit_pictures || near_focus) out.hit = me_hit_picture(world);
    // The rifle controls its own sight, independently of the optional effects of the HUD.
    if (screen_effects || world.get_object(world.get_object(lp->controller(), "Pawn"), "Weapon"))
        out.over = me_over_picture(world, lp->controller());
    if (lens_flares) me_flares(world, out.flares);
    PlayerCameraPOV eye;
    if (speed_blur && lp->camera_pov(&eye)) {
        auto* info = world.world_info();
        const float at[3] = {eye.location.x, eye.location.y, eye.location.z};
        float look[3];
        rot_to_vector(eye.rotation.pitch, eye.rotation.yaw, look);
        const auto settings = screen_effects ? me_speed_blur_settings(world, world.get_object(world.get_object(lp->controller(), "myHUD"), "EffectManager"))
                                             : MeSpeedBlurSettings{};
        speed_blur_.step(settings, at, look, world.get_float(info, "DeltaSeconds") * world.get_float(info, "TdTimeDilation"));
        out.speed_blur = speed_blur_.amount(settings);
    }
    Object* controller = lp->controller();
    Object* pawn = world.get_object(controller, "Pawn");
    if (!world.is_live(pawn)) return out;

    const int32_t health = object_int(pawn, "Health", 0);
    int32_t health_max = object_int(pawn, "MaxHealth", 0);
    if (health_max <= 0) health_max = object_int(pawn, "HealthMax", 0);
    if (health_max > 0) out.health_ratio = std::clamp(float(health) / float(health_max), 0.f, 1.f);

    const MeNativeState* ns = (runtime_.vm && runtime_.vm->me_state) ? runtime_.vm->me_state : &state_;
    if (ns->hit_flash_time >= 0.0) {
        const double age = std::max(0.0, world.time() - ns->hit_flash_time);
        out.hit_flash = std::clamp(float(1.0 - age / 0.45), 0.f, 1.f);
    }

    // TdGame default settings use a 0..100 reaction-energy pool
    // (ReactionTimeSpawnLevel=99.9, drain/build rates per second).
    out.reaction_ratio = std::clamp(object_float(controller, "ReactionTimeEnergy", 0.f) / 100.f, 0.f, 1.f);
    const float time_dilation = world.world_info() ? object_float(world.world_info(), "TimeDilation", 1.f) : 1.f;
    out.reaction_active = world.get_bool(controller, "bReactionTime") || time_dilation < 0.98f;

    const float target_range = object_float(controller, "CloseCombatMaxRange", 300.f);
    out.enemy_targeted = me_melee_target(world, controller, target_range) != nullptr;

    out.popup = me_pop_up(world, controller);
    if (me_real_menus) out.reticle = shows_reticle(world, controller, pawn);
    out.reticle_mark = me_reticle_mark(world, controller);
    Object* weapon = world.get_object(pawn, "Weapon");
    if (!weapon) weapon = world.get_object(pawn, "MyWeapon");
    if (weapon) {
        const int32_t clip = object_int(weapon, "ClipCount", 0);
        const int32_t reserve = object_int(weapon, "AmmoCount", 0);
        out.weapon_ammo = clip > 0 ? clip : reserve;
    }
    return out;
}

}  // namespace amr
