// Read-only host census of loaded audio activation graphs and reflection.
#pragma once

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <string>

#include "core/linker.h"
#include "core/package.h"
#include "core/props.h"
#include "core/scenario.h"
#include "core/world.h"

namespace amr {

class AudioActivationAudit {
public:
    explicit AudioActivationAudit(const std::string& file) : out_(file) {}
    bool good() const { return bool(out_); }

    void observe(const ScenarioFrame& frame) {
        std::set<Package*> loaded;
        for (auto* actor : frame.world->actors())
            if (actor && actor->package) loaded.insert(actor->package);
        bool added = false;
        for (auto* package : loaded) {
            if (!packages_.insert(package).second) continue;
            added = true;
            out_ << "package\t" << frame.frame << '\t' << package->name() << '\n';
            for (auto* object : frame.linker->objects()) {
                if (object && object->package == package && object->props &&
                    object->kind == ObjKind::Object &&
                    !(object->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)))
                    census(object, frame);
            }
        }
        if (added) schema(*frame.linker);
        for (auto* object : frame.linker->objects()) {
            if (!object || !object->props || !loaded.count(object->package) ||
                object->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) continue;
            if (has(object, "SequenceOp")) {
                const int count = std::atoi(text(object, "ActivateCount").c_str());
                if (count != activation_counts_[object])
                    out_ << "activation\t" << frame.frame << '\t' << path(object) << '\t' << count << '\n';
                activation_counts_[object] = count;
            }
            if (has(object, "SequenceEvent")) {
                const int count = std::atoi(text(object, "TriggerCount").c_str());
                if (count != event_counts_[object])
                    out_ << "event\t" << frame.frame << '\t' << path(object) << '\t'
                         << count << '\t' << text(object, "EventName") << '\n';
                event_counts_[object] = count;
            }
        }
    }

private:
    static Property* prop(Object* object, const char* key) {
        return object && object->cls ? object->cls->find_prop(names().make(key)) : nullptr;
    }
    static Object* ref(Object* object, const char* key) {
        auto* p = prop(object, key);
        Object* value = nullptr;
        if (p && object->props && (p->pk == PropKind::Object || p->pk == PropKind::Component))
            std::memcpy(&value, object->props + p->offset, sizeof value);
        return value;
    }
    static std::string path(Object* object) { return object ? object->path() : "None"; }
    static bool has(Object* object, const char* name) {
        for (auto* cls = object ? object->cls : nullptr; cls; cls = cls->super_class())
            if (names().str(cls->name) == name) return true;
        return false;
    }
    static std::string text(Object* object, const char* key) {
        auto* p = prop(object, key);
        if (!p || !object->props) return "missing";
        const auto* value = object->props + p->offset;
        if (p->pk == PropKind::Bool) return bool_get(p, value) ? "true" : "false";
        if (p->pk == PropKind::Int) {
            int n;
            std::memcpy(&n, value, 4);
            return std::to_string(n);
        }
        if (p->pk == PropKind::Float) {
            float n;
            std::memcpy(&n, value, 4);
            return std::to_string(n);
        }
        if (p->pk == PropKind::Name) {
            Name n;
            std::memcpy(&n, value, sizeof n);
            return names().str(n);
        }
        if (p->pk == PropKind::Object || p->pk == PropKind::Component) return path(ref(object, key));
        if (p->pk == PropKind::Array)
            return std::to_string(reinterpret_cast<const ScriptArray*>(value)->num);
        return "struct";
    }

