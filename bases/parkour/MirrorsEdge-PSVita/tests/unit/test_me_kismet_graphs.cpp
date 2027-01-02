// Random level sequences for tools/kismet_bench/graphs.py: what our scheduler and our actions do with each of them, so
// that the PC program can run the same ones. ME_KISMET_GRAPHS=OUT,SEED,COUNT[,WORD...] asks for the file. `flat` leaves
// out the sequences inside a sequence, `start` the Stop and Pause of a Delay, `once` the links back to an earlier action.
// `chance` adds the RandomSwitch, the random float of a DelaySwitch and the events at a distance: both sides draw from the
// same start for each sequence. `more` adds the DelaySwitch, the CompareFloat and the ForceMaterialMipsResident.
// `scene` adds the Matinee, without tracks: its inputs, its clock and its outputs. `sound` adds the PlaySound.
// ME_KISMET_MAPS names the map whose actors are the targets.
#include <algorithm>
#include <array>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/collision_instanced.h"
#include "hull_reference.h"
#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/audio_data.h"
#include "core/audio_runtime.h"
#include "core/instance.h"
#include "core/kismet.h"
#include "core/live_camera.h"
#include "core/matinee.h"
#include "core/particle_life.h"
#include "core/me_campaign.h"
#include "core/me_fade.h"
#include "core/me_hud.h"
#include "core/me_popup.h"
#include "core/me_ui_pack.h"
#include "core/me_matinee.h"
#include "core/me_parkour.h"
#include "core/me_post.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/me_training.h"
#include "core/me_world.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/player.h"
#include "core/particle_source.h"
#include "core/vm.h"
#include "core/world.h"
#include "me_one_map.h"
#include "read_progress.h"
#include "temp_dir.h"
#include "test.h"

using namespace amr;

namespace {

uint32_t bits(float v) {
    uint32_t n;
    std::memcpy(&n, &v, sizeof n);
    return n;
}

std::string short_name(const Class* c) { return names().str(c->name); }

struct Graphs {
    std::FILE* out;
    MeRuntime& rt;
    World& world;
    uint32_t seed;
    bool nested, only_start, once, more, chance, scene, sound, linked;
    Object* cue = nullptr;
    int graph = 0;
    std::vector<Object*> pool;
    std::set<std::string> told;

    struct Op {
        Object* o;
        std::string type;
        int parent;
    };
    std::vector<Op> ops;

