// Audio natives and the Kismet audio actions.
//
// The game's UAudioComponent / USeqAct_PlaySound bodies are engine C++ in the
// original build; the cooked UnrealScript declares them native (or empty), so
// the runtime supplies them here. The SeqAct_PlaySound entry is special: the
// Kismet action is latent in Engine (SeqAct_PlaySound -> SeqAct_Latent), and
// the shared Kismet runtime completes a latent action whose Update it does not
// know at once. To keep the "Finished" output at the natural end of the sound,
// install_kismet_shim() gives the class an Activated override and swaps the
// level's instances to a class copy whose chain skips SeqAct_Latent, with
// bAutoActivateOutputLinks off. Kismet then calls this file's Activated and
// waits for the game-side audio clock, which fires the Finished output.
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "audio_runtime.h"
#include "kismet.h"
#include "linker.h"
#include "objects.h"
#include "props.h"
#include "world.h"

namespace amr {
namespace {

Property* class_prop(Object* o, const char* name) {
    if (!o || !o->cls) return nullptr;
    return o->cls->find_prop(names().make(name));
}

bool get_bool(Object* o, const char* name, bool def = false) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Bool || !o->props) return def;
    return bool_get(p, o->props + p->offset);
}
void set_bool(Object* o, const char* name, bool value) {
    Property* p = class_prop(o, name);
    if (p && p->pk == PropKind::Bool && o->props) bool_set(p, o->props + p->offset, value);
}
int32_t get_int(Object* o, const char* name, int32_t def = 0) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Int || !o->props) return def;
    int32_t v = def;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

}  // namespace

// ---------------------------------------------------------------------------
// Natives
// ---------------------------------------------------------------------------
namespace {

void n_PlaySound(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* cue = vm.get_object(f);
    const bool not_replicated = vm.get_bool(f);
    (void)not_replicated;
    const bool no_rep_to_owner = vm.get_bool(f);
    (void)no_rep_to_owner;
    const bool stop_with_owner = vm.get_bool(f);
    Vec3 location{0, 0, 0};
    vm.get_struct(f, &location, sizeof location);
    const bool use_location = vm.last_parm_given();
    const bool no_rep_relevant = vm.get_bool(f);
    (void)no_rep_relevant;
    // Mirror's Edge cooked declaration has seven NativeParms (Alice has six);
    // consume the 7th optional bool on ME or bytecode calls without over-reading
    // Alice's 6-parm buffer.
    if (!f.parm_buffer || vm.linker().profile() == GameProfile::MirrorsEdge) {
        const bool occlusion_gate = vm.get_bool(f);
        (void)occlusion_gate;
    }
    vm.finish(f);
    AudioRuntime* a = audio_instance(vm);
    if (!a || !self) return;
    bool fixed = use_location;
    if (vm.linker().profile() == GameProfile::MirrorsEdge) {
        // PC 0x00EF453A and PlayerController.ClientHearSound: the place of the
        // actor, or zero, stands for the actor, and the sound goes with him.
        const auto same = [&](Vec3 v) { return location.x == v.x && location.y == v.y && location.z == v.z; };
        const Vec3 here = vm.world->get_vec(self, "Location");
        if (!a->hears(self, cue, fixed ? location : here)) return;
        fixed = fixed && !same(here) && !same({0, 0, 0});
    }
    a->actor_play_sound(self, cue, fixed ? &location : nullptr, fixed, nullptr,
                        stop_with_owner ? SoundTie::Unknown : SoundTie::Loose);
}

void n_CreateAudioComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* cue = vm.get_object(f);
    const bool play = vm.get_bool(f);
    const bool stop_with_owner = vm.get_bool(f);
    (void)stop_with_owner;
    const bool use_location = vm.get_bool(f);
    Vec3 location{0, 0, 0};
    vm.get_struct(f, &location, sizeof location);
    const bool attach_to_self = vm.get_bool(f);
    (void)attach_to_self;
    vm.finish(f);
    AudioRuntime* a = audio_instance(vm);
    Object* comp = a ? a->create_component(self, cue, play, use_location,
                                          use_location ? &location : nullptr)
                     : nullptr;
    if (r) put_object(r, comp);
}

void n_GetPooledAudioComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* cue = vm.get_object(f);
    Object* owner = vm.get_object(f);
    (void)vm.get_bool(f); // stop with owner
    const bool use_location = vm.get_bool(f);
    Vec3 location{0, 0, 0};
    vm.get_struct(f, &location, sizeof location);
    vm.finish(f);
    AudioRuntime* audio = audio_instance();
    if (r) put_object(r, audio ? audio->pooled_component(owner ? owner : self, cue,
                                                          use_location ? &location : nullptr)
                               : nullptr);
}