    void census(Object* object, const ScenarioFrame& frame) {
        const bool audio = has(object, "AmbientSound") || has(object, "AudioComponent") ||
            has(object, "InterpTrackSound") || has(object, "InterpTrackAudioMaster") ||
            has(object, "SeqAct_PlaySound") || has(object, "SeqAct_PlayMusicTrack") || ref(object, "SoundCue");
        if (!audio && !has(object, "SequenceOp")) return;
        out_ << "object\t" << frame.frame << '\t' << path(object) << '\t' << object->cls->path();
        for (auto key : {"bEnabled", "bActive", "bAutoPlay", "bAllowSpatialization", "bUseOwnerLocation",
                         "bAutoActivateOutputLinks", "TriggerCount", "MaxTriggerCount", "ReTriggerDelay",
                         "EventName", "Originator", "Instigator", "AudioComponent", "AmbientProperties",
                         "SoundNodeInstance", "SoundCueInstance", "SoundCue", "PlaySound", "Targets",
                         "VolumeMultiplier", "FadeInTime", "Delay", "PackageName", "Sounds"})
            if (prop(object, key)) out_ << '\t' << key << '=' << text(object, key);
        if (audio) {
            auto* component = ref(object, "AudioComponent");
            const auto v = frame.world->get_vec(object, "Location");
            out_ << "\tcomponent_cue=" << path(ref(component, "SoundCue"))
                 << "\tlocation=" << v.x << ',' << v.y << ',' << v.z;
        }
        if (auto* music = prop(object, "MusicTrack")) {
            auto* type = prop_struct_type(music);
            auto* cue = type ? type->find_prop(names().make("TheSoundCue")) : nullptr;
            Object* sound = nullptr;
            if (cue) std::memcpy(&sound, object->props + music->offset + cue->offset, sizeof sound);
            out_ << "\tmusic_cue=" << path(sound);
        }
        out_ << '\n';
        if (auto* sounds = prop(object, "Sounds")) {
            auto* inner = prop_inner(sounds);
            auto* type = inner ? prop_struct_type(inner) : nullptr;
            auto* sound = type ? type->find_prop(names().make("Sound")) : nullptr;
            auto* time = type ? type->find_prop(names().make("Time")) : nullptr;
            auto* array = reinterpret_cast<const ScriptArray*>(object->props + sounds->offset);
            for (int i = 0; sound && time && i < array->num; ++i) {
                const auto* data = static_cast<const uint8_t*>(array->data) + i * prop_element_stride(inner);
                Object* cue = nullptr;
                float t = 0.f;
                std::memcpy(&cue, data + sound->offset, sizeof cue);
                std::memcpy(&t, data + time->offset, sizeof t);
                out_ << "track\t" << frame.frame << '\t' << path(object) << '\t'
                     << i << '\t' << t << '\t' << path(cue) << '\n';
            }
        }
        if (has(object, "SeqAct_Interp")) {
            auto* variables = prop(object, "VariableLinks");
            auto* inner = variables ? prop_inner(variables) : nullptr;
            auto* type = inner ? prop_struct_type(inner) : nullptr;
            auto* linked = type ? type->find_prop(names().make("LinkedVariables")) : nullptr;
            auto* array = variables ? reinterpret_cast<const ScriptArray*>(object->props + variables->offset) : nullptr;
            for (int i = 0; linked && array && i < array->num; ++i) {
                const auto* data = static_cast<const uint8_t*>(array->data) + i * prop_element_stride(inner);
                auto* refs = reinterpret_cast<const ScriptArray*>(data + linked->offset);
                auto* values = static_cast<Object* const*>(refs->data);
                for (int j = 0; j < refs->num; ++j)
                    if (has(values[j], "InterpData"))
                        out_ << "matinee\t" << frame.frame << '\t' << path(object) << '\t' << path(values[j]) << '\n';
            }
        }
        auto* outputs = prop(object, "OutputLinks");
        if (!outputs || outputs->pk != PropKind::Array) return;
        auto* inner = prop_inner(outputs);
        auto* type = inner ? prop_struct_type(inner) : nullptr;
        auto* links = type ? type->find_prop(names().make("Links")) : nullptr;
        auto* desc = type ? type->find_prop(names().make("LinkDesc")) : nullptr;
        auto* item = links ? prop_inner(links) : nullptr;
        auto* link_type = item ? prop_struct_type(item) : nullptr;
        auto* target = link_type ? link_type->find_prop(names().make("LinkedOp")) : nullptr;
        auto* input = link_type ? link_type->find_prop(names().make("InputLinkIdx")) : nullptr;
        if (!target || !input) return;
        auto* array = reinterpret_cast<const ScriptArray*>(object->props + outputs->offset);
        for (int i = 0; i < array->num; ++i) {
            const auto* data = static_cast<const uint8_t*>(array->data) + i * prop_element_stride(inner);
            const auto label = desc ? str_get(*reinterpret_cast<const ScriptArray*>(data + desc->offset)) : "";
            auto* edges = reinterpret_cast<const ScriptArray*>(data + links->offset);
            for (int j = 0; j < edges->num; ++j) {
                const auto* entry = static_cast<const uint8_t*>(edges->data) + j * prop_element_stride(item);
                Object* to = nullptr;
                int index = 0;
                std::memcpy(&to, entry + target->offset, sizeof to);
                std::memcpy(&index, entry + input->offset, 4);
                out_ << "edge\t" << frame.frame << '\t' << path(object) << '\t' << i << '\t'
                     << label << '\t' << path(to) << '\t' << index << '\n';
            }
        }
    }

    void schema(Linker& linker) {
        // Reflection for tools/checkpoint_kismet.py; no game bytes embedded.
        for (auto* object : linker.objects()) {
            if (!object || !schema_seen_.insert(object).second) continue;
            if (object->kind == ObjKind::Class || object->kind == ObjKind::ScriptStruct) {
                auto* type = static_cast<Struct*>(object);
                out_ << "S\t" << path(type) << '\t' << path(type->super) << '\n';
                for (auto* p : type->own_props)
                    out_ << "P\t" << path(type) << '\t' << names().str(p->name) << '\t'
                         << int(p->pk) << '\t' << p->prop_flags << '\t' << p->array_dim
                         << '\t' << path(p->ref) << '\n';
            }
            if (object->kind == ObjKind::Property) {
                auto* p = static_cast<Property*>(object);
                out_ << "T\t" << path(p) << '\t' << int(p->pk) << '\t' << p->prop_flags
                     << '\t' << p->array_dim << '\t' << path(p->ref) << '\n';
            }
            if (object->kind == ObjKind::Object && object->cls)
                out_ << "O\t" << path(object) << '\t' << path(object->cls) << '\n';
        }
    }

    std::ofstream out_;
    std::set<Package*> packages_;
    std::map<Object*, int> event_counts_, activation_counts_;
    std::set<Object*> schema_seen_;
};

}  // namespace amr