    uint32_t dice(uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    }
    void chain(const Class* c) {
        std::string line;
        for (const Struct* at = c; at; at = at->super) line += "\t" + names().str(at->name);
        if (told.insert(line).second) std::fprintf(out, "chain%s\n", line.c_str());
    }
    apt::Value at(Object* o, const char* name) { return apt::property(o, name); }
    apt::Value resize(const apt::Value& list, int32_t n) {
        array_resize(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(list.data)), n, prop_element_stride(prop_inner(list.property)));
        return list;
    }
    template <class T> void put(const apt::Value& to, T value) {
        if (!to.data) throw std::runtime_error("a field is missing");
        std::memcpy(const_cast<uint8_t*>(to.data), &value, sizeof value);
    }
    void flag(const apt::Value& to, bool on) {
        if (!to.data) throw std::runtime_error("a flag is missing");
        bool_set(to.property, const_cast<uint8_t*>(to.data), on);
    }
    // A link that fills a field of the action. The floats and whole numbers of one link are added, the flags must all be set.
    void name_link(Object* o, const char* field, const std::vector<Object*>& to) {
        const auto links = at(o, "VariableLinks");
        const int32_t n = links.array().num;
        const auto link = resize(links, n + 1).element(n);
        const auto kind = at(o, field).property->pk;
        text(link.field("LinkDesc"), field);
        put(link.field("PropertyName"), names().make(field));
        put(link.field("ExpectedType"), static_cast<Object*>(rt.linker.find_class(kind == PropKind::Float ? "Engine.SeqVar_Float" : kind == PropKind::Bool ? "Engine.SeqVar_Bool" : "Engine.SeqVar_Int")));
        const auto list = resize(link.field("LinkedVariables"), int32_t(to.size()));
        for (size_t k = 0; k < to.size(); ++k) put(list.element(int32_t(k)), to[k]);
    }
    void text(const apt::Value& to, const char* s) { str_set(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(to.data)), s); }

    int add(const char* type, int parent) {
        auto* cls = rt.linker.find_class(type);
        if (!cls) throw std::runtime_error(type);
        const int i = int(ops.size());
        Object* outer = parent < 0 ? nullptr : ops[size_t(parent)].o;
        auto* o = rt.vm->new_object(cls, outer, names().make("KG" + std::to_string(graph) + "_" + std::to_string(i)));
        ops.push_back({o, short_name(cls), parent});
        chain(cls);
        if (outer) {
            world.set_object(o, "ParentSequence", outer);
            const auto list = at(outer, "SequenceObjects");
            const int32_t n = list.array().num;
            resize(list, n + 1);
            put(list.element(n), o);
        }
        return i;
    }
    std::string value(Object* o, const char* name) {
        const auto v = at(o, name);
        if (!v.data) throw std::runtime_error(std::string(name) + " is missing in " + o->cls->path());
        if (v.property->pk == PropKind::Bool) return std::to_string(int(v.flag()));
        if (v.property->pk == PropKind::Float) return std::to_string(bits(v.as<float>(PropKind::Float)));
        if (v.property->pk == PropKind::Array) {
            std::string s = "[";
            for (int32_t i = 0; i < v.array().num; ++i) s += (i ? "," : "") + std::to_string(v.element(i).as<int32_t>(PropKind::Int));
            return s;
        }
        return std::to_string(v.as<int32_t>(PropKind::Int));
    }
    std::string fields(const Op& op, bool all) {
        std::string s;
        const auto say = [&](const char* name) { s += std::string("\t") + name + "=" + value(op.o, name); };
        const bool action = op.o->is_a(rt.linker.find_class("Engine.SequenceAction"));
        const bool event = op.o->is_a(rt.linker.find_class("Engine.SequenceEvent"));
        if (op.type == "Sequence") return all ? "\tbEnabled=1" : s;
        if (op.type == "SeqVar_Bool") return s = "\tbValue=" + value(op.o, "bValue");
        if (op.type == "SeqVar_Int") return s = "\tIntValue=" + value(op.o, "IntValue");
        if (op.type == "SeqVar_RandomFloat") return s = (all ? "\tMin=" + value(op.o, "Min") + "\tMax=" + value(op.o, "Max") : "") + "\tFloatValue=" + value(op.o, "FloatValue");
        if (op.type == "InterpData") return s = "\tInterpLength=" + value(op.o, "InterpLength");
        if (op.type == "SeqVar_Float") return s = "\tFloatValue=" + value(op.o, "FloatValue");
        if (all) {
            say("bLatentExecution");
            say("bAutoActivateOutputLinks");
            if (action) say("bCallHandler");
            if (op.type == "SeqAct_Gate") say("AutoCloseCount");
            if (op.type == "SeqAct_PlaySound") say("ExtraDelay"), s += "\tcue=" + std::to_string(int(at(op.o, "PlaySound").object() != nullptr));
            if (op.type == "SeqCond_Increment") say("IncrementAmount"), say("ValueB");
            if (op.type == "SeqAct_ActivateRemoteEvent" || op.type == "SeqEvent_RemoteEvent") s += "\tEventName=" + names().str(at(op.o, "EventName").as<Name>(PropKind::Name));
            if (op.type == "SeqAct_RandomSwitch") say("bLooping"), say("bAutoDisableLinks");
            if (op.type == "SeqAct_Switch") say("IncrementAmount"), say("bLooping"), say("bAutoDisableLinks"), say("LinkCount");
            if (op.type == "SeqAct_ForceMaterialMipsResident") say("ForceDuration");
            if (op.type == "SeqCond_CompareFloat") say("ValueA"), say("ValueB");
            if (op.type == "SeqAct_Interp")
                for (const char* name : {"ForceStartPosition", "bLooping", "bRewindOnPlay", "bNoResetOnRewind", "bRewindIfAlreadyPlaying", "bForceStartPos"}) say(name);
            if (event) say("ReTriggerDelay"), say("bPlayerOnly"), say("bClientSideOnly");
        }
        if (event) say("bEnabled"), say("TriggerCount"), say("MaxTriggerCount");
        else say("bActive"), say("ActivateCount");
        if (op.type == "SeqAct_Delay" || op.type == "SeqAct_ForceMaterialMipsResident") say("RemainingTime");
        if (op.type == "SeqAct_Delay") say("Duration");
        if (op.type == "SeqAct_DelaySwitch") say("CurrentIdx"), say("SwitchDelay"), say("NextLinkTime");
        if (op.type == "SeqAct_Interp") say("Position"), say("bIsPlaying"), say("bPaused"), say("bReversePlayback"), say("PlayRate"), say("bIsSkippable");
        if (op.type == "SeqAct_Gate") say("bOpen");
        if (op.type == "SeqAct_PlaySound") say("SoundDuration"), say("bStopped");
        if (op.type == "SeqAct_Switch") say("Indices");
        if (op.type == "SeqAct_RandomSwitch") say("AutoDisabledIndices");
        if (op.type == "SeqCond_Increment") say("ValueA");
        if (op.type == "SeqAct_SetInt" || op.type == "SeqAct_SetFloat") say("Value"), say("Target");
        return s;
    }
    std::string impulses(Object* o) {
        std::string s;
        for (const char* list : {"InputLinks", "OutputLinks"}) {
            for (int32_t i = 0; i < at(o, list).array().num; ++i) {
                const auto link = at(o, list).element(i);
                s += std::to_string(int(link.field("bHasImpulse").flag()) + 2 * int(link.field("bDisabled").flag()));
            }
            s += ".";
        }
        return s;
    }

    void fill(int seq, int depth) {
        static const char* const types[] = {"Engine.SeqAct_Toggle", "Engine.SeqAct_Toggle", "Engine.SeqAct_Delay", "Engine.SeqAct_Delay",
                                            "Engine.SeqAct_Switch", "Engine.SeqAct_Gate", "Engine.SeqCond_Increment", "Engine.SeqCond_CompareBool"};
        const int events = 1 + int(dice(3));
        for (int i = 0; i < events; ++i) add("Engine.SeqEvent_RemoteEvent", seq);
        if (depth) {
            for (int i = 1 + int(dice(2)); i-- > 0;) add("Engine.SeqEvent_SequenceActivated", seq);
            for (int i = 1 + int(dice(2)); i-- > 0;) add("Engine.SeqAct_FinishSequence", seq);
        }
        for (int i = 2 + int(dice(6)); i-- > 0;) add(sound && dice(2) ? "Engine.SeqAct_PlaySound" : types[dice(8)], seq);
        if (chance) {
            for (int i = 1 + int(dice(2)); i-- > 0;) add("Engine.SeqAct_RandomSwitch", seq);
            for (int i = int(dice(3)); i-- > 0;) add("Engine.SeqAct_ActivateRemoteEvent", seq);
        }
        if (more) {
            for (int i = 1 + int(dice(3)); i-- > 0;) {
                const uint32_t which = dice(6);
                add(which > 1 ? "Engine.SeqAct_DelaySwitch" : which ? "Engine.SeqCond_CompareFloat" : "Engine.SeqAct_ForceMaterialMipsResident", seq);
            }
            for (int i = 0; i < 4; ++i) add(i % 2 ? "Engine.SeqVar_Int" : chance && i ? "Engine.SeqVar_RandomFloat" : "Engine.SeqVar_Float", seq);
        }
        if (scene)
            for (int i = 1 + int(dice(2)); i-- > 0;) {
                const int data = add("Engine.InterpData", seq), op = add("Engine.SeqAct_Interp", seq);
                world.set_object(ops[size_t(op)].o, "InterpData", ops[size_t(data)].o);
            }
        for (int i = 1 + int(dice(2)); i-- > 0;) add("Engine.SeqVar_Bool", seq);
        if (linked)
            for (const char* type : {"Engine.SeqVar_RandomFloat", "Engine.SeqVar_Float", "Engine.SeqVar_RandomFloat", "Engine.SeqVar_Int", "Engine.SeqVar_Int",
                                     "Engine.SeqAct_SetInt", "Engine.SeqAct_SetInt", "Engine.SeqAct_SetFloat"}) add(type, seq);
        if (nested && depth < 2)
            for (int i = depth ? int(dice(4) == 0) : int(dice(3)); i-- > 0;) {
                const int child = add("Engine.Sequence", seq);
                fill(child, depth + 1);
            }
    }
    std::vector<int> of(int parent, const std::set<std::string>& types) {
        std::vector<int> found;
        for (size_t i = 0; i < ops.size(); ++i)
            if (ops[i].parent == parent && types.count(ops[i].type)) found.push_back(int(i));
        return found;
    }
    float delay() { return dice(6) ? 0.f : float(1 + dice(8)) / 32.f; }

    void set_up(int i) {
        auto& op = ops[size_t(i)];
        auto* o = op.o;
        if (op.type == "SeqVar_Bool") return put(at(o, "bValue"), int32_t(dice(2)));
        if (op.type == "SeqVar_Int") return put(at(o, "IntValue"), int32_t(dice(9)));
        if (op.type == "SeqVar_Float") return put(at(o, "FloatValue"), float(dice(5)) / 32.f);
        if (op.type == "SeqVar_RandomFloat") return put(at(o, "Min"), float(dice(3)) / 32.f), put(at(o, "Max"), float(3 + dice(4)) / 32.f);
        if (op.type == "InterpData") return put(at(o, "InterpLength"), float(1 + dice(12)) / 32.f);
        int inputs = 1, outputs = 1 + int(dice(2));
        if (chance && (op.type == "SeqAct_ActivateRemoteEvent" || op.type == "SeqEvent_RemoteEvent")) {
            static const char* const tags[] = {"KGOne", "KGTwo", "KGThree"};
            put(at(o, "EventName"), names().make(tags[dice(3)]));
        }
        if (op.type == "Sequence") {
            inputs = i ? 1 + int(dice(2)) : 0;
            outputs = i ? 1 + int(dice(2)) : 0;
            flag(at(o, "bEnabled"), true);
        } else if (op.type.rfind("SeqEvent", 0) == 0) {
            inputs = 0;
            flag(at(o, "bEnabled"), true);
            put(at(o, "MaxTriggerCount"), int32_t(op.type == "SeqEvent_SequenceActivated" ? dice(4) : chance ? 1 + dice(5) : 0));
            put(at(o, "ReTriggerDelay"), 0.f);
        } else if (op.type == "SeqAct_Toggle" || op.type == "SeqAct_Delay") {
            inputs = 3;
        } else if (op.type == "SeqAct_Gate") {
            inputs = 4;
        } else if (op.type == "SeqAct_PlaySound") {
            inputs = 2, outputs = 3;
            put(at(o, "ExtraDelay"), float(dice(8)) / 16.f);
            put(at(o, "PlaySound"), dice(8) ? cue : nullptr);  // a cue without a wave: the extra time is all it has
        } else if (op.type == "SeqCond_Increment") {
            outputs = 5;
        } else if (op.type == "SeqCond_CompareBool") {
            outputs = 2;
        } else if (op.type == "SeqAct_Switch") {
            outputs = 2 + int(dice(3));
        } else if (op.type == "SeqAct_DelaySwitch") {
            outputs = 1 + int(dice(4));
        } else if (op.type == "SeqAct_RandomSwitch") {
            outputs = 1 + int(dice(4));
            flag(at(o, "bLooping"), dice(2));
            flag(at(o, "bAutoDisableLinks"), dice(3) != 0);
            put(at(o, "LinkCount"), int32_t(outputs));
        } else if (op.type == "SeqCond_CompareFloat") {
            outputs = 5;
            put(at(o, "ValueA"), float(dice(4)) / 8.f);
            put(at(o, "ValueB"), float(dice(4)) / 8.f);
        }
        if (op.type == "SeqAct_Interp") {
            inputs = 5, outputs = 2;
            put(at(o, "PlayRate"), dice(3) ? 1.f : .5f);
            put(at(o, "ForceStartPosition"), float(dice(6)) / 32.f);
            flag(at(o, "bLooping"), dice(5) == 0);
            for (const char* name : {"bRewindOnPlay", "bNoResetOnRewind", "bRewindIfAlreadyPlaying"}) flag(at(o, name), dice(2));
            flag(at(o, "bForceStartPos"), dice(4) == 0);
            flag(at(o, "bClientSideOnly"), false);
            flag(at(o, "bSkipUpdateIfNotVisible"), false);
        }
        if (op.type == "SeqAct_ForceMaterialMipsResident") put(at(o, "ForceDuration"), float(dice(8)) / 16.f);
        if (op.type == "SeqAct_Delay") put(at(o, "Duration"), float(dice(8)) / 16.f);
        if (op.type == "SeqAct_Gate") flag(at(o, "bOpen"), dice(2)), put(at(o, "AutoCloseCount"), int32_t(dice(4)));
        if (op.type == "SeqCond_Increment") put(at(o, "ValueB"), int32_t(1 + dice(9))), put(at(o, "IncrementAmount"), int32_t(1));
        if (op.type == "SeqAct_SetInt") put(at(o, "Value"), int32_t(dice(9)));
        if (op.type == "SeqAct_SetFloat") put(at(o, "Value"), float(dice(5)) / 32.f);
        if (op.type == "SeqAct_Switch") {
            flag(at(o, "bLooping"), dice(2));
            flag(at(o, "bAutoDisableLinks"), dice(5) == 0);
            put(at(o, "IncrementAmount"), int32_t(dice(3)));
            put(at(o, "LinkCount"), int32_t(outputs));
            put(resize(at(o, "Indices"), 1).element(0), int32_t(1 + dice(uint32_t(outputs))));
        }
        resize(at(o, "VariableLinks"), 0);
        resize(at(o, "EventLinks"), 0);
        resize(at(o, "InputLinks"), inputs);
        resize(at(o, "OutputLinks"), outputs);
        if (op.type == "SeqAct_Toggle" || op.type == "SeqCond_CompareBool") {
            const auto link = resize(at(o, "VariableLinks"), 1).element(0);
            text(link.field("LinkDesc"), "Bool");
            const auto vars = of(op.parent, {"SeqVar_Bool"});
            const auto list = resize(link.field("LinkedVariables"), int32_t(dice(uint32_t(vars.size()) + 1)));
            for (int32_t k = 0; k < list.array().num; ++k) put(list.element(k), ops[size_t(vars[size_t(k)])].o);
        }
        if (op.type == "SeqAct_DelaySwitch") {
            const auto links = resize(at(o, "VariableLinks"), 2);
            for (int n = 0; n < 2; ++n) {
                text(links.element(n).field("LinkDesc"), n ? "Active Link" : "Delay");
                const auto vars = n ? of(op.parent, {"SeqVar_Int"}) : of(op.parent, {"SeqVar_Float", "SeqVar_RandomFloat"});
                const auto list = resize(links.element(n).field("LinkedVariables"), int32_t(dice(uint32_t(vars.size()) + 1)));
                for (int32_t k = 0; k < list.array().num; ++k) put(list.element(k), ops[size_t(vars[size_t(k)])].o);
            }
        }
        if (linked) {
            const auto some = [&](const char* field, const std::set<std::string>& types) {
                std::vector<Object*> to;
                for (int v : of(op.parent, types))
                    if (dice(2)) to.push_back(ops[size_t(v)].o);
                name_link(o, field, to);
            };
            if (op.type == "SeqAct_Interp") some("PlayRate", {"SeqVar_Float", "SeqVar_RandomFloat"}), some("bIsSkippable", {"SeqVar_Bool"});
            if (op.type == "SeqAct_SetInt") some("Value", {"SeqVar_Int"}), some("Target", {"SeqVar_Int"});
            if (op.type == "SeqAct_SetFloat") some("Value", {"SeqVar_Float", "SeqVar_RandomFloat"}), some("Target", {"SeqVar_Float"});
            if (op.type == "SeqAct_Delay") some("Duration", {"SeqVar_Float", "SeqVar_RandomFloat"});
            if (op.type == "SeqEvent_RemoteEvent") some("MaxTriggerCount", {"SeqVar_Int"});
        }
        if (op.type == "SeqAct_Toggle") {
            const auto events = of(op.parent, {"SeqEvent_RemoteEvent"});
            const auto link = resize(at(o, "EventLinks"), 1).element(0);
            const auto list = resize(link.field("LinkedEvents"), dice(3) == 0);
            for (int32_t k = 0; k < list.array().num; ++k) put(list.element(k), ops[size_t(events[dice(uint32_t(events.size()))])].o);
            const auto targets = resize(at(o, "Targets"), pool.empty() ? 0 : int32_t(dice(4)));
            for (int32_t k = 0; k < targets.array().num; ++k) put(targets.element(k), dice(8) ? pool[dice(uint32_t(pool.size()))] : nullptr);
        }
    }
    void tell(int i) {
        auto& op = ops[size_t(i)];
        const auto id = [&](const Object* o) {
            for (size_t k = 0; k < ops.size(); ++k)
                if (ops[k].o == o) return int(k);
            return -1;
        };
        std::fprintf(out, "op\t%d\t%s\t%d%s\n", i, op.type.c_str(), op.parent, fields(op, true).c_str());
        if (op.type.rfind("SeqVar", 0) == 0 || op.type == "InterpData") return;
        if (op.type == "SeqAct_Interp") std::fprintf(out, "data\t%d\t%d\n", i, id(at(op.o, "InterpData").object()));
        for (const char* list : {"InputLinks", "OutputLinks"})
            for (int32_t k = 0; k < at(op.o, list).array().num; ++k) {
                const auto link = at(op.o, list).element(k);
                std::fprintf(out, "link\t%d\t%s\t%d\t%u\t%d", i, list, int(link.field("bDisabled").flag()),
                             bits(link.field("ActivateDelay").as<float>(PropKind::Float)), id(link.field("LinkedOp").object()));
                if (const auto to = link.field("Links"); to.data)
                    for (int32_t n = 0; n < to.array().num; ++n)
                        std::fprintf(out, "\t%d\t%d", id(to.element(n).field("LinkedOp").object()),
                                     to.element(n).field("InputLinkIdx").as<int32_t>(PropKind::Int));
                std::fprintf(out, "\n");
            }
        const auto row = [&](const char* kind, const apt::Value& list, auto&& number) {
            std::fprintf(out, "%s\t%d", kind, i);
            for (int32_t k = 0; k < list.array().num; ++k) std::fprintf(out, "\t%d", number(list.element(k).object()));
            std::fprintf(out, "\n");
        };
        for (int32_t k = 0; k < at(op.o, "VariableLinks").array().num; ++k) {
            const auto link = at(op.o, "VariableLinks").element(k);
            if (const auto field = link.field("PropertyName").as<Name>(PropKind::Name); !field.none()) {
                std::fprintf(out, "named\t%d\t%s\t%s", i, names().str(field).c_str(), short_name(static_cast<const Class*>(link.field("ExpectedType").object())).c_str());
                for (int32_t n = 0; n < link.field("LinkedVariables").array().num; ++n) std::fprintf(out, "\t%d", id(link.field("LinkedVariables").element(n).object()));
                std::fprintf(out, "\n");
                continue;
            }
            row(op.type != "SeqAct_DelaySwitch" ? "vars" : k ? "index" : "delay", at(op.o, "VariableLinks").element(k).field("LinkedVariables"), id);
        }
        if (at(op.o, "EventLinks").array().num) row("events", at(op.o, "EventLinks").element(0).field("LinkedEvents"), id);
        if (op.type == "SeqAct_Toggle")
            row("targets", at(op.o, "Targets"), [&](const Object* o) {
                for (size_t k = 0; k < pool.size(); ++k)
                    if (pool[k] == o) return int(k);
                return -1;
            });
    }

    // The actors of the map, two of each class, a pawn and its controller, and what the scripts say of their handler.
    void actors() {
        std::map<const Class*, int> seen;
        const auto take = [&](Object* o) {
            if (o && std::find(pool.begin(), pool.end(), o) == pool.end()) pool.push_back(o);
        };
        for (auto* o : world.actors())
            if (o && o->props && world.is_live(o) && ++seen[o->cls] <= 2 && !o->is_a(rt.linker.find_class("Engine.Info"))) take(o);
        for (const char* type : {"Engine.PlayerController", "TdGame.TdPlayerPawn", "Engine.Pawn", "Engine.AIController"}) {
            auto* o = rt.vm->new_object(rt.linker.find_class(type), world.world_info()->outer, names().make(std::string("KGPool_") + short_name(rt.linker.find_class(type))));
            pool.push_back(o);
        }
        const size_t n = pool.size();
        world.set_object(pool[n - 3], "Controller", pool[n - 4]);
        world.set_object(pool[n - 4], "Pawn", pool[n - 3]);
        std::set<const Class*> asked;
        auto* toggle = rt.linker.find_class("Engine.SeqAct_Toggle");
        for (size_t i = 0; i < n; ++i) {
            auto* o = pool[i];
            chain(o->cls);
            const auto who = [&](const char* name) {
                const auto v = at(o, name);
                if (v.data)
                    for (size_t k = 0; k < n; ++k)
                        if (pool[k] == v.object()) return int(k);
                return -1;
            };
            const bool controller = o->is_a(rt.linker.find_class("Engine.Controller"));
            std::fprintf(out, "pool\t%zu\t%s\t%d\t%d\n", i, short_name(o->cls).c_str(),
                         controller ? who("Pawn") : o->is_a(world.pawn_class()) ? who("Controller") : -1, int(!world.is_live(o)));
            if (!asked.insert(o->cls).second) continue;
            auto* fn = rt.vm->find_function(o, names().make("OnToggle"));
            if (!fn) continue;
            int count = 0;
            const Property* parm = nullptr;
            for (auto* p : fn->own_props)
                if (p->prop_flags & CPF_Parm && !count++) parm = p;
            const auto* cls = parm && parm->pk == PropKind::Object && parm->ref && parm->ref->kind == ObjKind::Class ? static_cast<const Class*>(parm->ref) : nullptr;
            if (cls) chain(cls);
            std::fprintf(out, "function\t%s\t%d\t%s\n", short_name(o->cls).c_str(), count, cls ? short_name(cls).c_str() : "-");
        }
        (void)toggle;
    }

    void say_order(const Kismet& k, float dt) {
        std::fprintf(out, "tick\t%u\norder", bits(dt));
        for (const auto& entry : k.trace_lines()) {
            const auto& t = entry.second;
            if (const auto h = t.find(" handler "); h != std::string::npos) {
                for (size_t p = 0; p < pool.size(); ++p)
                    if (const auto path = pool[p]->path(); t.size() > path.size() && !t.compare(t.size() - path.size() - 1, std::string::npos, " " + path)) {
                        std::fprintf(out, "\t>%zu", p);
                        break;
                    }
            } else if (t.find(" activate ") != std::string::npos) {
                const auto g = t.find(" KG");
                if (g == std::string::npos) continue;
                std::fprintf(out, "\t%d", std::atoi(t.c_str() + t.find('_', g) + 1));
            }
        }
        std::fprintf(out, "\n");
    }
    std::string state(size_t i) {
        std::string s = "is\t" + std::to_string(i) + fields(ops[i], false);
        if (ops[i].type.rfind("SeqVar", 0) != 0 && ops[i].type != "InterpData") s += "\tlinks=" + impulses(ops[i].o);
        return s + "\n";
    }

    // A real sequence, `root`: the same actions, links, delays and numbers. An action that the bench does not have becomes a
    // Toggle without targets, or a Delay of half a second when it is latent; both sides get the same one.
    void real(Object* root) {
        static const std::set<std::string> known{"Sequence", "SeqAct_Toggle", "SeqAct_Delay", "SeqAct_Switch", "SeqAct_Gate", "SeqCond_Increment", "SeqCond_CompareBool",
            "SeqAct_FinishSequence", "SeqEvent_RemoteEvent", "SeqEvent_SequenceActivated", "SeqAct_DelaySwitch", "SeqCond_CompareFloat",
            "SeqAct_RandomSwitch", "SeqAct_ActivateRemoteEvent", "SeqAct_Interp", "SeqVar_Bool", "SeqVar_Int", "SeqVar_Float", "SeqVar_RandomFloat"};
        ++graph;
        ops.clear();
        std::fprintf(out, "graph\t%d\n", graph);
        std::vector<Object*> from;
        std::map<Object*, int> number;
        std::map<std::string, int> instead;
        const auto is = [&](Object* o, const char* type) { return o->is_a(rt.linker.find_class(type)); };
        const std::function<void(Object*, int)> walk = [&](Object* seq, int parent) {
            const int me = add("Engine.Sequence", parent);
            from.push_back(seq), number[seq] = me;
            const auto list = at(seq, "SequenceObjects");
            for (int32_t i = 0; i < list.array().num; ++i) {
                auto* o = list.element(i).object();
                if (!o || !o->props || number.count(o)) continue;
                if (is(o, "Engine.Sequence")) { walk(o, me); continue; }
                std::string type = short_name(o->cls);
                if (is(o, "Engine.InterpData")) type = "InterpData";
                else if (!known.count(type)) {
                    if (!is(o, "Engine.SequenceOp")) continue;
                    ++instead[type];
                    type = is(o, "Engine.SequenceEvent") ? "SeqEvent_RemoteEvent" : at(o, "bLatentExecution").flag() ? "SeqAct_Delay" : "SeqAct_Toggle";
                }
                number[o] = add(("Engine." + type).c_str(), me);
                from.push_back(o);
            }
        };
        walk(root, -1);
        for (size_t i = 0; i < ops.size(); ++i) {
            auto *o = ops[i].o, *old = from[i];
            const std::string& type = ops[i].type;
            const bool same = short_name(old->cls) == type, event = type.rfind("SeqEvent", 0) == 0;
            const auto copy = [&](std::initializer_list<const char*> names) {
                for (const char* name : names) {
                    const auto a = at(old, name), b = at(o, name);
                    if (!a.data || !b.data) continue;
                    if (b.property->pk == PropKind::Bool) flag(b, a.flag());
                    else if (b.property->pk == PropKind::Array) {
                        resize(b, a.array().num);
                        for (int32_t k = 0; k < a.array().num; ++k) put(b.element(k), a.element(k).as<int32_t>(PropKind::Int));
                    } else std::memcpy(const_cast<uint8_t*>(b.data), a.data, size_t(b.property->elem_size));
                }
            };
            if (type == "InterpData") { copy({"InterpLength"}); continue; }
            if (type.rfind("SeqVar", 0) == 0) { copy({"bValue", "IntValue", "FloatValue", "Min", "Max"}); continue; }
            if (event) {
                copy({"bEnabled", "MaxTriggerCount"});
                put(at(o, "ReTriggerDelay"), 0.f);
                flag(at(o, "bPlayerOnly"), false), flag(at(o, "bClientSideOnly"), false);
                if (type == "SeqEvent_RemoteEvent") put(at(o, "EventName"), same ? at(old, "EventName").as<Name>(PropKind::Name) : names().make("KGOther"));
            } else if (type == "Sequence") {
                flag(at(o, "bEnabled"), true);
            } else if (same) {
                copy({"Duration", "AutoCloseCount", "bOpen", "IncrementAmount", "ValueA", "ValueB", "EventName", "bLooping", "bAutoDisableLinks", "LinkCount", "Indices",
                      "PlayRate", "ForceStartPosition", "bRewindOnPlay", "bNoResetOnRewind", "bRewindIfAlreadyPlaying", "bForceStartPos", "Position", "bReversePlayback"});
            } else if (type == "SeqAct_Delay") put(at(o, "Duration"), .5f);
            for (const char* list : {"InputLinks", "OutputLinks"}) {
                const auto a = at(old, list), b = at(o, list);
                const bool in = list[0] == 'I';
                const int32_t least = event || type == "Sequence" ? 0 : in ? type == "SeqAct_Interp" ? 5 : 3 : type == "SeqAct_Interp" ? 2 : 0;
                resize(b, in && event ? 0 : std::max(least, a.data ? a.array().num : 0));
                for (int32_t k = 0; a.data && k < std::min(a.array().num, b.array().num); ++k) {
                    const auto x = a.element(k), y = b.element(k);
                    flag(y.field("bDisabled"), x.field("bDisabled").flag());
                    put(y.field("ActivateDelay"), x.field("ActivateDelay").as<float>(PropKind::Float));
                    if (const auto hook = number.find(x.field("LinkedOp").object()); type == "Sequence" && hook != number.end()) put(y.field("LinkedOp"), ops[size_t(hook->second)].o);
                    const auto to = x.field("Links");
                    if (in || !to.data) continue;
                    std::vector<std::pair<Object*, int32_t>> keep;
                    for (int32_t n = 0; n < to.array().num; ++n)
                        if (const auto t = number.find(to.element(n).field("LinkedOp").object()); t != number.end())
                            keep.push_back({t->first, to.element(n).field("InputLinkIdx").as<int32_t>(PropKind::Int)});
                    resize(y.field("Links"), int32_t(keep.size()));
                    for (size_t n = 0; n < keep.size(); ++n) {
                        put(y.field("Links").element(int32_t(n)).field("LinkedOp"), ops[size_t(number[keep[n].first])].o);
                        put(y.field("Links").element(int32_t(n)).field("InputLinkIdx"), keep[n].second);
                    }
                }
            }
            const auto wires = at(old, "VariableLinks");
            const auto linked = [&](const char* word, std::initializer_list<const char*> types) {
                std::vector<Object*> found;
                for (int32_t k = 0; wires.data && k < wires.array().num; ++k) {
                    if (word && str_get(*reinterpret_cast<const ScriptArray*>(wires.element(k).field("LinkDesc").data)) != word) continue;
                    const auto list = wires.element(k).field("LinkedVariables");
                    for (int32_t n = 0; n < list.array().num; ++n)
                        if (const auto t = number.find(list.element(n).object()); t != number.end())
                            for (const char* wanted : types)
                                if (ops[size_t(t->second)].type == wanted) found.push_back(ops[size_t(t->second)].o);
                }
                return found;
            };
            const auto wire = [&](const apt::Value& link, const char* word, const std::vector<Object*>& to) {
                text(link.field("LinkDesc"), word);
                const auto list = resize(link.field("LinkedVariables"), int32_t(to.size()));
                for (size_t k = 0; k < to.size(); ++k) put(list.element(int32_t(k)), to[k]);
            };
            resize(at(o, "VariableLinks"), 0);
            resize(at(o, "EventLinks"), 0);
            if (type == "SeqAct_Interp") {
                flag(at(o, "bClientSideOnly"), false), flag(at(o, "bSkipUpdateIfNotVisible"), false);
                const auto data = linked(nullptr, {"InterpData"});
                if (data.empty()) throw std::runtime_error("a Matinee without InterpData: " + old->path());
                world.set_object(o, "InterpData", data[0]);
            } else if (type == "SeqAct_Toggle" || type == "SeqCond_CompareBool") {
                wire(resize(at(o, "VariableLinks"), 1).element(0), "Bool", same ? linked("Bool", {"SeqVar_Bool"}) : std::vector<Object*>());
            } else if (type == "SeqAct_DelaySwitch") {
                const auto links = resize(at(o, "VariableLinks"), 2);
                wire(links.element(0), "Delay", linked("Delay", {"SeqVar_Float", "SeqVar_RandomFloat"}));
                wire(links.element(1), "Active Link", linked("Active Link", {"SeqVar_Int"}));
            }
            if (same)
                for (int32_t k = 0; wires.data && k < wires.array().num; ++k) {
                    const std::string field = names().str(wires.element(k).field("PropertyName").as<Name>(PropKind::Name));
                    if (field != "PlayRate" && field != "ForceStartPosition" && field != "bIsSkippable" && field != "Duration" && field != "MaxTriggerCount") continue;
                    std::vector<Object*> to;
                    for (int32_t n = 0; n < wires.element(k).field("LinkedVariables").array().num; ++n)
                        if (const auto t = number.find(wires.element(k).field("LinkedVariables").element(n).object()); t != number.end()) to.push_back(ops[size_t(t->second)].o);
                    if (!to.empty()) name_link(o, field.c_str(), to);
                }
            if (type == "SeqAct_Toggle") {
                std::vector<Object*> events;
                const auto rows = at(old, "EventLinks");
                for (int32_t k = 0; same && rows.data && k < rows.array().num; ++k)
                    for (int32_t n = 0; n < rows.element(k).field("LinkedEvents").array().num; ++n)
                        if (const auto t = number.find(rows.element(k).field("LinkedEvents").element(n).object()); t != number.end()) events.push_back(ops[size_t(t->second)].o);
                const auto list = resize(resize(at(o, "EventLinks"), 1).element(0).field("LinkedEvents"), int32_t(events.size()));
                for (size_t k = 0; k < events.size(); ++k) put(list.element(int32_t(k)), events[k]);
                resize(at(o, "Targets"), 0);
            }
        }
        for (size_t i = 0; i < ops.size(); ++i) tell(int(i));
        Kismet k(rt.linker, *rt.vm, world);
        k.register_natives();
        k.set_trace(true);
        std::string why;
        if (!k.adopt_sequence(ops[0].o, &why)) throw std::runtime_error(why);
        core_natives_seed(uint32_t(graph));
        std::vector<int> events;
        for (size_t i = 0; i < ops.size(); ++i)
            if (ops[i].type == "SeqEvent_RemoteEvent") events.push_back(int(i));
        std::vector<std::string> said(ops.size());
        const auto fire = [&](int e) { std::fprintf(out, "fire\t%d\t-1", e); std::fprintf(out, "\t%d\n", int(k.activate_event(ops[size_t(e)].o, nullptr, nullptr))); };
        const auto run = [&](int ticks) {
            for (int tick = 0; tick < ticks; ++tick) {
                const_cast<std::vector<std::pair<int, std::string>>&>(k.trace_lines()).clear();
                k.tick(1.f / 30.f);
                say_order(k, 1.f / 30.f);
                for (size_t i = 0; i < ops.size(); ++i)  // what changed; everything at the end of an event
                    if (const auto now = state(i); now != said[i] || tick + 1 == ticks) std::fprintf(out, "%s", (said[i] = now).c_str());
            }
        };
        for (int e : events) const_cast<std::vector<std::pair<int, std::string>>&>(k.trace_lines()).clear(), fire(e), run(45);
        for (int e : events) fire(e);
        run(90);
        int other = 0;
        for (const auto& [type, n] : instead) other += n;
        std::printf("    %s: %zu actions, %zu events, %d of another kind:", root->path().c_str(), ops.size(), events.size(), other);
        for (const auto& [type, n] : instead) std::printf(" %s %d", type.c_str(), n);
        std::printf("\n");
    }

    void one() {
        ++graph;
        ops.clear();
        std::fprintf(out, "graph\t%d\n", graph);
        add("Engine.Sequence", -1);
        fill(0, 0);
        for (size_t i = 0; i < ops.size(); ++i) set_up(int(i));
        for (size_t i = 0; i < ops.size(); ++i) {
            auto& op = ops[i];
            if (op.type.rfind("SeqVar", 0) == 0 || op.type == "InterpData") continue;
            std::vector<int> next;
            for (size_t k = 0; k < ops.size(); ++k)
                if (ops[k].parent == op.parent && (!once || k > i) && at(ops[k].o, "InputLinks").data && at(ops[k].o, "InputLinks").array().num) next.push_back(int(k));
            const auto inner = of(int(i), {"SeqEvent_SequenceActivated"}), ends = of(int(i), {"SeqAct_FinishSequence"});
            for (const char* list : {"InputLinks", "OutputLinks"})
                for (int32_t k = 0; k < at(op.o, list).array().num; ++k) {
                    const auto link = at(op.o, list).element(k);
                    flag(link.field("bDisabled"), dice(12) == 0);
                    put(link.field("ActivateDelay"), delay());
                    const auto& hooks = list[0] == 'I' ? inner : ends;
                    if (op.type == "Sequence" && !hooks.empty()) put(link.field("LinkedOp"), ops[size_t(hooks[size_t(k) % hooks.size()])].o);
                    if (const auto to = link.field("Links"); to.data) {
                        resize(to, next.empty() ? 0 : int32_t(dice(4) ? 1 + dice(2) : 0));
                        for (int32_t n = 0; n < to.array().num; ++n) {
                            auto* target = ops[size_t(next[dice(uint32_t(next.size()))])].o;
                            put(to.element(n).field("LinkedOp"), target);
                            put(to.element(n).field("InputLinkIdx"), only_start && short_name(target->cls) == "SeqAct_Delay" ? 0 : int32_t(dice(uint32_t(at(target, "InputLinks").array().num))));
                        }
                    }
                }
        }
        for (size_t i = 0; i < ops.size(); ++i) tell(int(i));
        Kismet k(rt.linker, *rt.vm, world);
        k.register_natives();
        k.set_trace(true);
        std::string why;
        if (!k.adopt_sequence(ops[0].o, &why)) throw std::runtime_error(why);
        core_natives_seed(uint32_t(graph));
        std::vector<int> events;
        for (size_t i = 0; i < ops.size(); ++i)
            if (ops[i].type == "SeqEvent_RemoteEvent") events.push_back(int(i));
        for (int step = 0; step < 14; ++step) {
            const_cast<std::vector<std::pair<int, std::string>>&>(k.trace_lines()).clear();  // it holds a limited number
            for (int n = step % 3 ? int(dice(4) == 0) : 1 + int(dice(3)); n-- > 0;) {
                const int e = events[dice(uint32_t(events.size()))];
                std::vector<int> some;
                const bool all = dice(3) != 0;
                if (!all) some.push_back(int(dice(uint32_t(at(ops[size_t(e)].o, "OutputLinks").array().num))));
                std::fprintf(out, "fire\t%d\t%d", e, all ? -1 : some[0]);
                const bool ran = k.activate_event(ops[size_t(e)].o, nullptr, nullptr, all ? nullptr : &some);
                std::fprintf(out, "\t%d\n", int(ran));
            }
            const float dt = float(1 + dice(6)) / 64.f;
            k.tick(dt);
            say_order(k, dt);
            for (size_t i = 0; i < ops.size(); ++i) std::fprintf(out, "%s", state(i).c_str());
        }
    }
};

}  // namespace