void n_ComponentPlay(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (AudioRuntime* a = audio_instance(vm)) a->component_play(self);
}

void n_ComponentStop(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (AudioRuntime* a = audio_instance(vm)) a->component_stop(self);
}

void n_ComponentIsPlaying(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    AudioRuntime* a = audio_instance(vm);
    if (r) put_bool(r, a && a->component_is_playing(self));
}

void n_ComponentFadeIn(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float duration = vm.get_float(f);
    float level = vm.get_float(f);
    if (!vm.last_parm_given()) level = 1.0f;
    vm.finish(f);
    if (AudioRuntime* a = audio_instance(vm)) a->component_fade_in(self, duration, level);
}

void n_ComponentFadeOut(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float duration = vm.get_float(f);
    float level = vm.get_float(f);
    if (!vm.last_parm_given()) level = 0.0f;
    vm.finish(f);
    if (AudioRuntime* a = audio_instance(vm)) a->component_fade_out(self, duration, level);
}

void n_ComponentAdjustVolume(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float duration = vm.get_float(f);
    const float level = vm.get_float(f);
    vm.finish(f);
    if (AudioRuntime* a = audio_instance(vm)) a->component_adjust(self, duration, level);
}

void n_ComponentSetWaveParameter(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const Name name = vm.get_name(f);
    Object* wave = vm.get_object(f);
    vm.finish(f);
    if (AudioRuntime* a = audio_instance(vm)) a->set_wave_parameter(self, name, wave);
}

void n_ComponentSetFloatParameter(Vm& vm, Frame& f, Object*, uint8_t*) {
    (void)vm.get_name(f);
    (void)vm.get_float(f);
    vm.finish(f);
}

void n_ComponentResetToDefaults(Vm& vm, Frame& f, Object*, uint8_t*) { vm.finish(f); }

void n_SetSoundMode(Vm& vm, Frame& f, Object*, uint8_t* r) {
    const Name mode = vm.get_name(f);
    vm.finish(f);
    if (AudioRuntime* a = audio_instance(vm)) a->set_sound_mode(names().str(mode));
    if (r) put_bool(r, true);
}

void n_GetCueDuration(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    AudioRuntime* a = audio_instance(vm);
    float d = a ? a->cue_duration(self) : 0.0f;
    if (!(d > 0.0f) && self) {
        Property* p = class_prop(self, "Duration");
        if (p && p->pk == PropKind::Float && self->props) std::memcpy(&d, self->props + p->offset, 4);
    }
    if (r) put_float(r, d);
}

void n_SeqActPlaySoundActivated(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (AudioRuntime* a = audio_instance(vm)) a->kismet_play_sound(self);
}

// ---------------------------------------------------------------------------
// Kismet shim
// ---------------------------------------------------------------------------
std::map<Object*, int32_t> g_activate_counts;
std::vector<Object*> g_poll_ops;
size_t g_poll_object_count = 0;

void copy_signature(Function* dst, const Function* src) {
    dst->own_props = src->own_props;
    dst->has_out_parms = src->has_out_parms;
    dst->has_owning_locals = src->has_owning_locals;
    dst->all_props = src->all_props;
    dst->props_size = src->props_size;
    dst->return_prop = src->return_prop;
    dst->num_parms = src->num_parms;
    dst->parms_size = src->parms_size;
    dst->script.clear();
    dst->script_size_mem = 0;
    dst->script_size_disk = 0;
    dst->func_flags = (src->func_flags & ~FUNC_Operator) | FUNC_Native;
}

void install_kismet_shim(Vm& vm, World& world) {
    Linker& lk = vm.linker();
    Class* play = lk.find_class("Engine.SeqAct_PlaySound");
    Class* op = lk.find_class("Engine.SequenceOp");
    Class* latent = lk.find_class("Engine.SeqAct_Latent");
    if (!play || !op || !latent) return;
    Function* source = lk.find_function(op, names().make("Activated"));
    Object* spare = lk.find("Engine.SeqAct_PlaySound.GetObjClassVersion", "Function");
    if (!source || !spare || spare->kind != ObjKind::Function) return;
    Function* fn = static_cast<Function*>(spare);
    // The path index still holds the old path; register before the rename so
    // Vm::register_native can find this object.
    if (!vm.register_native("Engine.SeqAct_PlaySound.GetObjClassVersion", n_SeqActPlaySoundActivated))
        return;

    if (fn->outer != play) return;  // this linker already has the shim
    Class* clone = lk.own_class_shim(std::make_unique<Class>(*play));
    // Skip SeqAct_Latent in the chain: the runtime owns the wait and the
    // Finished output. The property offsets are unchanged (the copy keeps the
    // 364-byte layout), and every function/property lookup still works.
    clone->super = play->super ? play->super->super : nullptr;
    clone->funcs.clear();
    fn->name = names().make("Activated");
    fn->outer = clone;
    copy_signature(fn, source);
    const uint64_t key = name_key(fn->name);
    clone->funcs[key] = fn;
    play->funcs[key] = fn;  // subclasses (AliceGame.SeqAct_Speak) find it too
    play->funcs.erase(name_key(names().make("GetObjClassVersion")));

    int swapped = 0;
    for (Object* o : lk.objects()) {
        if (!o || o->kind != ObjKind::Object || !o->props || !o->cls) continue;
        if (!o->is_a(play)) continue;
        o->cls = clone;
        set_bool(o, "bAutoActivateOutputLinks", false);
        set_bool(o, "bLatentExecution", false);
        ++swapped;
    }
    if (swapped)
        world.note_once("audio: SeqAct_PlaySound instances wait for the audio clock and fire Finished");
    (void)latent;
}

}  // namespace