// The blur of a hit, tick by tick, with the values of the PC. A struct that a class of the game states in part keeps the
// other members of its parent (0x01154cb0): fade in .2, focus -500, blur 1. They are given here by hand, whatever the
// loader reads.
TEST(me_hurt_pictures_over_time) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string name = "Edge_Pt1_Bac3";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
        return;
    }
    Map map(name, data, plain);
    auto& w = *map.world;
    const auto make = [&](const char* type, const char* as) {
        return map.rt.vm->new_object(map.rt.linker.find_class(type), w.world_info()->outer, names().make(as));
    };
    auto* hud = make("TdGame.TdSPHUD", "TestHud");
    // The scripts look for the display as the owner of the manager.
    auto* manager = map.rt.vm->new_object(map.rt.linker.find_class("TdGame.TdHudEffectManager"), hud, names().make("TestEffects"));
    auto* lens = make("Engine.DOFAndBloomEffect", "TestLens");
    auto* player = make("TdGame.TdPlayerController", "TestPlayer");
    std::printf("  lens of the class: autofocus %d, reach %g, up %g, down %g, focus %g\n", w.get_bool(lens, "bAutofocus"),
                w.get_float(lens, "AutofocusMaxDistance"), w.get_float(lens, "AutofocusSpeedUp"), w.get_float(lens, "AutofocusSpeedDown"),
                w.get_float(lens, "FocusDistance"));
    auto* pawn = make("TdGame.TdPlayerPawn", "TestPawn");
    w.set_object(hud, "EffectManager", manager);
    w.set_object(manager, "DOFAndBloomPP", lens);
    w.set_object(manager, "ThePlayerPawn", pawn);
    w.set_object(hud, "PlayerOwner", player);
    w.set_object(player, "Pawn", pawn);
    // The values of the PC's own chain (Startup_INT.FX_PostProcess).
    w.set_float(lens, "AutofocusMaxDistance", 150);
    w.set_float(lens, "AutofocusSpeedDown", 6);
    w.set_float(hud, "TargetingHitDistance", 5000);
    for (const char* off : {"bEnableHitEffectPP", "bEnableHealthEffect", "bEnableReactionTimeEffect", "bEnableDeathEffect", "bEnableSaturationEffect"})
        w.set_bool(manager, off, false);
    CHECK(w.get_bool(manager, "bEnableHitEffect") && w.get_bool(manager, "bEnableHitEffectBlur"));
    struct Hit {
        const char *name, *type, *effect, *blur;
        uint8_t kind;
        float in, peak, out, amount;
    };
    const Hit hits[] = {
        {"bullet", "TdHudEffect_Bullet", "BulletHitEffect", "Blur", 0, .03f, .25f, .15f, .95f},
        {"taser", "TdHudEffect_Taser", "TaserHitEffect", "Blur", 1, .2f, .7f, 2.5f, 1},
        {"fence", "TdHudEffect_ElectricShock", "ElectricShockHitEffect", "Blur", 2, .2f, .7f, 2.5f, .75f},
        {"explosion", "TdHudEffect_ExplosionDamage", "ExplosionDamageEffect", "Blur", 3, .2f, .7f, 2, 1},
        {"landing", "TdHudEffect_FallDamage", "FallDamageEffect", "Blur", 4, .2f, .12f, .75f, 1},
        {"blow", "TdHudEffect_Melee", "MeleeHitEffect", "Blur", 5, .06f, .3f, .85f, 1},
        {"flash far", "TdHudEffect_Flashbang", "FlashbangEffect", "Blur", 6, .2f, 1.5f, 3, 1},
        {"flash near", "TdHudEffect_Flashbang", "FlashbangEffect", "BlurHeavy", 7, 1.2f, 3, 5, 1},
    };
    constexpr float step = 1.f / 30;
    // One frame as in the game: the script of the display first, with its automatic focus, then the native part.
    const auto frame = [&] {
        CHECK(w.event_parms(manager, "UpdateDOF", [&](Function* fn, uint8_t* args) {
            for (Property* p : fn->own_props)
                if (p->pk == PropKind::Float) { std::memcpy(args + p->offset, &step, 4); break; }
        }));
        me_step_hud_effects(w, hud, step, step);
    };
    const auto run = [&](const Hit& hit, float seconds) {
        std::vector<std::pair<float, float>> shots;
        w.set_float(manager, "SpazzElapse", 0);
        me_start_hit(w, manager, 20, hit.kind, 0);
        for (float t = 0; t < seconds; t += step) {
            frame();
            shots.push_back({w.get_float(lens, "MaxFarBlurAmount"), w.get_float(lens, "FocusDistance")});
        }
        return shots;
    };
    for (const auto& hit : hits) {
        auto* effect = make((std::string("TdGame.") + hit.type).c_str(), hit.name);
        w.set_object(manager, hit.effect, effect);
        auto* p = w.prop_of(effect, hit.blur);
        const std::pair<const char*, float> values[] = {{"FadeInDuration", hit.in}, {"Duration", hit.peak}, {"FadeOutDuration", hit.out},
                                                        {"FocusDistance", -500}, {"MaxFarBlurAmount", hit.amount}};
        std::printf("  %-10s loader / PC:", hit.name);
        for (const auto& [member, value] : values) {
            auto* at = effect->props + p->offset + prop_struct_type(p)->find_prop(names().make(member))->offset;
            float old;
            std::memcpy(&old, at, 4);
            std::printf(" %g/%g", old, value);
            std::memcpy(at, &value, 4);
        }
        // A weaker blur never takes the place of a stronger one: each kind starts here on a clean manager.
        w.set_float(manager, "HitEffectMaxFarBlurAmount", 0);
        w.set_float(lens, "MaxFarBlurAmount", 0);
        w.set_float(lens, "FocusDistance", 1600);
        const auto shots = run(hit, hit.in + hit.peak + hit.out + .4f);
        float most = 0, whole = 0;
        for (const auto& [blur, focus] : shots) {
            most = std::max(most, blur);
            if (blur > .01f && focus <= -400) whole += step;  // even what she holds is blurred: 400 units stay sharp round the focus
        }
        std::printf("; whole picture %.2f s;", whole);
        for (size_t i = 0; i < shots.size(); i += std::max<size_t>(2, shots.size() / 9)) std::printf(" %.2f@%.0f", shots[i].first, shots[i].second);
        std::printf("\n");
        CHECK_NEAR(most, hit.amount, 1e-5f);
        CHECK(whole >= hit.peak - step);
        CHECK(shots.back().first == 0.f);  // the automatic focus takes the last bit away, as in the PC pictures at rest
        if (hit.kind) continue;
        // The PC program after a shot, 3, 7 and 12 ticks on: values read beside three pictures. The 12th is in the fade out.
        CHECK_NEAR(shots[2].first, .95f, 1e-4f);
        CHECK_NEAR(shots[2].second, -500, .01f);
        CHECK_NEAR(shots[6].first, .95f, 1e-4f);
        bool same = false;
        for (size_t i = 10; i < 14; ++i) same |= std::fabs(shots[i].first - .5538f) < 2e-3f && std::fabs(shots[i].second - 463) < 3;
        CHECK(same);
    }
    // As on the PC, a bullet (.95) after a blow (1) blurs nothing any more: the strongest is kept.
    w.set_float(manager, "HitEffectMaxFarBlurAmount", 1);
    float most = 0;
    for (const auto& [blur, focus] : run(hits[0], .5f)) most = std::max(most, blur);
    CHECK(most < .01f);
    // She stands with her eyes on a thing at 60 units, then turns to a far view, then stands there again and runs.
    const auto look = [&](const char* name, float distance, float speed) {
        w.set_float(hud, "TargetingHitDistance", distance);
        w.set_float(pawn, "VelocityMagnitude", speed);
        std::printf("  %-10s", name);
        for (int i = 0; i < 75; ++i) {
            frame();
            if (i % 8 == 4) std::printf(" %.2f@%.0f", w.get_float(lens, "MaxFarBlurAmount"), w.get_float(lens, "FocusDistance"));
        }
        std::printf("\n");
        return w.get_float(lens, "MaxFarBlurAmount");
    };
    // Half of the blur in a second, all of it in two; gone in a sixth of a second.
    CHECK(look("near", 60, 0) > .99f);
    // Each use of the lens has its key: this one is not of a hit.
    const auto drawn = [&](bool hit, bool focus) {
        const bool old_hit = hit_pictures, old_focus = near_focus;
        hit_pictures = hit, near_focus = focus;
        const float blur = me_hit_picture(w, manager).blur;
        hit_pictures = old_hit, near_focus = old_focus;
        return blur;
    };
    CHECK(drawn(false, true) > .99f && drawn(true, true) > .99f);
    CHECK(drawn(true, false) == 0.f && drawn(false, false) == 0.f);
    CHECK(look("far", 5000, 0) == 0.f);
    w.set_float(manager, "HitEffectMaxFarBlurAmount", 0);
    run(hits[5], .3f);
    CHECK(drawn(true, false) > .99f && drawn(true, true) > .99f);
    CHECK(drawn(false, true) == 0.f && drawn(false, false) == 0.f);
    run(hits[5], 2);
    CHECK(look("near again", 60, 0) > .99f);
    CHECK(look("running", 60, 400) <= 0.f);
}

// The small messages: the scripts of the game call them up and draw them on a canvas that notes each call; ours must put the
// same pictures and letters at the same places. Text and places come from the game, nothing is typed here but a bag's count.
TEST(me_pop_ups_are_drawn_where_the_scripts_draw_them) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *ui = std::getenv("ME_UI_PACK");
    const std::string name = "Edge_Pt1_Bac3";
    if (!data || !plain || !ui || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN with %s and ME_UI_PACK", name.c_str());
        return;
    }
    MeUiPack pack;
    std::string why;
    CHECK(pack.load(ui, &why));
    const auto &letters = *pack.font(MeUiFontRole::SmallBold), &buttons = *pack.font(MeUiFontRole::Buttons);
    Map map(name, data, plain);
    auto& w = *map.world;
    auto& vm = *map.rt.vm;
    MeNativeState session;
    vm.me_state = &session;
    const auto make = [&](const char* type, const char* as, Object* outer = nullptr) {
        auto* cls = map.rt.linker.find_class(type);
        if (!cls) throw std::runtime_error(std::string("no class ") + type);
        return vm.new_object(cls, outer ? outer : w.world_info()->outer, names().make(as));
    };
    const auto whole = [&](Object* o, const char* key, int32_t v) { std::memcpy(o->props + w.prop_of(o, key)->offset, &v, sizeof v); };
    auto *hud = make("TdGame.TdSPHUD", "Pop_Hud"), *controller = make("TdGame.TdPlayerController", "Pop_Controller");
    auto *pawn = make("TdGame.TdPlayerPawn", "Pop_Pawn"), *player = make("Engine.LocalPlayer", "Pop_Player");
    auto *canvas = make("Engine.Canvas", "Pop_Canvas"), *service = make("Tp.TpSystem", "Pop_Service");
    auto* pads = make("Tp.TpUoSystem", "Pop_Pads", service);
    w.set_game_config(map.rt.config);  // where Localize looks
    Object *text_font = make("Engine.MultiFont", "Pop_Text"), *key_font = make("Engine.MultiFont", "Pop_Keys");
    Object *bag = make("Engine.Texture2D", "Pop_Bag"), *check = make("Engine.Texture2D", "Pop_Check");
    for (auto* icon : {bag, check}) whole(icon, "SizeX", 32), whole(icon, "SizeY", 32);
    whole(pawn, "Health", 100);
    whole(pads, "LastInputDeviceConnectedMask", 1);
    CHECK(w.event_parms(service, "SetSystemInterface", [&](Function* fn, uint8_t* args) { std::memcpy(args + fn->own_props[0]->offset, &pads, sizeof pads); }));
    w.set_object(controller, "OnlineSub", service);
    w.set_object(controller, "Player", player);
    w.set_object(controller, "Pawn", pawn);
    w.set_object(controller, "myHUD", hud);
    w.set_object(controller, "WorldInfo", w.world_info());
    w.set_object(hud, "PlayerOwner", controller);
    w.set_object(hud, "WorldInfo", w.world_info());
    w.set_object(hud, "Canvas", canvas);
    w.set_object(hud, "TinyFont", text_font), w.set_object(hud, "ButtonFontPS3", key_font), w.set_object(hud, "ButtonFontXBOX", key_font);
    w.set_object(hud, "BagIcon", bag), w.set_object(hud, "CheckIcon", check);
    w.set_float(canvas, "ClipX", 960), w.set_float(canvas, "ClipY", 544);
    whole(canvas, "SizeX", 960), whole(canvas, "SizeY", 544);

    // The canvas of the PC. Sizes as in 0x00c3e640: the letters of 720 lines, whole pixels, no space of the font before a blank.
    struct Quad { float x, y, w, h; uint32_t color; };
    static std::vector<Quad> drawn;
    static const MeUiPack* on;
    static const MeUiFont *text_rows, *key_rows;
    static Object* keys;
    constexpr float scale = float(double(960.f) * double(.56249994f)) / 720;
    on = &pack, text_rows = &letters, key_rows = &buttons, keys = key_font;
    static const auto run = [](const std::string& text, bool key, const std::function<void(const MeUiGlyph&, float)>& each) {
        const auto& font = key ? *key_rows : *text_rows;
        const auto codes = me_ui_decode_utf8(text);
        float pen = 0;
        for (size_t i = 0; i < codes.size(); ++i) {
            const auto* glyph = on->glyph(font, codes[i]);
            if (!glyph) throw std::runtime_error("no letter for " + text);
            if (each) each(*glyph, pen);
            pen += (glyph->w + (i + 1 < codes.size() && codes[i + 1] != ' ' ? font.kerning : 0)) * scale;
        }
        return pen;
    };
    vm.register_native("Engine.Canvas.SetPos", [](Vm& m, Frame& f, Object* self, uint8_t*) {
        const float x = m.get_float(f), y = m.get_float(f);
        m.finish(f);
        m.world->set_float(self, "CurX", x), m.world->set_float(self, "CurY", y);
    });
    vm.register_native("Engine.Canvas.StrLen", [](Vm& m, Frame& f, Object* self, uint8_t*) {
        const auto text = m.get_str(f);
        float spare[2]{};
        auto* wide = m.get_ref(f, reinterpret_cast<uint8_t*>(&spare[0]));
        auto* tall = m.get_ref(f, reinterpret_cast<uint8_t*>(&spare[1]));
        m.finish(f);
        const bool key = m.world->get_object(self, "Font") == keys;
        const float size[2] = {std::trunc(run(text, key, {})), std::trunc((key ? 35 : 25) * scale)};
        std::memcpy(wide, &size[0], 4), std::memcpy(tall, &size[1], 4);
    });
    vm.register_native("Engine.Canvas.DrawText", [](Vm& m, Frame& f, Object* self, uint8_t*) {
        const auto text = m.get_str(f);
        m.get_bool(f), m.get_float(f), m.get_float(f);
        m.finish(f);
        const float x = m.world->get_float(self, "CurX"), y = m.world->get_float(self, "CurY");
        uint8_t c[4];  // B G R A
        std::memcpy(c, self->props + m.world->prop_of(self, "DrawColor")->offset, 4);
        run(text, m.world->get_object(self, "Font") == keys, [&](const MeUiGlyph& g, float pen) {
            drawn.push_back({x + pen, y + g.vertical_offset * scale, g.w * scale, g.h * scale,
                             uint32_t(c[2]) << 24 | uint32_t(c[1]) << 16 | uint32_t(c[0]) << 8 | c[3]});
        });
    });
    vm.register_native("Engine.Canvas.DrawColorizedTile", [](Vm& m, Frame& f, Object* self, uint8_t*) {
        m.get_object(f);
        const float wide = m.get_float(f), tall = m.get_float(f);
        for (int i = 0; i < 4; ++i) m.get_float(f);
        float c[4];
        m.get_struct(f, c, sizeof c);
        m.finish(f);
        drawn.push_back({m.world->get_float(self, "CurX"), m.world->get_float(self, "CurY"), wide, tall, 0xffffff00u | uint8_t(c[3] * 255)});
    });
    vm.register_native("Engine.Font.GetMaxCharHeight", [](Vm& m, Frame& f, Object*, uint8_t* result) {
        m.finish(f);
        const float tallest = 38;
        if (result) std::memcpy(result, &tallest, 4);
    });
    vm.register_native("Engine.Font.GetScalingFactor", [](Vm& m, Frame& f, Object*, uint8_t* result) {
        const float factor = m.get_float(f) / 720;
        m.finish(f);
        if (result) std::memcpy(result, &factor, 4);
    });
    vm.register_native("Engine.UIRoot.IsConsole", [](Vm& m, Frame& f, Object*, uint8_t* result) {
        m.get_byte(f);
        m.finish(f);
        const uint32_t yes = 1;
        if (result) std::memcpy(result, &yes, 4);
    });

    MeHud ours(map.rt.config, MeHudLanguage::INT);
    ours.set_reticle(MeHudState::Reticle::Off);
    std::vector<MeHudSprite> quads;
    CHECK(ours.draw_textured(pack, quads));
    CHECK(quads.empty());
    float worst = 0;
    int compared = 0;
    const char* keys_of[] = {nullptr, "PopUp1", "PopUp2", "PopUp3", nullptr, "PopUp4"};
    for (int kind = 1; kind <= 5; ++kind) for (const float fade : {1.f, .5f}) for (const float age : {.25f, 1.f, 3.f, 7.5f, 8.1f}) {
        w.set_float(w.world_info(), "TimeSeconds", 100);
        w.set_float(hud, "FadeAmount", fade);
        w.set_bool(controller, "bCinematicMode", kind == 5);
        CHECK(w.event_parms(controller, "CallPopUp", [&](Function* fn, uint8_t* args) {
            const float last = 8;
            for (Property* p : fn->own_props) {
                if (p->pk == PropKind::Byte && !std::strcmp(names().str(p->name).c_str(), "Type")) args[p->offset] = uint8_t(kind);
                if (p->pk == PropKind::Float) std::memcpy(args + p->offset, &last, 4);
            }
        }));
        auto& message = *reinterpret_cast<ScriptArray*>(hud->props + w.prop_of(hud, "PopUpMessage")->offset);
        if (kind == 4) str_set(message, "1/3  (4/30)");
        const auto said = str_get(message);
        if (keys_of[kind]) {
            const auto* section = map.rt.config.section("TdGameUI", "TdPopUps");
            const auto* line = section ? section->find(keys_of[kind]) : nullptr;
            CHECK(line && line->value.find(said) != std::string::npos && !said.empty());
        }
        w.set_float(w.world_info(), "TimeSeconds", 100 + age);
        // Ours first: it takes an old message away, as the script does, and must see it before.
        const uint8_t before = w.get_byte(hud, "PopUpType");
        CHECK_EQ(int(before), kind);
        const auto seen = me_pop_up(w, controller);
        const uint8_t after = w.get_byte(hud, "PopUpType");
        w.set_byte(hud, "PopUpType", before);
        drawn.clear();
        CHECK(w.event_parms(hud, "DrawPopUp", [](Function*, uint8_t*) {}));
        CHECK_EQ(int(after), int(w.get_byte(hud, "PopUpType")));
        CHECK_EQ(seen.shown(), !drawn.empty());
        ours.set_pop_up(seen);
        CHECK(ours.draw_textured(pack, quads));
        if (kind == 1) {  // the arrow has no picture: its name stands before the text, from the place of the message
            CHECK(quads.empty() == !seen.shown());
            if (!quads.empty()) CHECK_NEAR(quads.back().y, drawn.back().y, .01f);
            continue;
        }
        CHECK_EQ(quads.size(), drawn.size());
        for (size_t i = 0; i < std::min(quads.size(), drawn.size()); ++i) {
            const auto &a = quads[i];
            const auto &b = drawn[i];
            for (const float gap : {a.x - b.x, a.y - b.y, a.w - b.w, a.h - b.h}) worst = std::max(worst, std::fabs(gap));
            CHECK_EQ(a.rgba, b.color);
            ++compared;
        }
    }
    for (const auto& [what, times] : w.event_errors()) { std::printf("  script error: %s (%d)\n", what.c_str(), times); CHECK(false); }
    std::printf("  %d pictures and letters, worst %.5f of a pixel\n", compared, worst);
    CHECK(compared > 200);
    CHECK(worst < .01f);
    // Nothing over a pause, a death, or without the display.
    CHECK(w.event_parms(controller, "CallPopUp", [&](Function* fn, uint8_t* args) {
        const float last = 8;
        for (Property* p : fn->own_props) {
            if (p->pk == PropKind::Byte) args[p->offset] = 3;
            if (p->pk == PropKind::Float) std::memcpy(args + p->offset, &last, 4);
        }
    }));
    w.set_float(w.world_info(), "TimeSeconds", w.get_float(w.world_info(), "TimeSeconds") + 2);
    CHECK(me_pop_up(w, controller).shown());
    whole(pawn, "Health", 0);
    CHECK(!me_pop_up(w, controller).shown());
    whole(pawn, "Health", 100);
    w.set_bool(hud, "bShowHUD", false);
    CHECK(!me_pop_up(w, controller).shown());
    w.set_bool(hud, "bShowHUD", true);
    w.set_byte(controller, "bIgnoreButtonInput", 1);
    CHECK(!me_pop_up(w, controller).shown());
}

// screen_effects.flag: the scripts of the display find their effects in the chain and drive them; the picture follows.
TEST(me_slow_time_and_its_flash_reach_the_picture) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string name = "Edge_Pt1_Bac3";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
        return;
    }
    Map map(name, data, plain);
    MeNativeState session;  // the scripts ask the running game
    map.rt.vm->me_state = &session;
    auto& w = *map.world;
    const auto make = [&](const char* type, const char* as, Object* outer = nullptr) {
        return map.rt.vm->new_object(map.rt.linker.find_class(type), outer ? outer : w.world_info()->outer, names().make(as));
    };
    w.set_object(w.world_info(), "Game", make("TdGame.TdSPGame", "Slow_Game"));  // without one the scripts leave the slow time out
    constexpr float step = 1.f / 30;
    for (const bool on : {false, true}) {
        auto* hud = make("TdGame.TdSPHUD", "Slow_Hud");
        auto* manager = make("TdGame.TdHudEffectManager", "Slow_Effects", hud);
        auto* controller = make("TdGame.TdPlayerController", "Slow_Controller");
        auto* pawn = make("TdGame.TdPlayerPawn", "Slow_Pawn");
        auto* player = make("Engine.LocalPlayer", "Slow_Player");
        screen_effects = on;
        me_give_screen_effects(w, *map.rt.vm, player);
        screen_effects = false;
        w.set_object(controller, "Player", player);
        w.set_object(controller, "Pawn", pawn);
        w.set_object(controller, "WorldInfo", w.world_info());
        w.set_object(controller, "myHUD", hud);
        w.set_object(hud, "PlayerOwner", controller);
        w.set_object(hud, "WorldInfo", w.world_info());
        w.set_object(pawn, "WorldInfo", w.world_info());
        w.set_object(hud, "EffectManager", manager);
        CHECK(w.event_parms(manager, "StartUp", [](Function*, uint8_t*) {}));
        for (const auto& [what, times] : w.event_errors()) std::printf("  script error: %s (%d)\n", what.c_str(), times);
        w.set_object(manager, "ThePlayerPawn", pawn);
        w.set_object(manager, "TheHUD", hud);
        const auto seen = [&] {
            MeCameraFade out;
            me_slow_time_picture(w, manager, out);
            return out;
        };
        CHECK(!seen().tints() && seen().charged == 0);
        // The rifle finds its scope in the chain and shows it.
        CHECK(!me_over_picture(w, controller).scope);
        if (auto* type = map.rt.linker.find_class("TdSharedContent.TdWeapon_Sniper_BarretM95")) {
            auto* rifle = map.rt.vm->new_object(type, w.world_info()->outer, names().make("Slow_Rifle"));
            w.set_object(pawn, "Controller", controller);
            w.set_object(rifle, "Instigator", pawn);
            CHECK(w.event_parms(rifle, "InitiateScopeEffect", [](Function*, uint8_t*) {}));
            auto* effect = w.get_object(rifle, "ScopeEffect");
            CHECK(effect);
            std::printf("  scope: the rifle has its effect: %d, shown %d\n", effect != nullptr, me_over_picture(w, controller).scope);
            // TickScopeEffect only draws once the zoom has settled. Use the actual script for both transitions.
            const auto tick_scope = [&] {
                CHECK(w.event_parms(rifle, "TickScopeEffect", [&](Function* fn, uint8_t* args) {
                    std::memcpy(args + fn->find_prop(names().make("DeltaTime"))->offset, &step, sizeof step);
                }));
            };
            w.set_bool(rifle, "bZoomed", true);
            w.set_bool(rifle, "bWasZoomed", true);
            w.set_bool(rifle, "bIsZooming", true);
            tick_scope();
            CHECK(!me_over_picture(w, controller).scope);
            w.set_bool(rifle, "bIsZooming", false);
            tick_scope();
            CHECK(me_over_picture(w, controller).scope);
            w.set_bool(rifle, "bZoomed", false);
            w.set_bool(rifle, "bWasZoomed", false);
            tick_scope();
            CHECK(!me_over_picture(w, controller).scope);
        } else CHECK(false);
        if (!on) {
            CHECK(!w.get_object(w.get_object(manager, "ReactionTimeEffect"), "Effect"));
            CHECK(!w.get_object(manager, "MotionBlur"));
            continue;
        }
        // The flash: up in half a second, half a second at its most, down in half a second.
        CHECK(w.event_parms(manager, "ActivateReactionTimeTeaser", [](Function*, uint8_t*) {}));
        float most = 0, shown = 0, whole = 0;
        constexpr float fine = 1.f / 240;  // a phase ends with a frame: at 30 pictures a second each is up to a frame longer
        for (int i = 0; i < 480; ++i) {
            me_step_hud_effects(w, hud, fine, fine);
            const auto now = seen();
            CHECK(!now.tints());
            most = std::max(most, now.charged);
            shown += now.charged > 0 ? fine : 0, whole += now.charged > .99999f ? fine : 0;
        }
        std::printf("  flash: most %.3f, shown %.2f s, whole %.2f s\n", most, shown, whole);
        CHECK_NEAR(most, 1, 1e-4f);
        CHECK_NEAR(shown, 1.5f, .02f);
        CHECK_NEAR(whole, .5f, .02f);
        CHECK_EQ(seen().charged, 0.f);
        // The slow time: as strong as the time is slow.
        w.set_bool(manager, "bReactionTimeActivated", true);
        for (float speed : {.8f, .3f}) {
            w.set_float(w.world_info(), "TimeDilation", speed);
            me_step_hud_effects(w, hud, step, step);
            CHECK_NEAR(seen().scene[0], 1, 1e-6f);
            CHECK_NEAR(seen().scene[1], 1 + .2f * (1 - speed), 1e-5f);
            CHECK_NEAR(seen().scene[2], 1 + .75f * (1 - speed), 1e-5f);
            CHECK_EQ(seen().charged, 0.f);
        }
        w.set_float(w.world_info(), "TimeDilation", 1);
        w.set_bool(manager, "bReactionTimeActivated", false);
        me_step_hud_effects(w, hud, step, step);
        CHECK(!seen().tints());
        // A scene holds the blur in one direction, with the values of chapter 4, then lets it go.
        CHECK(!me_speed_blur_settings(w, manager).forced);
        CHECK(w.event_parms(manager, "ActivateForcedMotionBlur", [&](Function* fn, uint8_t* args) {
            const float amount = 1, way[3] = {10, 128, 10};
            for (Property* p : fn->own_props) {
                if (p->pk == PropKind::Float) std::memcpy(args + p->offset, &amount, 4);
                if (p->pk == PropKind::Struct) std::memcpy(args + p->offset, way, sizeof way);
            }
        }));
        const auto held = me_speed_blur_settings(w, manager);
        CHECK(held.forced && held.forced_amount == 1 && held.forced_way[0] == 10 && held.forced_way[1] == 128 && held.forced_way[2] == 10);
        CHECK(w.event_parms(manager, "DeActivateForcedMotionBlur", [](Function*, uint8_t*) {}));
        CHECK(!me_speed_blur_settings(w, manager).forced);
        // A long fall: above 2000 units in a second the picture is pulled, half of the way in each second.
        const auto fall = [&](float down, int frames) {
            const Vec3 speed{0, 0, down};
            w.set_vec(pawn, "Velocity", speed);
            for (int i = 0; i < frames; ++i)
                CHECK(w.event_parms(manager, "UpdateUncontrolledFalling", [&](Function* fn, uint8_t* args) {
                    for (Property* p : fn->own_props)
                        if (p->pk == PropKind::Float) { std::memcpy(args + p->offset, &step, 4); break; }
                }));
            return me_over_picture(w, controller).fall;
        };
        const float slow = fall(-1500, 5), half = fall(-2500, 30), full = fall(-2500, 60), after = fall(0, 90);
        std::printf("  fall: slow %.3f, after a second %.3f, after three %.3f, on the ground %.3f\n", slow, half, full, after);
        CHECK_EQ(slow, 0.f);
        CHECK_NEAR(half, .5f, .04f);
        CHECK_NEAR(full, .99f, .01f);
        CHECK(after < .02f);
    }
}

TEST(me_kismet_graphs_for_the_pc_bench) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *wish = std::getenv("ME_KISMET_GRAPHS");
    if (!data || !plain || !wish) {
        amrtest::skip("requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN and ME_KISMET_GRAPHS");
        return;
    }
    std::vector<std::string> words;
    std::istringstream list(wish);
    for (std::string word; std::getline(list, word, ',');) words.push_back(word);
    CHECK(words.size() >= 3);
    const char* maps = std::getenv("ME_KISMET_MAPS");
    Map map(maps ? maps : "Escape_Off-R1_Spt", data, plain);
    std::FILE* out = std::fopen(words[0].c_str(), "w");
    CHECK(out);
    const auto has = [&](const char* word) { return std::find(words.begin() + 3, words.end(), word) != words.end(); };
    Graphs graphs{out, map.rt, *map.world, uint32_t(std::strtoul(words[1].c_str(), nullptr, 10)), !has("flat"), has("start"), has("once"), has("more"), has("chance"), has("scene"), has("sound"), has("linked")};
    graphs.cue = map.rt.vm->new_object(map.rt.linker.find_class("Engine.SoundCue"), map.world->world_info()->outer, names().make("KG_Cue"));
    graphs.actors();
    for (int n = std::atoi(words[2].c_str()); n-- > 0;) graphs.one();
    std::fclose(out);
}