void register_audio_natives(Vm& vm, World& world) {
    // A second scenario can reuse addresses and object counts. None of these
    // pointers or activation counts may survive the previous linker.
    g_poll_ops.clear();
    g_poll_object_count = 0;
    g_activate_counts.clear();
    register_audio_runtime(vm, world);
    struct Entry {
        const char* path;
        NativeFn fn;
    };
    static const Entry table[] = {
        {"Engine.Actor.PlaySound", n_PlaySound},
        {"Engine.Actor.CreateAudioComponent", n_CreateAudioComponent},
        {"Engine.PlayerController.GetPooledAudioComponent", n_GetPooledAudioComponent},
        {"Engine.AudioComponent.Play", n_ComponentPlay},
        {"Engine.AudioComponent.Stop", n_ComponentStop},
        {"Engine.AudioComponent.IsPlaying", n_ComponentIsPlaying},
        {"Engine.AudioComponent.FadeIn", n_ComponentFadeIn},
        {"Engine.AudioComponent.FadeOut", n_ComponentFadeOut},
        {"Engine.AudioComponent.AdjustVolume", n_ComponentAdjustVolume},
        {"Engine.AudioComponent.SetWaveParameter", n_ComponentSetWaveParameter},
        {"Engine.AudioComponent.SetFloatParameter", n_ComponentSetFloatParameter},
        {"Engine.AudioComponent.ResetToDefaults", n_ComponentResetToDefaults},
        {"Engine.AudioDevice.SetSoundMode", n_SetSoundMode},
        {"Engine.SoundCue.GetCueDuration", n_GetCueDuration},
    };
    for (const Entry& e : table) vm.register_native(e.path, e.fn);
    AudioRuntime* audio = audio_instance(vm);
    // The v536 Kismet handler owns playback and the latent output clock.
    // Keep its original class so Stop can interrupt a running action.
    if (audio && audio->ready() && vm.linker().profile() != GameProfile::MirrorsEdge)
        install_kismet_shim(vm, world);
}

void audio_clear_kismet_poll() {
    g_poll_ops.clear();
    g_activate_counts.clear();
    g_poll_object_count = 0;
}

void audio_poll_kismet() {
    AudioRuntime* a = audio_instance();
    if (!a) return;
    // The two non-latent music/mode actions are cheap to poll: ActivateCount
    // changes once per input pulse, and their Out fires at activation as the
    // engine does. PlaySound goes through its Activated override instead.
    const Linker* lk = &a->linker();
    // SP00 has neither action. An empty result is still valid until an
    // object is added or registration / level removal invalidates the count.
    if (g_poll_object_count != lk->objects().size() ||
        (g_poll_ops.empty() && lk->profile() != GameProfile::MirrorsEdge)) {
        g_poll_ops.clear();
        g_poll_object_count = lk->objects().size();
        for (Object* o : lk->objects()) {
            if (!o || !o->cls || !o->props || o->kind != ObjKind::Object) continue;
            const std::string cls = o->cls->path();
            if (cls == "Engine.SeqAct_PlayMusicTrack" || cls == "Engine.SeqAct_SetSoundMode")
                g_poll_ops.push_back(o);
        }
    }
    for (Object* o : g_poll_ops) {
        const std::string cls = o->cls->path();
        const int32_t count = get_int(o, "ActivateCount", 0);
        auto it = g_activate_counts.find(o);
        if (it == g_activate_counts.end()) {
            g_activate_counts[o] = count;
            continue;
        }
        if (count == it->second) continue;
        it->second = count;
        if (cls == "Engine.SeqAct_PlayMusicTrack") a->kismet_music(o);
        else a->kismet_sound_mode(o);
    }
}


void audio_forget_native_objects(const ObjectSet& removed) {
    erase_keys(g_activate_counts, removed);
    g_poll_ops.clear(); g_poll_object_count = 0;
}

}  // namespace amr