// The last scene of the canals: its director fades the camera of the player to black in 3 of its 10 seconds.
TEST(me_scene_fades_the_camera_of_the_player) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string name = "Stormdrain_Std_Spt";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
        return;
    }
    Map map(name, data, plain);
    auto& w = *map.world;
    auto& k = *w.kismet();
    auto& lk = map.rt.linker;
    Object *track = nullptr, *scene = nullptr;
    for (auto* o : lk.objects())
        if (o && o->props && o->package && o->package->name() == name && o->is_a(lk.find_class("Engine.InterpTrackFade"))) track = o;
    CHECK(track);
    if (!track) return;
    for (auto* o : lk.objects()) {
        if (!o || !o->props || !o->is_a(lk.find_class("Engine.SeqAct_Interp"))) continue;
        const auto links = apt::property(o, "VariableLinks");
        for (int i = 0; i < links.array().num; ++i) {
            const auto vars = links.element(i).field("LinkedVariables");
            for (int j = 0; j < vars.array().num; ++j)
                if (vars.element(j).object() == track->outer->outer) scene = o;
        }
    }
    auto* pc = map.rt.vm->new_object(lk.find_class("TdGame.TdPlayerController"), w.world_info()->outer, names().make("Fade_PC"));
    auto* camera = map.rt.vm->new_object(lk.find_class("Engine.Camera"), w.world_info()->outer, names().make("Fade_Camera"));
    CHECK(scene && pc && camera);
    if (!scene || !pc || !camera) return;
    w.set_object(pc, "PlayerCamera", camera);
    LocalPlayer player(w, *map.rt.vm);
    std::string why;
    (void)player.create(pc, &why);  // no game: only the link to the controller counts here
    w.set_object(pc, "PlayerCamera", camera);
    w.set_local_player(&player);
    CHECK(k.initialize({name}, &why));
    CHECK(player.controller() == pc);
    CHECK_EQ(me_camera_fade(w).amount, 0.f);
    CHECK(k.activate_input(scene, 0));
    const float rate = w.get_float(scene, "PlayRate");
    const auto run = [&](int ticks) {  // thirtieths of a second of the scene
        for (; ticks > 0; --ticks) k.tick(1.f / 30 / rate);
        return me_camera_fade(w);
    };
    CHECK_NEAR(run(45).amount, .5f, .02f);
    const auto black = run(60);
    CHECK_EQ(black.amount, 1.f);
    for (float c : black.color) CHECK_EQ(c, 0.f);
    CHECK_EQ(run(180).amount, 1.f);  // it stays to the end of the scene
    CHECK_EQ(run(30).amount, 0.f);
    CHECK(!w.get_bool(camera, "bEnableFading"));
}

// The last scene of the game: its director track gives the view to the camera of the scene for 65 seconds, then back (0x00e42290,
// 0x00e424a0). No other scene of the level takes the view.
TEST(me_scene_director_holds_the_view_to_the_end_of_the_game) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    const std::string name = "Scraper_Heli_Spt";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_MATERIAL_CAMPAIGN_PLAIN with %s", name.c_str());
        return;
    }
    Map map(name, data, plain);
    auto& w = *map.world;
    auto& k = *w.kismet();
    auto& lk = map.rt.linker;
    auto* pc = map.rt.vm->new_object(lk.find_class("TdGame.TdPlayerController"), w.world_info()->outer, names().make("Scene_PC"));
    auto* camera = map.rt.vm->new_object(lk.find_class("Engine.Camera"), w.world_info()->outer, names().make("Scene_Camera"));
    CHECK(pc && camera);
    if (!pc || !camera) return;
    LocalPlayer player(w, *map.rt.vm);
    std::string why;
    (void)player.create(pc, &why);  // no game: only the link to the controller counts here
    w.set_object(pc, "PlayerCamera", camera);
    w.set_object(camera, "PCOwner", pc);
    w.set_local_player(&player);
    CHECK(k.initialize({name}, &why));
    const auto looks_at = [&] { return apt::property(camera, "ViewTarget").field("Target").object(); };
    CHECK(w.event_parms(pc, "SetViewTarget", [&](Function* fn, uint8_t* args) {
        std::memcpy(args + fn->find_prop(names().make("NewViewTarget"))->offset, &pc, sizeof pc);
    }));
    CHECK(looks_at() == pc);
    if (!director_tracks_off) k.matinee()->directed_player = pc;
    int scenes = 0;
    for (auto* o : lk.objects()) {
        if (!o || !o->props || !o->package || o->package->name() != name || !o->is_a(lk.find_class("Engine.SeqAct_Interp"))) continue;
        Object* clock = nullptr;
        const auto links = apt::property(o, "VariableLinks");
        for (int i = 0; i < links.array().num; ++i)
            for (int j = 0; j < links.element(i).field("LinkedVariables").array().num; ++j)
                if (auto* v = links.element(i).field("LinkedVariables").element(j).object(); v && v->is_a(lk.find_class("Engine.InterpData"))) clock = v;
        bool cut = false;
        const auto groups = apt::property(clock, "InterpGroups");
        for (int i = 0; clock && i < groups.array().num; ++i)
            for (int j = 0; j < apt::property(groups.element(i).object(), "InterpTracks").array().num; ++j)
                cut |= apt::property(apt::property(groups.element(i).object(), "InterpTracks").element(j).object(), "CutTrack").array().num > 0;
        if (!cut) continue;
        ++scenes;
        const float length = w.get_float(clock, "InterpLength");
        CHECK(k.activate_input(o, 0));
        int held = 0, tick = 0;
        for (; tick < 70 * 30; ++tick) {
            k.tick(1.f / 30);
            if (looks_at() != pc) ++held;
            else if (held) break;
            if (held == 1) CHECK(apt::is_a(looks_at(), "CameraActor"));
        }
        std::printf("    %s: %.1f s, the camera has the view for %d ticks, from tick %d\n", names().str(o->name).c_str(), double(length), held, tick - held);
        CHECK_NEAR(length, 65.f, 1.f);
        CHECK(std::abs(held - int(length * 30)) <= 2);
        CHECK(looks_at() == pc);
        // The same scene again from its start, and its level leaves in the middle of it.
        w.set_bool(o, "bRewindOnPlay", true);
        CHECK(k.activate_input(o, 0));
        for (int i = 0; i < 300; ++i) k.tick(1.f / 30);
        CHECK(apt::is_a(looks_at(), "CameraActor"));
        ObjectSet leaves;
        leaves.insert(o);
        k.matinee()->remove_level(leaves);
        CHECK(looks_at() == pc);
    }
    CHECK_EQ(scenes, 1);
}

// Lights, fogs, materials and particles that a scene moves. Each scene of these maps with such a track runs alone, and at three
// moments each actor of the group must hold the value of the curve.
TEST(me_scenes_move_components_materials_and_particles) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const struct { const char* map; int lights, scalars, vectors, particles; } maps[] = {
        {"Subway_Train_Spt", 11, 2, 0, 0}, {"Subway_FanP_Spt", 5, 4, 0, 0}, {"Subway_NxtPlat_Spt", 1, 0, 0, 0}, {"Stormdrain_StdE_Spt", 0, 1, 0, 0},
        {"Factory_Facto_Spt", 0, 0, 2, 0}, {"Scraper_Roof-Mill_Spt", 1, 0, 1, 0}, {"Edge_Pt1_Spt", 0, 0, 0, 12}};
    for (const auto& want : maps) {
        const std::string name = want.map;
        if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
            amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
            return;
        }
        Map map(name, data, plain);
        auto& w = *map.world;
        auto& k = *w.kismet();
        auto& lk = map.rt.linker;
        w.enable_particle_life({});
        MeNativeState state;
        map.rt.vm->me_state = &state;
        std::string why;
        CHECK(k.initialize({name}, &why));
        int lights = 0, scalars = 0, vectors = 0, particles = 0, wrong = 0;
        const auto is = [&](Object* o, const char* cls) { return o && o->is_a(lk.find_class(cls)); };
        const auto parameter = [&](Object* o, const char* list, const char* name_field, const char* value_field, Name wish, size_t size) {
            std::array<float, 4> out{-77.f, 0.f, 0.f, 0.f};
            const auto rows = apt::property(o, list);
            for (int i = 0; i < rows.array().num; ++i)
                if (rows.element(i).field(name_field).as<Name>(PropKind::Name) == wish) std::memcpy(out.data(), rows.element(i).field(value_field).data, size);
            return out;
        };
        std::vector<Object*> scenes;
        for (auto* o : lk.objects())
            if (o && o->props && o->package && o->package->name() == name && is(o, "Engine.SeqAct_Interp")) scenes.push_back(o);
        for (auto* scene : scenes) {
            struct Moved { Object *track, *actor; };
            std::vector<Moved> moved;
            Object* clock = nullptr;
            const auto links = apt::property(scene, "VariableLinks");
            for (int i = 0; i < links.array().num; ++i)
                for (int j = 0; j < links.element(i).field("LinkedVariables").array().num; ++j)
                    if (auto* o = links.element(i).field("LinkedVariables").element(j).object(); is(o, "Engine.InterpData")) clock = o;
            const auto groups = apt::property(clock, "InterpGroups");
            const auto actors = me_group_actors(scene);
            for (int i = 0; clock && i < groups.array().num; ++i) {
                auto* group = groups.element(i).object();
                std::string key = names().str(apt::property(group, "GroupName").as<Name>(PropKind::Name));
                for (char& c : key) c = char(std::tolower(c));
                const auto found = actors.find(key);
                const auto tracks = apt::property(group, "InterpTracks");
                for (int j = 0; found != actors.end() && j < tracks.array().num; ++j) {
                    auto* track = tracks.element(j).object();
                    const bool light = is(track, "Engine.InterpTrackFloatProp") && names().str(w.get_name(track, "PropertyName")).find("Component0.") != std::string::npos;
                    if (light || is(track, "Engine.InterpTrackColorProp") || is(track, "Engine.InterpTrackFloatMaterialParam") ||
                        is(track, "Engine.InterpTrackVectorMaterialParam") || is(track, "Engine.InterpTrackFloatParticleParam"))
                        for (auto* actor : found->second) if (actor->path().rfind(name, 0) == 0) moved.push_back({track, actor});
                }
            }
            if (moved.empty()) continue;
            w.set_bool(scene, "bLooping", false);
            CHECK(k.activate_input(scene, 0));
            const float length = w.get_float(clock, "InterpLength"), rate = w.get_float(scene, "PlayRate");
            for (int part = 0; part < 3; ++part) {
                for (int step = 0; step < 20; ++step) k.tick(length * .33f / 20 / rate);
                const float at = w.get_float(scene, "Position");
                for (const auto& m : moved) {
                    const auto& scene_eval = *k.matinee();
                    if (is(m.track, "Engine.InterpTrackFloatProp") || is(m.track, "Engine.InterpTrackColorProp")) {
                        const std::string property = names().str(w.get_name(m.track, "PropertyName"));
                        const std::string field = property.substr(property.find('.') + 1);
                        auto* component = w.get_object(m.actor, is(m.actor, "Engine.HeightFog") ? "Component" : "LightComponent");
                        CHECK(component);
                        if (!component) continue;
                        if (is(m.track, "Engine.InterpTrackFloatProp")) {
                            wrong += w.get_float(component, field.c_str()) != scene_eval.eval_float_curve(m.track, "FloatTrack", at);
                        } else {
                            const Vec3 v = scene_eval.eval_vector_curve(m.track, "VectorTrack", at);
                            const auto color = apt::property(component, field.c_str());
                            wrong += color.field("R").as<uint8_t>(PropKind::Byte) != me_colour_byte(v.x) || color.field("G").as<uint8_t>(PropKind::Byte) != me_colour_byte(v.y) ||
                                     color.field("B").as<uint8_t>(PropKind::Byte) != me_colour_byte(v.z);
                        }
                        lights += part == 0;
                    } else if (is(m.track, "Engine.InterpTrackFloatParticleParam")) {
                        const auto got = parameter(w.get_object(m.actor, "ParticleSystemComponent"), "InstanceParameters", "Name", "Scalar", w.get_name(m.track, "ParamName"), 4);
                        wrong += got[0] != scene_eval.eval_float_curve(m.track, "FloatTrack", at);
                        particles += part == 0;
                    } else {
                        const bool scalar = is(m.track, "Engine.InterpTrackFloatMaterialParam");
                        const auto got = parameter(w.get_object(m.actor, "MatInst"), scalar ? "ScalarParameterValues" : "VectorParameterValues", "ParameterName", "ParameterValue",
                                                   w.get_name(m.track, "ParamName"), scalar ? 4 : 16);
                        const Vec3 v = scalar ? Vec3{scene_eval.eval_float_curve(m.track, "FloatTrack", at)} : scene_eval.eval_vector_curve(m.track, "VectorTrack", at);
                        wrong += got[0] != v.x || (!scalar && (got[1] != v.y || got[2] != v.z || got[3] != 1.f));
                        (scalar ? scalars : vectors) += part == 0;
                    }
                }
            }
        }
        std::printf("    %s: %d lights, %d scalars, %d vectors, %d particles, %d wrong\n", name.c_str(), lights, scalars, vectors, particles, wrong);
        CHECK_EQ(wrong, 0);
        CHECK(lights >= want.lights && scalars >= want.scalars && vectors >= want.vectors && particles >= want.particles);
    }
}

// What the renderer gets of the lamps that a scene switches, moves or fades, against the actors read by name.
TEST(me_scene_lamps_follow_their_scenes) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const struct { const char* map; bool fades, moves; } maps[] = {
        {"Subway_Train_Spt", true, true}, {"Subway_FanP_Spt", true, false}, {"Stormdrain_boss_Slc_spt", false, false},
        {"Boat_Deck_Spt", true, false}, {"Scraper_Heli_Spt", true, false}};  // the flash of a barrel, the helicopter on the roof
    for (const auto& want : maps) {
        const std::string name = want.map;
        if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
            amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
            return;
        }
        Map map(name, data, plain);
        auto& w = *map.world;
        auto& k = *w.kismet();
        auto& lk = map.rt.linker;
        MeNativeState state;
        map.rt.vm->me_state = &state;
        std::string why;
        CHECK(k.initialize({name}, &why));
        std::vector<Object*> actors, scenes;
        for (auto* a : w.actors())
            if (a->is_a(lk.find_class("Engine.PointLightMovable")) || a->is_a(lk.find_class("Engine.SpotLightMovable"))) actors.push_back(a);
        for (auto* o : lk.objects())
            if (o && o->props && o->package && o->package->name() == name && o->is_a(lk.find_class("Engine.SeqAct_Interp"))) scenes.push_back(o);
        CHECK(!actors.empty());
        int wrong = 0;
        size_t most = 0;
        std::map<Object*, std::set<float>> strengths, places;
        const auto look = [&] {
            state.scene_lamps.update(w);
            const auto& live = state.scene_lamps.live();
            size_t next = 0;
            for (auto* a : actors) {
                auto* c = w.get_object(a, "LightComponent");
                const float brightness = w.get_float(c, "Brightness"), radius = w.get_float(c, "Radius");
                const auto colour = apt::property(c, "LightColor");
                const uint8_t rgb[] = {colour.field("R").as<uint8_t>(PropKind::Byte), colour.field("G").as<uint8_t>(PropKind::Byte),
                                       colour.field("B").as<uint8_t>(PropKind::Byte)};
                if (!w.get_bool(c, "bEnabled") || brightness <= 0 || radius <= 0 || !(rgb[0] | rgb[1] | rgb[2])) continue;
                if (next == live.size()) { ++wrong; continue; }
                const auto& l = live[next++];
                const Vec3 at = w.get_vec(a, "Location");
                wrong += l.origin.x != at.x || l.origin.y != at.y || l.origin.z != at.z || l.radius != radius ||
                         l.falloff != w.get_float(c, "FalloffExponent");
                for (int i = 0; i < 3; ++i) {
                    const float want = std::pow(rgb[i] / 255.f, 2.2f) * brightness;
                    wrong += std::abs(l.color[size_t(i)] - want) > 1e-5f * want;
                }
                const bool spot = a->is_a(lk.find_class("Engine.SpotLightMovable"));
                wrong += spot != (l.kind == me::PlacedLight::Kind::Spot) || !l.channels;
                if (spot) wrong += std::abs(l.outer - std::cos(std::min(w.get_float(c, "OuterConeAngle"), 89.f) * 3.14159265f / 180)) > 1e-6f;
                strengths[a].insert(brightness);
                places[a].insert(at.x + at.y + at.z);
            }
            wrong += next != live.size();
            most = std::max(most, live.size());
        };
        look();
        // An explosion is switched on by its script, then its scene makes it grow.
        for (auto* o : lk.objects())
            if (o && o->props && o->package && o->package->name() == name && o->is_a(lk.find_class("Engine.SeqAct_Toggle"))) k.activate_input(o, 0);
        k.tick(1.f / 30);
        look();
        for (auto* scene : scenes) {
            w.set_bool(scene, "bLooping", false);
            CHECK(k.activate_input(scene, 0));
            for (int step = 0; step < 60; ++step) {
                k.tick(1.f / 30);
                look();
            }
        }
        const auto changed = [](const auto& seen) {
            return std::count_if(seen.begin(), seen.end(), [](const auto& s) { return s.second.size() > 1; });
        };
        std::printf("    %s: %zu placed, %zu on at once, %td change strength, %td move, %d wrong\n", name.c_str(), actors.size(),
                    most, changed(strengths), changed(places), wrong);
        CHECK_EQ(wrong, 0);
        CHECK_EQ(state.scene_lamps.placed(), actors.size());
        CHECK(most > 0);
        CHECK(!want.fades || changed(strengths) > 0);
        CHECK(!want.moves || changed(places) > 0);
        map.rt.vm->me_state = nullptr;
    }
}

// 0x00e4f380 gives a place in the scene to each actor of a group, not to the first alone.
TEST(me_scene_moves_every_actor_of_a_group) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    for (const std::string name : {"Subway_Stat-Plat_Spt", "Factory_Facto_Spt", "Scraper_Roof-Mill_Spt", "Subway_FanP_Spt"}) {
        if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
            amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
            return;
        }
        Map map(name, data, plain);
        auto& w = *map.world;
        auto& lk = map.rt.linker;
        std::string why;
        CHECK(w.kismet()->initialize({name}, &why));
        int groups = 0, still = 0;
        std::vector<Object*> scenes;
        for (auto* o : lk.objects())
            if (o && o->props && o->is_a(lk.find_class("Engine.SeqAct_Interp")) && o->path().rfind(name, 0) == 0) scenes.push_back(o);
        for (auto* scene : scenes)
            for (const auto& [key, actors] : me_group_actors(scene)) {
                if (actors.size() < 2) continue;
                bool movers = true;
                for (auto* a : actors) movers &= a->is_a(lk.find_class("Engine.InterpActor"));
                if (!movers) continue;
                std::vector<std::pair<Vec3, Rot3>> before;
                std::vector<bool> moved(actors.size());
                for (auto* a : actors) before.push_back({w.get_vec(a, "Location"), w.get_rot(a, "Rotation")});
                w.kismet()->activate_input(scene, 0);
                for (int i = 0; i < 30; ++i) {
                    w.kismet()->tick(1.f / 30);
                    for (size_t a = 0; a < actors.size(); ++a) {
                        const Vec3 at = w.get_vec(actors[a], "Location");
                        const Rot3 turn = w.get_rot(actors[a], "Rotation");
                        moved[a] = moved[a] || std::memcmp(&at, &before[a].first, sizeof at) || std::memcmp(&turn, &before[a].second, sizeof turn);
                    }
                }
                w.kismet()->activate_input(scene, 2);
                w.kismet()->tick(1.f / 30);
                ++groups;
                for (size_t a = 1; a < actors.size(); ++a) still += moved[a] != moved[0];
            }
        std::printf("    %s: %d groups of several movers, %d actors stay behind\n", name.c_str(), groups, still);
        CHECK(groups > 0);
        CHECK_EQ(still, 0);
    }
}

// A toggle track (0x00e418b0) of a real door that breaks: the sparks are four emitters of one group, and all start.
TEST(me_scene_switches_every_emitter_of_a_group) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string name = "Edge_Pt2_Spt";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
        return;
    }
    Map map(name, data, plain);
    auto& w = *map.world;
    auto& lk = map.rt.linker;
    w.enable_particle_life({});
    MeNativeState state;
    map.rt.vm->me_state = &state;
    std::string why;
    CHECK(w.kismet()->initialize({name}, &why));
    std::vector<Object*> scenes;
    for (auto* o : lk.objects())
        if (o && o->props && o->is_a(lk.find_class("Engine.SeqAct_Interp")) && o->path().rfind(name, 0) == 0) scenes.push_back(o);
    int groups = 0;
    for (auto* scene : scenes) {
        const auto cast = me_group_actors(scene);
        const auto sparks = cast.find("sparks");
        if (sparks == cast.end() || sparks->second.size() != 4) continue;
        const auto running = [&] {
            int n = 0;
            for (auto* a : sparks->second) n += w.get_bool(w.get_object(a, "ParticleSystemComponent"), "bIsActive");
            return n;
        };
        const int before = running();
        CHECK(w.kismet()->activate_input(scene, 0));
        for (int i = 0; i < 6; ++i) w.kismet()->tick(1.f / 30);
        std::printf("    %s: %d emitters run before, %d after\n", scene->path().c_str(), before, running());
        CHECK_EQ(running(), 4);
        ++groups;
    }
    CHECK(groups > 0);
}

// 0x00e26e70: the plain factory action puts what it made in `Spawned`. The two trains of chapter 6 play their sound from that emitter.
TEST(me_kismet_a_plain_factory_names_what_it_made) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string name = "Factory_Pursu_Spt";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
        return;
    }
    Map map(name, data, plain);
    auto& w = *map.world;
    auto& lk = map.rt.linker;
    w.enable_particle_life({});
    MeNativeState state;
    map.rt.vm->me_state = &state;
    std::string why;
    CHECK(w.kismet()->initialize({name}, &why));
    std::vector<Object*> actions;
    for (auto* o : lk.objects())
        if (o && o->props && o->cls == lk.find_class("Engine.SeqAct_ActorFactory") && o->path().rfind(name, 0) == 0 &&
            !w.kismet()->variables_matching(o, nullptr, "Spawned").empty()) actions.push_back(o);
    CHECK_EQ(actions.size(), size_t(2));
    for (auto* action : actions) CHECK(w.kismet()->activate_input(action, 0));
    for (int i = 0; i < 20; ++i) w.kismet()->tick(1.f / 30);  // SpawnDelay is half a second
    const auto* emitter = lk.find_class("Engine.Emitter");
    for (auto* action : actions) {
        auto* made = w.get_object(w.kismet()->variables_matching(action, nullptr, "Spawned").front(), "ObjValue");
        std::printf("    %s made %s\n", action->path().c_str(), made ? made->path().c_str() : "nothing");
        CHECK(made && w.is_live(made) && made->is_a(emitter));
    }
}

// WorldInfo.ControllerList and PawnList of the PC take each newcomer in front (0x00b83040, 0x00b85420) and its loops walk
// them from there (0x00eef040, 0x00eef2d0), so the newest guard near enough answers for a voice.
TEST(me_the_newest_controller_comes_first) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string name = "Stormdrain_Std_Spt";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
        return;
    }
    Map map(name, data, plain);
    auto& w = *map.world;
    auto& lk = map.rt.linker;
    std::vector<Object*> minds, bodies;
    std::string why;
    for (int i = 0; i < 3; ++i) {
        bodies.push_back(w.spawn(lk.find_class("TdGame.TdPawn"), nullptr, {}, {100.f * i, 0, 0}, {}, nullptr, &why));
        minds.push_back(w.spawn(lk.find_class("TdGame.TdAIController"), nullptr, {}, {}, {}, nullptr, &why));
        CHECK(bodies.back() && minds.back());
        if (!bodies.back() || !minds.back()) {
            std::printf("    %s\n", why.c_str());
            return;
        }
        w.set_object(minds.back(), "Pawn", bodies.back());
    }
    const std::vector<Object*> newest(minds.rbegin(), minds.rend()), pawns(bodies.rbegin(), bodies.rend());
    CHECK(w.controller_list() == newest);
    CHECK(w.pawn_list() == pawns);
    auto* manager = w.spawn(lk.find_class("TdGame.TdAIVoiceOverManager"), nullptr, {}, {}, {}, nullptr, &why);
    CHECK(manager);
    if (!manager) return;
    w.set_float(manager, "FriendsNearDistance", 1000.f);
    const auto friend_of = [&] {
        Object* found = nullptr;
        CHECK(w.event_parms(manager, "FindFriendWithVoice", [&](Function* fn, uint8_t* p) {
            std::memcpy(p + fn->find_prop(names().make("Bot"))->offset, &bodies[0], sizeof(Object*));
        }, [&](Function* fn, const uint8_t* p) {
            std::memcpy(&found, p + fn->find_prop(names().make("ReturnValue"))->offset, sizeof found);
        }));
        return found;
    };
    CHECK(friend_of() == bodies[2]);
    w.set_vec(bodies[2], "Location", {5000.f, 0, 0});  // too far: the one before
    CHECK(friend_of() == bodies[1]);
    w.destroy(minds[1]);
    CHECK(w.controller_list() == std::vector<Object*>({minds[2], minds[0]}));
    CHECK(friend_of() == bodies[0]);
}

// The real sequences of a map for the same program. ME_KISMET_REAL=OUT, ME_KISMET_MAPS=the map.
TEST(me_kismet_real_maps_for_the_pc_bench) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *file = std::getenv("ME_KISMET_REAL"), *name = std::getenv("ME_KISMET_MAPS");
    if (!data || !plain || !file || !name) {
        amrtest::skip("requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN, ME_KISMET_MAPS and ME_KISMET_REAL");
        return;
    }
    Map map(name, data, plain);
    std::vector<Object*> roots;
    auto* sequence = map.rt.linker.find_class("Engine.Sequence");
    for (auto* o : map.rt.linker.objects())
        if (o && o->props && o->package && o->package->name() == name && o->is_a(sequence) && !map.world->get_object(o, "ParentSequence")) roots.push_back(o);
    std::FILE* out = std::fopen(file, "w");
    CHECK(out && !roots.empty());
    Graphs graphs{out, map.rt, *map.world, 1, true, false, false, false, false, false, false};
    for (auto* root : roots) graphs.real(root);
    std::fclose(out);
}

// Radial damage around random places of a map, for tools/kismet_bench/radial.py. ME_RADIAL=OUT,SEED,COUNT.
// The file has every live actor with a shape that is not world geometry: its place, its box, whether it collides.
TEST(me_radial_damage_for_the_pc_bench) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *wish = std::getenv("ME_RADIAL");
    if (!data || !plain || !wish) {
        amrtest::skip("requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN and ME_RADIAL");
        return;
    }
    char path[512];
    unsigned seed = 0;
    int count = 0;
    CHECK(std::sscanf(wish, "%511[^,],%u,%d", path, &seed, &count) == 3);
    const char* maps = std::getenv("ME_KISMET_MAPS");
    Map map(maps ? maps : "Escape_Off-R1_Spt", data, plain);
    World& w = *map.world;
    std::FILE* out = std::fopen(path, "w");
    CHECK(out);
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto row = [&](const Vec3& v) { std::fprintf(out, "\t%u\t%u\t%u", bits(v.x), bits(v.y), bits(v.z)); };
    std::map<const Object*, int> number;
    std::vector<Object*> pool;
    for (auto* o : overlapping_actors(w, w.world_info(), nullptr, 1.e9f, nullptr, false)) {
        const auto shape = actor_shape(w, o);
        number[o] = int(pool.size());
        pool.push_back(o);
        std::fprintf(out, "actor\t%zu", pool.size() - 1);
        row(w.get_vec(o, "Location"));
        row(shape.location);
        row(shape.half_extent);
        std::fprintf(out, "\n");
    }
    CHECK(pool.size() >= 10);
    auto* centre = map.rt.vm->new_object(map.rt.linker.find_class("Engine.Trigger"), w.world_info()->outer, names().make("RadialCentre"));
    const auto place = apt::property(centre, "Location");
    size_t hurt = 0;
    for (int n = 0; n < count; ++n) {
        // Every fifth centre is an actor of the map itself, which must not be hurt.
        Object* self = dice(5) ? centre : pool[dice(uint32_t(pool.size()))];
        Vec3 at = w.get_vec(self == centre ? pool[dice(uint32_t(pool.size()))] : self, "Location");
        if (self == centre && dice(6)) at = {at.x + float(dice(1200)) - 600.f, at.y + float(dice(1200)) - 600.f, at.z + float(dice(600)) - 300.f};
        if (self == centre) std::memcpy(const_cast<uint8_t*>(place.data), &at, sizeof at);
        const float radius = float(32 << dice(7)) + float(dice(100)) / 8.f, amount = float(dice(800)) / 4.f, push = float(dice(4)) * 333.25f;
        const bool falloff = dice(3) == 0;
        std::fprintf(out, "case\t%d", self == centre ? -1 : number[self]);
        row(at);
        std::fprintf(out, "\t%u\t%u\t%u\t%d\n", bits(radius), bits(amount), bits(push), int(falloff));
        for (const auto& hit : radial_hits(w, self, radius, amount, push, falloff)) {
            std::fprintf(out, "hit\t%d\t%d", number.at(hit.actor), hit.damage);
            row(hit.momentum);
            std::fprintf(out, "\n");
            ++hurt;
        }
    }
    std::fclose(out);
    CHECK(hurt > 0);
}

// The action itself: an event of a level hurts the actors around the linked target, and their scripts get the call.
TEST(me_radial_damage_reaches_the_actors) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
        return;
    }
    Map map("Escape_Off-R1_Spt", data, plain);
    World& w = *map.world;
    std::FILE* none = std::tmpfile();
    Graphs graph{none, map.rt, w, 1, false, false, false, false, false};
    const int seq = graph.add("Engine.Sequence", -1), event = graph.add("Engine.SeqEvent_RemoteEvent", seq),
              action = graph.add("Engine.SeqAct_CauseDamageRadial", seq), target = graph.add("Engine.SeqVar_Object", seq);
    const auto o = [&](int i) { return graph.ops[size_t(i)].o; };
    auto* centre = map.rt.vm->new_object(map.rt.linker.find_class("Engine.Trigger"), w.world_info()->outer, names().make("RadialCentre"));
    const auto near = overlapping_actors(w, w.world_info(), nullptr, 1.e9f, nullptr, false);
    CHECK(!near.empty());
    const Vec3 at = w.get_vec(near.front(), "Location");
    std::memcpy(const_cast<uint8_t*>(apt::property(centre, "Location").data), &at, sizeof at);
    w.set_object(o(target), "ObjValue", centre);
    w.set_bool(o(event), "bEnabled", true);
    w.set_bool(o(seq), "bEnabled", true);
    w.set_float(o(action), "DamageRadius", 256.f);
    w.set_float(o(action), "DamageAmount", 50.f);
    graph.resize(apt::property(o(event), "OutputLinks"), 1);
    const auto to = graph.resize(apt::property(o(event), "OutputLinks").element(0).field("Links"), 1).element(0);
    graph.put(to.field("LinkedOp"), o(action));
    const auto links = graph.resize(apt::property(o(action), "VariableLinks"), 1);
    graph.text(links.element(0).field("LinkDesc"), "Target");
    graph.put(graph.resize(links.element(0).field("LinkedVariables"), 1).element(0), o(target));
    Kismet k(map.rt.linker, *map.rt.vm, w);
    k.register_natives();
    k.set_trace(true);
    std::string why;
    CHECK(k.adopt_sequence(o(seq), &why));
    const size_t expected = radial_hits(w, centre, 256.f, 50.f, 0.f, false).size();
    CHECK(expected > 0);
    k.activate_event(o(event), nullptr, nullptr);
    k.tick(1.f / 30.f);
    size_t hurt = 0;
    for (const auto& [frame, text] : k.trace_lines()) {
        (void)frame;
        hurt += text.find(" radial damage 50 ") != std::string::npos;
    }
    CHECK(hurt == expected);
    std::fclose(none);
}

// 0x00e18890, 0x00e187d0: the number of the action itself goes into the target, that of a linked variable before it.
TEST(me_set_int_and_float_fill_their_targets) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
        return;
    }
    Map map("Escape_Off-R1_Spt", data, plain);
    World& w = *map.world;
    std::FILE* none = std::tmpfile();
    Graphs graph{none, map.rt, w, 1, false, false, false, false, false};
    const int seq = graph.add("Engine.Sequence", -1), whole = graph.add("Engine.SeqAct_SetInt", seq), linked = graph.add("Engine.SeqAct_SetInt", seq), real = graph.add("Engine.SeqAct_SetFloat", seq),
              song = graph.add("Engine.SeqVar_Int", seq), other = graph.add("Engine.SeqVar_Int", seq), speed = graph.add("Engine.SeqVar_Float", seq);
    const auto o = [&](int i) { return graph.ops[size_t(i)].o; };
    w.set_bool(o(seq), "bEnabled", true);
    for (int op : {whole, linked, real}) graph.resize(graph.at(o(op), "InputLinks"), 1);
    graph.put(graph.at(o(whole), "Value"), int32_t(10));
    graph.put(graph.at(o(linked), "Value"), int32_t(10));
    graph.put(graph.at(o(real), "Value"), .75f);
    graph.put(graph.at(o(other), "IntValue"), int32_t(4));
    graph.name_link(o(whole), "Value", {});
    graph.name_link(o(whole), "Target", {o(song)});
    graph.name_link(o(linked), "Value", {o(other)});
    graph.name_link(o(linked), "Target", {o(song)});
    graph.name_link(o(real), "Target", {o(speed)});
    for (const auto& link : {graph.at(o(whole), "VariableLinks").element(1), graph.at(o(linked), "VariableLinks").element(1), graph.at(o(real), "VariableLinks").element(0)}) {
        const auto writes = link.field("bWriteable");  // as in the packages
        bool_set(writes.property, const_cast<uint8_t*>(writes.data), true);
    }
    Kismet k(map.rt.linker, *map.rt.vm, w);
    k.register_natives();
    std::string why;
    CHECK(k.adopt_sequence(o(seq), &why));
    const auto run = [&](int op) {
        k.activate_input(o(op), 0);
        k.tick(1.f / 30.f);
    };
    run(whole), run(real);
    CHECK_EQ(graph.at(o(song), "IntValue").as<int32_t>(PropKind::Int), 10);
    CHECK_EQ(w.get_float(o(speed), "FloatValue"), .75f);
    run(linked);
    CHECK_EQ(graph.at(o(song), "IntValue").as<int32_t>(PropKind::Int), 4);
    std::fclose(none);
}

// The order of the actions of real maps, to compare two builds: each event alone, then all of them in one tick.
// ME_KISMET_ORDER names the folder that receives one file for each map of ME_KISMET_MAPS.
TEST(me_kismet_order_of_real_maps) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *folder = std::getenv("ME_KISMET_ORDER"),
               *maps = std::getenv("ME_KISMET_MAPS");
    if (!data || !plain || !folder || !maps) {
        amrtest::skip("requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN, ME_KISMET_MAPS and ME_KISMET_ORDER");
        return;
    }
    std::istringstream list(maps);
    for (std::string name; std::getline(list, name, ',');) {
        Map map(name, data, plain);
        auto& k = *map.world->kismet();
        std::string why;
        if (!k.initialize({name}, &why)) {
            std::printf("    %s: %s\n", name.c_str(), why.c_str());
            continue;
        }
        std::FILE* out = std::fopen((std::string(folder) + "/" + name + ".txt").c_str(), "w");
        CHECK(out);
        std::vector<Object*> events;
        for (auto* o : map.rt.linker.objects())
            if (o && o->props && o->package && o->package->name() == name && o->is_a(map.rt.linker.find_class("Engine.SequenceEvent"))) events.push_back(o);
        k.set_trace(true);
        auto& lines = const_cast<std::vector<std::pair<int, std::string>>&>(k.trace_lines());
        double spent = 0;
        int steps = 0;
        const auto play = [&](const std::string& what, int ticks) {
            for (int tick = 0; tick < ticks; ++tick) {
                const auto began = std::chrono::steady_clock::now();
                k.tick(1.f / 30.f);
                spent += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - began).count();
                ++steps;
                for (const auto& [frame, text] : lines) {
                    (void)frame;
                    if (const auto at = text.find(" activate "); at != std::string::npos)
                        std::fprintf(out, "%s\t%d\t%s\n", what.c_str(), tick, text.c_str() + at + 10);
                }
                lines.clear();
            }
        };
        for (size_t i = 0; i < events.size(); ++i) {
            core_natives_seed(uint32_t(i) + 1);  // the draws of one event do not move those of the next
            k.activate_event(events[i], nullptr, nullptr);
            play(std::to_string(i) + " " + names().str(events[i]->cls->name), 45);
        }
        core_natives_seed(1);
        for (auto* event : events) k.activate_event(event, nullptr, nullptr);
        play("all", 90);
        std::fclose(out);
        std::printf("    %s %zu events, %.2f us for each tick\n", name.c_str(), events.size(), spent / std::max(steps, 1));
    }
}

namespace {

std::string words(const apt::Value& v) { return v.data ? str_get(*reinterpret_cast<const ScriptArray*>(v.data)) : std::string(); }

// The sounds of the levels, as silent ones of the given length in seconds.
AudioRuntime* silent_audio(Map& map, const std::string& folder, const std::function<float(Object*)>& seconds,
                           bool threaded = false) {
    std::vector<AudioAsset> waves;
    std::vector<uint8_t> bytes;
    for (auto* o : map.rt.linker.objects()) {
        if (!o || !o->cls || !o->props || names().str(o->cls->name) != "SoundNodeWave" || o->path().find("Default__") != std::string::npos) continue;
        const uint32_t blocks = uint32_t(seconds(o) * 24000.f / 512.f) + 1;
        const std::string pkg = o->package->name(), full = o->path();
        waves.push_back({pkg, full.rfind(pkg + ".", 0) == 0 ? full.substr(pkg.size() + 1) : full, "ima", {}, "music", 24000, 1, blocks * 512, blocks * 260});
        waves.back().offset = uint32_t(bytes.size());
        bytes.resize(bytes.size() + blocks * 260);
    }
    if (!audio_write_bank(folder + "/audio.vap", waves, {}, bytes)) return nullptr;
    const auto saved = audio_options();
    AudioRuntimeOptions options;
    options.asset_dir = folder;
    options.trace = options.level_trace = !threaded;
    options.threaded = threaded;
    audio_set_options(options);
    register_audio_natives(*map.rt.vm, *map.world);
    audio_set_options(saved);
    return audio_instance(*map.rt.vm);
}

// The gain that the mix gives to each sound that plays in this tick, by its instance.
std::map<uint32_t, std::pair<std::string, float>> playing_now(const AudioRuntime& audio) {
    std::map<uint32_t, std::pair<std::string, float>> out;
    for (const auto& line : audio.trace_lines()) {
        const auto id = line.find(" id="), asset = line.find(" asset="), at = line.find(" instance=");
        if (line.rfind("level voice ", 0) || id == line.npos || asset == line.npos || at == line.npos) continue;
        const auto name = line.substr(asset + 7, line.find(' ', asset + 7) - asset - 7);
        out[uint32_t(std::atoi(line.c_str() + id + 4))] = {name, std::strtof(line.c_str() + at + 10, nullptr)};
    }
    return out;
}

}  // namespace

// Random music of two actions for tools/kismet_bench/music.py: every order that they get, and after each tick the volume of
// every track. ME_MUSIC=OUT,SEED,TICKS asks for the file. The sounds are silent ones, some short and some endless.
TEST(me_music_tracks_for_the_pc_bench) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *wish = std::getenv("ME_MUSIC");
    if (!data || !plain || !wish) {
        amrtest::skip("requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN and ME_MUSIC");
        return;
    }
    char path[512];
    unsigned seed = 0;
    int ticks = 0;
    CHECK(std::sscanf(wish, "%511[^,],%u,%d", path, &seed, &ticks) == 3);
    std::FILE* out = std::fopen(path, "w");
    CHECK(out);
    Map map("Edge_SB02_Mus,Edge_SL01_Mus", data, plain);
    auto& lk = map.rt.linker;
    World& w = *map.world;
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    amrtest::TempDir dir("me-music-XXXXXX");
    size_t made = 0;
    auto* audio = silent_audio(map, dir.path, [&](Object*) { return made++ % 2 ? .6f + float(dice(120)) / 46.f : 128.f; });
    CHECK(audio && audio->ready());
    std::string why;
    CHECK(w.kismet()->initialize({"Edge_SB02_Mus", "Edge_SL01_Mus"}, &why));

    std::FILE* none = std::tmpfile();
    Graphs graph{none, map.rt, w, 1, false, false, false, false, false};
    struct Action {
        Object *op, *bank, *type, *duration, *level;
    };
    std::vector<Action> actions;
    std::map<const Object*, int> cues;
    std::vector<Object*> cue_list;
    for (auto* o : lk.objects()) {
        if (!o || !o->cls || !o->props || names().str(o->cls->name) != "SeqAct_CrossFadeMusicTracks" || o->path().find("Default__") != std::string::npos) continue;
        Action a{o, nullptr, nullptr, nullptr, nullptr};
        for (auto* b : lk.objects())
            if (b && b->cls && b->props && names().str(b->cls->name) == "SeqVar_MusicTrackBank" && w.get_name(b, "VarName") == w.get_name(o, "TrackBankName")) a.bank = b;
        CHECK(a.bank != nullptr);
        const auto links = graph.at(o, "VariableLinks");
        for (int32_t i = 0; i < links.array().num; ++i) {
            const auto what = words(links.element(i).field("LinkDesc"));
            const bool text = what == "TrackTypeToFadeTo", time = what == "AdjustVolumeDuration";
            if (!text && !time && what != "AdjustVolumeLevel") continue;
            auto* v = map.rt.vm->new_object(lk.find_class(text ? "Engine.SeqVar_String" : "Engine.SeqVar_Float"), o->outer,
                                            names().make("Music" + std::to_string(actions.size()) + "_" + std::to_string(i)));
            graph.put(graph.resize(links.element(i).field("LinkedVariables"), 1).element(0), v);
            (text ? a.type : time ? a.duration : a.level) = v;
        }
        CHECK(a.type && a.duration && a.level);
        actions.push_back(a);
    }
    CHECK_EQ(actions.size(), 2u);
    const auto tracks = [&](const Action& a) { return graph.at(a.bank, "MusicTrackBank"); };
    for (const auto& a : actions)
        for (int32_t i = 0; i < tracks(a).array().num; ++i)
            if (auto* cue = tracks(a).element(i).field("TheSoundCue").object(); cues.emplace(cue, int(cue_list.size())).second) cue_list.push_back(cue);
    const auto banks = [&] {  // other fades for the same music, now and then
        static const float time[] = {0.f, 0.f, .2f, .5f, 1.f, 2.f}, level[] = {1.f, 1.f, 1.f, 1.5f, .5f, 0.f};
        for (size_t n = 0; n < actions.size(); ++n)
            for (int32_t i = 0; i < tracks(actions[n]).array().num; ++i) {
                const auto t = tracks(actions[n]).element(i);
                graph.put(t.field("Params").field("FadeInTime"), time[dice(6)]);
                graph.put(t.field("Params").field("FadeInVolumeLevel"), level[dice(6)]);
                graph.put(t.field("Params").field("DelayBetweenOldAndNewTrack"), dice(4) ? 0.f : time[dice(5)]);
                graph.put(t.field("Params").field("FadeOutTime"), time[dice(6)]);
                graph.put(t.field("Params").field("FadeOutVolumeLevel"), dice(4) ? 0.f : level[dice(6)]);
                std::fprintf(out, "track\t%zu\t%s\t%d", n, names().str(t.field("TrackType").as<Name>(PropKind::Name)).c_str(), cues.at(t.field("TheSoundCue").object()));
                for (const char* f : {"FadeInTime", "FadeInVolumeLevel", "DelayBetweenOldAndNewTrack", "FadeOutTime", "FadeOutVolumeLevel"})
                    std::fprintf(out, "\t%u", bits(t.field("Params").field(f).as<float>(PropKind::Float)));
                std::fprintf(out, "\n");
            }
    };
    std::map<uint32_t, int> number;  // the tracks in the order in which they start
    std::set<uint32_t> others;
    audio->set_voice_observer([&](const AudioMixer::Event& e) {
        using Kind = AudioMixer::Event::Kind;
        if (e.kind == Kind::Start && !others.count(e.instance) && number.emplace(e.instance, int(number.size())).second)
            std::fprintf(out, "start\t%d\t%d\n", number[e.instance], cues.at(audio->find_cue(e.cue)));
        if (e.kind == Kind::Finish && e.leaf < 0 && number.count(e.instance)) std::fprintf(out, "end\t%d\n", number[e.instance]);
    });
    size_t heard = 0;
    double now = w.time();
    for (int tick = 0; tick < ticks; ++tick) {
        if (tick % 60 == 0) banks();
        if (dice(50) == 0) {
#ifndef ME_MUSIC_OF_BEFORE
            audio_collect_music(w);
#endif
            std::fprintf(out, "collect\n");
        }
        for (size_t n = 0; n < actions.size(); ++n) {
            const auto& a = actions[n];
            if (dice(12) || w.get_bool(a.op, "bActive")) continue;
            const uint32_t input = dice(5);
            if (input < 3) {
                const auto t = tracks(a).element(int32_t(dice(uint32_t(tracks(a).array().num))));
                const auto type = names().str(t.field("TrackType").as<Name>(PropKind::Name));
                graph.text(graph.at(a.type, "StrValue"), type.c_str());
                std::fprintf(out, "play\t%zu\t%s\n", n, type.c_str());
                CHECK(w.kismet()->activate_input(a.op, 0));
            } else if (input == 3) {
                if (w.get_name(a.op, "CurrTrackType").none()) continue;
                std::fprintf(out, "fade\t%zu\n", n);
                CHECK(w.kismet()->activate_input(a.op, 2));
            } else {
                static const float level[] = {.001f, .3f, 1.f, 0.f, 1.2f}, time[] = {0.f, 0.f, .4f, 1.f};
                const float to = level[dice(5)], during = time[dice(4)];
                w.set_float(a.duration, "FloatValue", during);
                w.set_float(a.level, "FloatValue", to);
                std::fprintf(out, "level\t%zu\t%u\t%u\n", n, bits(during), bits(to));
                CHECK(w.kismet()->activate_input(a.op, 3));
            }
        }
        if (dice(80) == 0) {  // music that no action plays: nothing may touch it
            others.insert(audio->play_director_cue(cue_list[dice(uint32_t(cue_list.size()))], 1.f, 1.f));
        }
        const float dt = float(1 + dice(3)) / 60.f;
        audio->clear_trace();
        now += double(dt);
        w.restore_checkpoint_clock(tick + 2, now);
        w.kismet()->tick(dt);
        std::fprintf(out, "tick\t%u\t%u\n", bits(dt), bits(w.get_float(w.world_info(), "TimeSeconds")));
        audio->tick(dt);
        const auto volume = playing_now(*audio);
        for (const auto& [id, n] : number)
            if (volume.count(id)) std::fprintf(out, "is\t%d\t%u\n", n, bits(volume.at(id).second)), ++heard;
        for (const auto id : others)
            if (volume.count(id)) CHECK_EQ(volume.at(id).second, 1.f);
        for (size_t n = 0; n < actions.size(); ++n)
            std::fprintf(out, "action\t%zu\t%s\t%u\t%d\n", n, names().str(w.get_name(actions[n].op, "CurrTrackType")).c_str(),
                         bits(w.get_float(actions[n].op, "NextTrackToPlayAt")), int(w.get_bool(actions[n].op, "bActive")));
    }
    audio->set_voice_observer({});
    CHECK(heard > 0);
    CHECK_EQ(audio->stats().errors, 0);
    std::fclose(out);
    std::fclose(none);
}

// SeqAct_SetMusicTrack of the title with random banks and tracks for tools/kismet_bench/set_music.py: the bank before, the
// track, the bank after. ME_SET_MUSIC=OUT,SEED,CASES asks for the file; ME_CAMPAIGN_PLAIN holds the maps of the title.
TEST(me_set_music_track_for_the_pc_bench) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *wish = std::getenv("ME_SET_MUSIC");
    if (!data || !plain || !wish) {
        amrtest::skip("requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN and ME_SET_MUSIC");
        return;
    }
    char path[512];
    unsigned seed = 0;
    int cases = 0;
    CHECK(std::sscanf(wish, "%511[^,],%u,%d", path, &seed, &cases) == 3);
    std::FILE* out = std::fopen(path, "w");
    CHECK(out);
    Map map("TdMainMenu,TdMainMenu_Audio0", data, plain);
    auto& lk = map.rt.linker;
    World& w = *map.world;
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    std::string why;
    CHECK(w.kismet()->initialize({"TdMainMenu", "TdMainMenu_Audio0"}, &why));
    Object *op = nullptr, *bank = nullptr, *track = nullptr, *named = nullptr;
    std::vector<Object*> cues{nullptr};
    for (auto* o : lk.objects()) {
        if (!o || !o->cls || !o->props || o->path().find("Default__") != std::string::npos) continue;
        const auto type = names().str(o->cls->name);
        if (type == "SeqAct_SetMusicTrack") op = o;
        if (type == "SeqVar_MusicTrackBank") bank = o;
        if (type == "SeqVar_MusicTrack") track = o;
        if (type == "SeqVar_Named" && names().str(w.get_name(o, "FindVarName")) == "MusicBank") named = o;
        if (type == "SoundCue") cues.push_back(o);
    }
    CHECK(op && bank && track && named && cues.size() > 1);
    std::FILE* none = std::tmpfile();
    Graphs graph{none, map.rt, w, 1, false, false, false, false, false};
    const char* types[] = {"ambientMusic", "combat", "chase", "stealth", "ambientMusic_2"};
    std::map<uint32_t, int> numbers;
    const auto fill = [&](const apt::Value& t) {
        for (const char* f : {"FadeInTime", "FadeInVolumeLevel", "DelayBetweenOldAndNewTrack", "FadeOutTime", "FadeOutVolumeLevel"})
            graph.put(t.field("Params").field(f), float(dice(1000)) / 128.f);
        graph.put(t.field("TrackType"), names().make_split(types[dice(5)]));
        graph.put(t.field("TheSoundCue"), cues[dice(uint32_t(cues.size()))]);
        const auto flag = t.field("bAutoPlay");
        bool_set(flag.property, const_cast<uint8_t*>(flag.data), dice(2));
    };
    const auto print = [&](const apt::Value& t) {
        for (const char* f : {"FadeInTime", "FadeInVolumeLevel", "DelayBetweenOldAndNewTrack", "FadeOutTime", "FadeOutVolumeLevel"})
            std::fprintf(out, "%u,", bits(t.field("Params").field(f).as<float>(PropKind::Float)));
        const auto type = t.field("TrackType").as<Name>(PropKind::Name);
        const auto cue = std::find(cues.begin(), cues.end(), t.field("TheSoundCue").object());
        std::fprintf(out, "%d,%d,%d,%d,", numbers.emplace(type.index, int(numbers.size()) + 1).first->second, type.number, int(cue - cues.begin()),
                     int(t.field("bAutoPlay").flag()));
    };
    const auto tracks = [&] { return graph.at(bank, "MusicTrackBank"); };
    const auto print_bank = [&] {
        for (int32_t i = 0; i < tracks().array().num; ++i) print(tracks().element(i));
        std::fprintf(out, "\t");
    };
    const auto links = graph.at(op, "VariableLinks");
    const auto link = [&](const char* name) {
        for (int32_t i = 0; i < links.array().num; ++i)
            if (words(links.element(i).field("LinkDesc")) == name) return links.element(i).field("LinkedVariables");
        throw std::runtime_error(name);
    };
    const Name bank_name = w.get_name(bank, "VarName");
    for (int n = 0; n < cases; ++n) {
        const auto list = graph.resize(tracks(), int32_t(dice(5)));
        for (int32_t i = 0; i < list.array().num; ++i) fill(list.element(i));
        const auto mine = graph.at(track, "MusicTrack");
        fill(mine);
        const int way = dice(6) ? 0 : 1 + int(dice(2));  // the bank is linked, has the name of the action, or is not there
        const bool there = dice(8) != 0;                 // the track is linked
        graph.resize(link("MusicTrackBank"), way ? 0 : 1);
        if (!way) graph.put(link("MusicTrackBank").element(0), named);
        w.set_name(op, "TrackBankName", way == 2 ? names().make("NobodyHasThisName") : bank_name);
        graph.resize(link("MusicTrack"), there ? 1 : 0);
        if (there) graph.put(link("MusicTrack").element(0), track);
        std::fprintf(out, "%d\t", way);
        print_bank();
        if (there) print(mine);
        std::fprintf(out, there ? "\t" : "-\t");
        CHECK(w.kismet()->activate_input(op, 0));
        print_bank();
        std::fprintf(out, "\n");
        w.kismet()->tick(1.f / 30.f);
    }
    std::fclose(out);
    std::fclose(none);
}

// A cold CrossFadeMusicTracks must complete its Kismet work while the card
// is stopped. Resume the reader before the first output block is requested.
TEST(me_crossfade_queues_cold_music_on_the_reader) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
        return;
    }
    const std::vector<std::string> levels = {"Edge_SB02_Mus", "Edge_SL01_Mus"};
    Map map(levels[0] + "," + levels[1], data, plain);
    World& w = *map.world;
    amrtest::TempDir dir("me-crossfade-XXXXXX");
    auto* audio = silent_audio(map, dir.path, [](Object*) { return 12.f; }, true);
    CHECK(audio && audio->ready() && audio->mixer().feed());
    if (!audio || !audio->ready() || !audio->mixer().feed()) return;
    std::string why;
    CHECK(w.kismet()->initialize(levels, &why));
    std::vector<Object*> actions;
    auto* reader = audio->mixer().feed();
    reader->pause(true);
    for (auto* o : std::vector<Object*>(map.rt.linker.objects())) {
        if (!o || !o->cls || !o->props) continue;
        if (names().str(o->cls->name) == "SeqAct_CrossFadeMusicTracks") actions.push_back(o);
        if (names().str(o->cls->name) == "SeqEvent_RemoteEvent" &&
            names().str(w.get_name(o, "EventName")) == "cops_spawning_elevator")
            w.kismet()->activate_event(o, nullptr, nullptr);
    }
    Object* action = nullptr;
    for (int tick = 0; tick < 90 && !action; ++tick) {
        w.restore_checkpoint_clock(tick + 2, w.time() + 1. / 30.);
        w.kismet()->tick(1.f / 30.f);
        for (auto* op : actions)
            if (audio->music_has_track(op)) action = op;
    }
    const auto pending = [&] {
        for (const auto& key : audio->cold_waves())
            if (audio->mixer().on_its_way(key)) return true;
        return false;
    };
    CHECK(action && !w.get_bool(action, "bActive"));
    // A stinger starts with the event too. Check the chase music itself.
    CHECK(std::any_of(audio->cold_waves().begin(), audio->cold_waves().end(), [&](const auto& key) {
        return key.find("chase_013") != std::string::npos && audio->mixer().on_its_way(key);
    }));
    CHECK_EQ(audio->stats().game_thread_reads, 0);
    reader->pause(false);
    CHECK(amrtest::wait_for_reads([&] { return !pending(); }));
    audio->tick(1.f / 30.f);
    audio->flush_output();
    CHECK_EQ(reader->failures(), 0u);
    CHECK(audio->stats().ima_blocks > 0);
    CHECK_EQ(audio->stats().late_frames, 0u);
    CHECK_EQ(audio->stats().errors, 0);
    audio->shutdown_output();
}

// Two places of the first chapter. The policemen of the lift: the stinger of SeqAct_PlaySound plays to its end over the new
// chase music, although its Out asks for a fade in the same step. The way out at the bottom: the fade of the action of the
// lift leaves the chase music of the next level alone. ME_MUSIC_LIST prints what plays at each second.
TEST(me_music_of_one_level_leaves_that_of_another_alone) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
        return;
    }
    const std::vector<std::string> levels = {"Edge_SB02_Mus", "Edge_SL01_Mus"};
    Map map(levels[0] + "," + levels[1], data, plain);
    World& w = *map.world;
    amrtest::TempDir dir("me-music-XXXXXX");
    auto* audio = silent_audio(map, dir.path, [&](Object* wave) { return w.get_float(wave, "Duration"); });
    CHECK(audio && audio->ready());
    std::string why;
    CHECK(w.kismet()->initialize(levels, &why));
    const auto event = [&](const char* name) {
        int found = 0;
        for (auto* o : std::vector<Object*>(map.rt.linker.objects()))
            if (o && o->cls && o->props && names().str(o->cls->name) == "SeqEvent_RemoteEvent" && names().str(w.get_name(o, "EventName")) == name)
                w.kismet()->activate_event(o, nullptr, nullptr), ++found;
        CHECK(found > 0);
    };
    std::map<std::string, std::vector<int>> heard;  // the ticks in which a sound plays
    int tick = 0;
    double now = w.time();
    const auto run = [&](float seconds) {
        for (const int end = tick + int(seconds * 30.f + .5f); tick < end; ++tick) {
            audio->clear_trace();
            now += 1. / 30.;
            w.restore_checkpoint_clock(tick + 2, now);
            w.kismet()->tick(1.f / 30.f);
            audio->tick(1.f / 30.f);
            std::string line;
            for (const auto& [id, sound] : playing_now(*audio)) {
                const auto name = sound.first.substr(sound.first.rfind('.') + 1);
                if (sound.second > .01f) heard[name].push_back(tick), line += " " + name;
            }
            if (tick % 30 == 15 && std::getenv("ME_MUSIC_LIST")) std::printf("    %2d s:%s\n", tick / 30, line.c_str());
        }
    };
    run(1.f);
    event("cops_spawning_elevator");
    run(9.f);
    const auto stinger = std::find_if(heard.begin(), heard.end(), [](const auto& s) { return s.first.rfind("stinger_02", 0) == 0; });
    CHECK(stinger != heard.end() && stinger->second.size() > 5 * 30);
    const auto lift = std::find_if(heard.begin(), heard.end(), [](const auto& s) { return s.first.rfind("chase_013", 0) == 0; });
    CHECK(lift != heard.end() && lift->second.back() == tick - 1);
    Object* touched = nullptr;  // the action behind the trigger at the way out
    for (auto* o : map.rt.linker.objects()) {
        if (!o || !o->cls || !o->props || names().str(o->cls->name) != "SeqAct_SetString" || o->package->name() != levels[0]) continue;
        const auto links = apt::property(o, "VariableLinks");
        for (int32_t i = 0; i < links.array().num; ++i) {
            const auto linked = links.element(i).field("LinkedVariables");
            for (int32_t k = 0; k < linked.array().num; ++k)
                if (words(apt::property(linked.element(k).object(), "StrValue")) == "chase_01") touched = o;
        }
    }
    CHECK(touched != nullptr);
    CHECK(w.kismet()->activate_input(touched, 0));
    run(.1f);
    event("cops at ground");
    run(4.f);
    event("cops at ground");
    run(4.f);
    const auto chase = std::find_if(heard.begin(), heard.end(), [](const auto& s) { return s.first.rfind("chase_01", 0) == 0 && s.first.rfind("chase_013", 0); });
    CHECK(chase != heard.end() && chase->second.back() == tick - 1 && chase->second.size() > 7 * 30);
    CHECK(lift->second.back() < tick - 7 * 30);
#ifndef ME_MUSIC_OF_BEFORE
    // The level of the last music leaves: the track plays on until another action gets one and a collection comes.
    ObjectSet leaves;
    for (auto* o : map.rt.linker.objects())
        if (o && o->package && o->package->name() == levels[0]) leaves.insert(o);
    w.kismet()->remove_level(leaves);
    w.remove_level(leaves);
    audio->remove_level(leaves);
    audio_collect_music(w);
    run(1.f);
    CHECK(chase->second.back() == tick - 1);
    event("PlayMusic_SL01_Mus");
    run(3.f);
    CHECK(chase->second.back() == tick - 1 && lift->second.back() == tick - 1);
    audio_collect_music(w);
    run(1.f);
    CHECK(chase->second.back() < tick - 28 && lift->second.back() == tick - 1);
#endif
}

namespace {

// The first Matinee of a map that fills `field` from a variable of this class, already started, with nothing else running.
struct LinkedScene {
    std::unique_ptr<Map> map;
    Object *scene = nullptr, *variable = nullptr;
    LinkedScene(const std::string& name, const char* field, const char* type) {
        const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
        if (!data || !plain) return;
        map = std::make_unique<Map>(name, data, plain);
        std::string why;
        if (!kismet().initialize({name}, &why)) throw std::runtime_error(why);
        for (auto* o : map->rt.linker.objects()) {
            if (scene || !o || !o->props || !o->package || o->package->name() != name || !o->is_a(map->rt.linker.find_class("Engine.SeqAct_Interp"))) continue;
            const auto links = apt::property(o, "VariableLinks");
            for (int32_t i = 0; links.data && i < links.array().num; ++i) {
                const auto to = links.element(i).field("LinkedVariables");
                if (links.element(i).field("PropertyName").as<Name>(PropKind::Name) != names().make(field) || to.array().num != 1) continue;
                if (auto* v = to.element(0).object(); v && short_name(v->cls) == type) scene = o, variable = v;
            }
        }
        if (!scene) throw std::runtime_error("no such scene in " + name);
        core_natives_seed(1);
        kismet().force_input(scene, 0);
    }
    Kismet& kismet() { return *map->world->kismet(); }
};

}  // namespace

// The opening of the Edge cannot be skipped any more once Faith has landed: the scene itself clears the flag that is linked to it.
TEST(me_scene_that_runs_reads_its_linked_flag) {
    LinkedScene s("Edge_Pt1_CS", "bIsSkippable", "SeqVar_Bool");
    if (!s.map) return amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
    auto& w = *s.map->world;
    const auto allowed = [&] { return apt::property(s.variable, "bValue").as<int32_t>(PropKind::Int) != 0; };
    CHECK(allowed());
    int landed = -1, tick = 0;
    for (; tick < 63 * 30 && landed < 0; ++tick) {
        s.kismet().tick(1.f / 30.f);
        CHECK(w.get_bool(s.scene, "bIsSkippable"));
        if (!allowed()) landed = tick;
    }
    std::printf("    the flag falls at %.1f s of the scene\n", double(w.get_float(s.scene, "Position")));
    CHECK(landed > 0);
    s.kismet().tick(1.f / 30.f);
    CHECK(w.get_bool(s.scene, "bIsPlaying"));
    CHECK(!w.get_bool(s.scene, "bIsSkippable"));
}

// A Matinee whose speed is linked to a random number takes a new one in each step, one draw each time.
TEST(me_scene_that_runs_draws_its_speed_again) {
    LinkedScene s("Escape_St1_Spt", "PlayRate", "SeqVar_RandomFloat");
    if (!s.map) return amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
    auto& w = *s.map->world;
    const float low = w.get_float(s.variable, "Min"), high = w.get_float(s.variable, "Max");
    CHECK(high > low);
    uint32_t dice = 1;
    for (int tick = 0; tick < 20; ++tick) {
        const float before = w.get_float(s.scene, "Position");
        s.kismet().tick(1.f / 30.f);
        CHECK(w.get_bool(s.scene, "bIsPlaying"));
        dice = dice * 214013u + 2531011u;
        const float rate = low + (high - low) * (float(dice >> 16 & 0x7FFF) * (1.f / 32767.f));
        CHECK_EQ(w.get_float(s.scene, "PlayRate"), rate);
        CHECK_NEAR(w.get_float(s.scene, "Position") - before, rate / 30.f, 1e-4f);  // used in the same step
    }
}

// The mark in the middle of the screen: DrawLivingHUD of the scripts on a canvas of 1280 x 720 that notes each picture, and
// ours, which draws on 960 x 540 of it.
TEST(me_reticle_mark_is_the_one_the_scripts_draw) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *ui = std::getenv("ME_UI_PACK");
    const std::string name = "Edge_Pt1_Bac3";
    MeUiPack pack;
    std::string why;
    if (!data || !plain || !ui || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk") || !pack.load(ui, &why) ||
        !pack.sprite(MeUiSpriteId::CrossHairWeapon)) {
        amrtest::skip("requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN with %s and ME_UI_PACK with the marks", name.c_str());
        return;
    }
    Map map(name, data, plain);
    auto& w = *map.world;
    auto& vm = *map.rt.vm;
    MeNativeState session;
    vm.me_state = &session;
    const auto make = [&](const char* type, const char* as) {
        auto* cls = map.rt.linker.find_class(type);
        if (!cls) throw std::runtime_error(std::string("no class ") + type);
        return vm.new_object(cls, w.world_info()->outer, names().make(as));
    };
    const auto whole = [&](Object* o, const char* key, int32_t v) { std::memcpy(o->props + w.prop_of(o, key)->offset, &v, sizeof v); };
    auto *hud = make("TdGame.TdSPHUD", "Mark_Hud"), *controller = make("TdGame.TdPlayerController", "Mark_Controller");
    auto *pawn = make("TdGame.TdPlayerPawn", "Mark_Pawn"), *canvas = make("Engine.Canvas", "Mark_Canvas");
    auto* weapon = make("TdGame.TdWeapon_Light", "Mark_Weapon");
    const std::pair<const char*, MeUiSpriteId> pictures[] = {{"UnarmedCrossHair", MeUiSpriteId::CrossHairUnarmed},
        {"ReactionCrossHair", MeUiSpriteId::CrossHairReaction}, {"WeaponCrossHair", MeUiSpriteId::CrossHairWeapon}};
    static std::vector<std::pair<Object*, MeUiSpriteId>> known;
    known.clear();
    for (const auto& [key, id] : pictures) {
        auto* picture = make("Engine.Texture2D", key);
        whole(picture, "SizeX", pack.sprite(id)->w), whole(picture, "SizeY", pack.sprite(id)->h);
        w.set_object(hud, key, picture);
        known.push_back({picture, id});
    }
    whole(pawn, "Health", 100);
    w.set_object(controller, "Pawn", pawn);
    w.set_object(controller, "myHUD", hud);
    w.set_object(controller, "WorldInfo", w.world_info());
    w.set_object(hud, "PlayerOwner", controller);
    w.set_object(hud, "WorldInfo", w.world_info());
    w.set_object(hud, "Canvas", canvas);
    w.set_byte(hud, "DrawReticuleFlag", 2);
    w.set_float(canvas, "ClipX", 1280), w.set_float(canvas, "ClipY", 720);
    w.set_float(w.world_info(), "TimeSeconds", 100);

    struct Quad { MeUiSpriteId id; float x, y, w, h; uint32_t color; };
    static std::vector<Quad> drawn;
    vm.register_native("Engine.Canvas.SetPos", [](Vm& m, Frame& f, Object* self, uint8_t*) {
        const float x = m.get_float(f), y = m.get_float(f);
        m.finish(f);
        m.world->set_float(self, "CurX", x), m.world->set_float(self, "CurY", y);
    });
    vm.register_native("Engine.Canvas.DrawColorizedTile", [](Vm& m, Frame& f, Object* self, uint8_t*) {
        auto* picture = m.get_object(f);
        const float wide = m.get_float(f), tall = m.get_float(f);
        for (int i = 0; i < 4; ++i) m.get_float(f);
        float c[4];
        m.get_struct(f, c, sizeof c);
        m.finish(f);
        uint32_t color = 0;
        for (const float v : c) color = color << 8 | uint32_t(v * 255 + .5f);
        for (const auto& [object, id] : known) if (object == picture)
            drawn.push_back({id, m.world->get_float(self, "CurX"), m.world->get_float(self, "CurY"), wide, tall, color});
    });
    MeHud ours(map.rt.config, MeHudLanguage::INT);
    ours.set_reticle(MeHudState::Reticle::Dot);
    std::vector<MeHudSprite> quads;
    for (const bool armed : {false, true}) for (const float energy : {0.f, 99.f, 100.f}) for (const float until : {0.f, 101.f}) {
        w.set_object(pawn, "Weapon", armed ? weapon : nullptr);
        w.set_float(controller, "ReactionTimeEnergy", energy);
        w.set_float(pawn, "LastEnemyHitTimeOut", until);
        drawn.clear();
        CHECK(w.event_parms(hud, "DrawLivingHUD", [](Function*, uint8_t*) {}));
        CHECK_EQ(drawn.size(), size_t(armed ? 2 : 1));
        ours.set_reticle_mark(me_reticle_mark(w, controller));
        CHECK(ours.draw_textured(pack, quads));
        CHECK_EQ(quads.size(), drawn.size());
        for (size_t i = 0; i < std::min(quads.size(), drawn.size()); ++i) {
            const auto &a = quads[i];
            const auto &b = drawn[i];
            CHECK_EQ(a.texture_id, pack.sprite(b.id)->texture);
            CHECK_EQ(a.rgba, b.color);
            CHECK_NEAR(a.w / .75f, b.w, .001f); CHECK_NEAR(a.h / .75f, b.h, .001f);
            CHECK_NEAR(a.x / .75f, b.x, .001f); CHECK_NEAR((a.y - 2) / .75f, b.y, .001f);  // 540 lines of 544
        }
    }
    for (const auto& [what, times] : w.event_errors()) { std::printf("  script error: %s (%d)\n", what.c_str(), times); CHECK(false); }
}

// Two gates of the storm drain are blocking volumes that her touch of a trigger switches on, and she still stands in the gate
// then. The PC takes the brush as a whole: she may leave by the nearer side and by no other. Every depth in both halves of
// the gate, and every place of a running tick at which the switch can find her.
TEST(me_gate_that_shuts_around_her_lets_her_out_like_the_pc) {
    namespace hr = hull_reference;
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string name = "Stormdrain_p";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
        return;
    }
    Map map(name, data, plain);
    auto& w = *map.world;
    const Vec3 body{30, 30, 90};
    const auto v = [](const Vec3& p) { return hr::V{p.x, p.y, p.z}; };
    int gates = 0;
    for (auto* gate : w.actors()) {
        if (!gate || !apt::is_a(gate, "DynamicBlockingVolume") || !gate->package || gate->package->name() != name) continue;
        ++gates;
        set_collision_type(w, gate, 2);  // COLLIDE_BlockAll, as the script does
        CollisionGeometry level;
        level.bind_moving_brushes(map.rt.linker, name);
        auto* component = w.get_object(gate, "BrushComponent");
        std::vector<alc3::LocalHull> lists;
        CHECK(alc3::read_hulls(component, "BrushAggGeom", CollisionSource::Brush, &lists));
        CHECK_EQ(lists.size(), size_t(1));
        Vec3 lo{}, hi{};
        CHECK(level.component_box(component, &lo, &hi));
        if (lists.size() != 1) return;
        hr::Hull pc;
        for (const auto& p : lists[0].points) pc.points.push_back(v(p));
        for (const auto& p : lists[0].faces) pc.faces.push_back(v(p));
        for (const auto& p : lists[0].edges) pc.edges.push_back(v(p));
        const Vec3 place = w.get_vec(gate, "Location"), pivot = w.get_vec(gate, "PrePivot");
        const Vec3 origin{place.x - pivot.x, place.y - pivot.y, place.z - pivot.z};
        const auto reference = [&](const Vec3& at, const Vec3& move) {
            const Vec3 from{at.x - origin.x, at.y - origin.y, at.z - origin.z};
            return hr::line_check(pc, v(from), v({from.x + move.x, from.y + move.y, from.z + move.z}), v(body));
        };
        const float x = (lo.x + hi.x) * .5f, z = lo.z + 92;
        // Her own move leaves out the faces that look along it (GeometryCollisionWorld::sweep_cylinder). The traces of
        // the scripts do not. The PC has one answer for both.
        for (const bool her_move : {true, false}) {
        int ways = 0, closed = 0, stops = 0, open = 0, unmarked = 0, stands = 0, missed = 0;
        for (float y = lo.y - 60; y <= hi.y + 60; y += 1.7f)
            for (int turn = 0; turn < 360; turn += 14)
                for (float step : {3.f, 11.f, 24.f}) {
                    const float yaw = turn * .0174533f;
                    const Vec3 at{x, y, z}, move{std::sin(yaw) * step, std::cos(yaw) * step, 0};
                    const auto want = reference(at, move);
                    const auto hit = level.line_trace(at, {at.x + move.x, at.y + move.y, at.z}, body, nullptr, -2.f, her_move,
                                                      SweepContact::Blocking, &move);
                    if (want.kind == hr::Hit::Miss) {
                        ++ways;
                        // A touch at the very end of the move is rounding, as for the stops below.
                        if (hit.hit && hit.time < 1 - 2e-3f && !closed++)
                            std::printf("    closed: y %.4f turn %d step %g, stopped at %.6f, normal %.4f %.4f, began inside %d\n", y, turn,
                                        step, hit.time, hit.normal.x, hit.normal.y, hit.start_penetrating);
                    } else {
                        ++stops;
                        open += !hit.hit || std::fabs(hit.time - want.time) > 2e-3f;
                        unmarked += hit.start_penetrating != (want.kind == hr::Hit::Inside);
                    }
                }
        for (float y = lo.y - 28; y <= hi.y + 28; y += 1.7f) {
            ++stands;
            missed += !level.point_check({x, y, z}, body);
        }
        CHECK(!level.point_check({x, lo.y - 31, z}, body) && !level.point_check({x, hi.y + 31, z}, body));
        // She runs north at 24 a tick, and the switch finds her anywhere from the middle of the gate on.
        int held = 0;
        for (int late = 0; late < 24; ++late) {
            Vec3 at{x, (lo.y + hi.y) * .5f + 1 + late, z};
            const Vec3 move{0, 24, 0};
            for (int tick = 0; tick < 6; ++tick) {
                const auto hit = level.line_trace(at, {at.x, at.y + 24, at.z}, body, nullptr, -2.f, her_move, SweepContact::Blocking, &move);
                if (hit.hit) break;
                at.y += 24;
            }
            held += at.y < hi.y + 30;
        }
        std::printf("    %s y %g..%g, %s: %d of %d ways out closed, %d of %d stops wrong, %d not marked, stands unseen %d of %d, held %d of 24\n",
                    gate->path().c_str(), lo.y, hi.y, her_move ? "her move" : "a trace", closed, ways, open, stops, unmarked, missed, stands, held);
        CHECK(ways > 500 && stops > 500);
        CHECK_EQ(closed, 0);
        CHECK_EQ(open, 0);
        CHECK_EQ(unmarked, 0);
        CHECK_EQ(missed, 0);
        CHECK_EQ(held, 0);
        }
    }
    CHECK_EQ(gates, 2);
}
