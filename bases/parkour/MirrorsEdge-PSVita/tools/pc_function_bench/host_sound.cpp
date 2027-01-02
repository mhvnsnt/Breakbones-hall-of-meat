// The breath of a clip, called without a mixer: what stays is the flag that chooses between in and out.
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#define private public
#include "core/audio_runtime.h"
#undef private
#include "core/audio_limit.h"
#include "core/particle_source.h"
#include "core/scripted_sound.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register breath("breath", [](Bench& b) {
    return [&b] {
        if (!audio_anim_notify(b.world, b.object("self"), nullptr, b.object("notify"), nullptr)) throw std::runtime_error("not a breath");
    };
});
// The cue of a clip and whether it has a place of its own.
const pcbench::Register character_sound("character_sound", [](Bench& b) {
    return [&b] {
        auto* notify = b.object("self");
        auto* cue = me_character_cue(b.world, b.loose("owned") ? b.object("pawn") : nullptr, notify);
        for (int n = 0; n < 6; ++n)
            if (cue && cue == b.object("cue" + std::to_string(n))) b.loose("cue") = uint32_t(n) + 1;
        if (cue) b.loose("placed") = !me_notify_follows(b.world, notify);
    };
});
// The runtime has no sounds: only the choice of the actors is asked.
const pcbench::Register sound_places("sound_places", [](Bench& b) {
    register_audio_runtime(b.vm, b.world);
    return [&b] {
        bool linked = false;
        const auto found = audio_instance(b.vm)->sound_targets(b.object("self"), &linked);
        const char* const labels[] = {"pawn", "pc", "ctrl", "other"};
        for (size_t n = 0; n < 3; ++n) {
            auto& place = b.loose("place." + std::to_string(n)) = 0;
            for (uint32_t i = 0; i < 4; ++i)
                if (n < found.size() && found[n] == b.object(labels[i])) place = i + 1;
        }
    };
});
// The slots of a cue as the case gives them: all are used once, then some are given back in the order of the case.
const pcbench::Register cue_limit("cue_limit", [](Bench& b) {
    return [&b] {
        const auto of = [](const char* name, int i) { return std::string(name) + std::to_string(i); };
        CueVoices voices;
        for (int i = 0; i < int(b.loose("used")); ++i) voices.play(uint64_t(i) + 1, b.number(of("start.", i)), 1000, 1e9f, 1000);
        for (int i = 0; i < int(b.loose("freed")); ++i) voices.end(uint64_t(b.loose(of("gone.", i))) + 1);
        const uint64_t sound = b.loose("sound") + 1;
        const auto info = [&](const char* name) { return apt::property(b.object("self"), name).as<int32_t>(PropKind::Int, -1); };
        if (b.loose("ends")) voices.end(sound);
        else b.loose("event.stopped") = uint32_t(voices.play(sound, b.number("now"), info("MaxConcurrentPlayCount"),
                                                             b.world.get_float(b.object("self"), "timeToLive"), info("AbsoluteMaxConcurrentPlayCount")));
        b.loose("event.playing") = uint32_t(voices.playing());
        for (int i = 0; i < 25; ++i) b.loose(of("event.slot.", i)) = uint32_t(voices.slot(size_t(i)));
    };
});
const pcbench::Register speaker("speaker", [](Bench& b) {
    return [&b] {
        std::vector<Object*> list;
        for (auto* c = b.object("info"); (c = b.world.get_object(c, c == b.object("info") ? "ControllerList" : "NextController"));) list.push_back(c);
        auto* chosen = me_sound_speaker(b.world, b.object("self"), list);
        for (const char* label : {"guard1", "guard2"}) b.loose(std::string("spoke.") + label) = chosen == b.object(label);
    };
});

// The nodes of a playing sound. `sound` is its component, `data` what the PC keeps for the node while the sound plays.
float& field(Bench& b, const char* label, const char* name) {
    auto* o = b.object(label);
    return *reinterpret_cast<float*>(o->props + o->cls->find_prop(names().make(name))->offset);
}
const pcbench::Register sound_velocity("sound_velocity", [](Bench& b) {
    return [&b] {
        auto node = audio_node_info(b.object("self")).velocity;
        if (!b.loose("fresh")) node.previous = b.number("data+8");
        auto* owner = b.world.get_object(b.object("sound"), "Owner");
        const Vec3 listener{b.number("listener+52"), b.number("listener+56"), b.number("listener+60")};
        node.apply(sound_speed(node.source, owner ? b.world.get_vec(owner, "Velocity") : Vec3{}, listener,
                               owner ? b.world.get_float(owner, "CustomSoundInput") : 0.f),
                   b.world.get_float(b.object("info"), "DeltaSeconds"), field(b, "sound", "CurrentVolume"), field(b, "sound", "CurrentPitch"));
        b.number("data+8") = node.previous;
    };
});
const pcbench::Register sound_envelope("sound_envelope", [](Bench& b) {
    return [&b] {
        auto e = audio_node_info(b.object("self")).envelope;
        e.attack = b.number("data+4"), e.decay = b.number("data+8"), e.sustain = b.number("data+12"), e.release = b.number("data+16");
        e.fit(b.number("seconds"));
        SoundLeafNodes nodes;
        float high = 1.f;
        nodes.envelopes = {e};
        nodes.envelope_seconds = {b.number("seconds")};
        nodes.apply({}, b.world.get_float(b.object("sound"), "PlaybackTime"), 1.f, field(b, "sound", "CurrentVolume"), field(b, "sound", "CurrentPitch"), high);
        b.number("data+8") = e.decay, b.number("data+12") = e.sustain, b.number("data+16") = e.release;
    };
});
const pcbench::Register sound_slow("sound_slow", [](Bench& b) {
    return [&b] {
        SoundLeafNodes nodes;
        float high = 1.f;
        nodes.slow = {audio_node_info(b.object("self")).slow};
        nodes.apply({}, 0.f, b.world.get_float(b.object("info"), "TimeDilation"), field(b, "sound", "CurrentVolume"), field(b, "sound", "CurrentPitch"), high);
    };
});
const pcbench::Register sound_place("sound_place", [](Bench& b) {
    return [&b] {
        auto place = audio_node_info(b.object("self")).place;
        auto* owner = b.world.get_object(b.object("sound"), "Owner");
        auto* sound = b.object("sound");
        if (!b.loose("fresh")) place.turned = true, place.offset = {b.number("data+4"), b.number("data+8"), b.number("data+12")};
        // The bench has no eyes: they are given.
        const Vec3 eyes{b.number("eyes+0"), b.number("eyes+4"), b.number("eyes+8")};
        const Rot3 look{int32_t(b.loose("eyes+12")), int32_t(b.loose("eyes+16")), int32_t(b.loose("eyes+20"))};
        const Rot3 turn = owner ? b.world.get_rot(owner, "Rotation") : Rot3{};
        const Vec3 at = place.eyes && owner ? eyes : b.world.get_vec(sound, "CurrentLocation");
        b.world.set_vec(sound, "CurrentLocation", place.place(at, owner ? place.eyes ? &look : &turn : nullptr));
        b.number("data+4") = place.offset.x, b.number("data+8") = place.offset.y, b.number("data+12") = place.offset.z;
    };
});

// The mix groups lie in a block, 0x48 bytes each, as the PC keeps them.
const std::pair<int, float SoundMixGroups::Group::*> kGroup[] = {
    {0x0C, &SoundMixGroups::Group::volume}, {0x10, &SoundMixGroups::Group::volume_part}, {0x14, &SoundMixGroups::Group::pitch},
    {0x18, &SoundMixGroups::Group::pitch_part}, {0x1C, &SoundMixGroups::Group::high}, {0x20, &SoundMixGroups::Group::high_part},
    {0x28, &SoundMixGroups::Group::left}, {0x2C, &SoundMixGroups::Group::level}, {0x30, &SoundMixGroups::Group::volume_goal},
    {0x38, &SoundMixGroups::Group::high_goal}, {0x3C, &SoundMixGroups::Group::volume_rate}, {0x44, &SoundMixGroups::Group::high_rate}};
std::string word(int group, int at) { return "groups+" + std::to_string(group * 0x48 + at); }
SoundMixGroups groups(Bench& b) {
    SoundMixGroups mix;
    mix.groups.resize(3);
    for (int n = 0; n < 3; ++n) {
        auto& g = mix.groups[size_t(n)];
        g.name = names().make("bench_group_" + std::to_string(n));
        g.slow = b.given(word(n, 8)) && b.loose(word(n, 8));
        g.ducked = b.given(word(n, 0x24)) && b.loose(word(n, 0x24));
        for (const auto& [at, member] : kGroup)
            if (b.given(word(n, at))) g.*member = b.number(word(n, at));
    }
    return mix;
}
void keep(Bench& b, const SoundMixGroups& mix) {
    for (int n = 0; n < 3; ++n) {
        const auto& g = mix.groups[size_t(n)];
        if (b.given(word(n, 0x24))) b.loose(word(n, 0x24)) = g.ducked;
        for (const auto& [at, member] : kGroup)
            if (b.given(word(n, at))) b.number(word(n, at)) = g.*member;
    }
}
// The groups that a node names by number of name, or none for 3 and more.
std::vector<int> chosen(Bench& b, const SoundMixGroups& mix, int saved, int named) {
    std::vector<int> numbers;
    for (int n = 0; n < saved; ++n) numbers.push_back(int(b.loose("ids+" + std::to_string(4 * n))));
    std::vector<Name> list;
    for (int n = 0; n < named; ++n) list.push_back(names().make("bench_group_" + std::to_string(b.loose("names+" + std::to_string(8 * n)) - 100)));
    mix.add(list, numbers);
    return numbers;
}
const pcbench::Register mix_tick("mix_tick", [](Bench& b) {
    return [&b] {
        auto mix = groups(b);
        mix.tick(b.number("seconds"), b.world.get_float(b.object("info"), "TimeDilation"));
        keep(b, mix);
    };
});
const pcbench::Register mix_fade("mix_fade", [](Bench& b) {
    return [&b] {
        auto mix = groups(b);
        mix.fade(int(b.loose("group")), b.number("level"), b.number("seconds"));
        keep(b, mix);
    };
});
const pcbench::Register sound_high("sound_high", [](Bench& b) {
    return [&b] {
        auto n = [&](const char* k) -> float& { return field(b, "self", k); };
        HighRamp ramp{n("AdjustLowPassStartTime"), n("AdjustLowPassStopTime"), n("AdjustLowPassTargetLevel"), n("CurrAdjustLowPassLevel")};
        b.number("ret") = ramp.at(n("PlaybackTime"));
        n("AdjustLowPassStartTime") = ramp.start, n("CurrAdjustLowPassLevel") = ramp.level;
    };
});
const pcbench::Register mix_node("mix_node", [](Bench& b) {
    return [&b] {
        const auto mix = groups(b);
        SoundLeafNodes nodes;
        nodes.groups = chosen(b, mix, 2, 2);
        if (nodes.groups.empty()) nodes.no_group = true;
        nodes.apply(mix, 0.f, 1.f, field(b, "sound", "CurrentVolume"), field(b, "sound", "CurrentPitch"), field(b, "sound", "CurrentHighFrequencyGain"));
    };
});
const pcbench::Register mix_duck("mix_duck", [](Bench& b) {
    return [&b] {
        auto mix = groups(b);
        const auto node = audio_node_info(b.object("self"));
        mix.duck({chosen(b, mix, 0, 2), node.duck_others, node.duck_level, node.duck_seconds});
        keep(b, mix);
    };
});
const pcbench::Register sound_side("sound_side", [](Bench& b) {
    AudioCueInfo cue;
    cue.pc_audio = true;
    cue.first_node = 0;
    cue.nodes.resize(3);
    cue.nodes[0].cls = "TdSoundNodeInsideOutside";
    cue.nodes[0].children = {1, 2};
    for (int n = 1; n < 3; ++n) {
        cue.nodes[size_t(n)].cls = "SoundNodeWave";
        cue.nodes[size_t(n)].parent = 0;
        cue.nodes[size_t(n)].wave_package = "bench";
        cue.nodes[size_t(n)].wave_object = std::to_string(n);
    }
    return [&b, cue] {
        AudioAsset waves[2];
        for (int n = 0; n < 2; ++n) waves[n].package = "bench", waves[n].object = std::to_string(n + 1), waves[n].sample_rate = 48000, waves[n].frames = 48000;
        SoundStart start;
        if (b.loose("found")) start.side = b.world.get_byte(b.object("zone"), "vType");
        AudioPlan plan;
        std::string why;
        AudioRandom rng(1);
        audio_plan_build(cue, [&](const std::string&, const std::string& name) { return &waves[name == "2"]; }, &rng, nullptr, &plan, &why, start);
        b.loose("child") = plan.leaves.empty() ? 0 : plan.leaves.size() > 1 ? 3 : plan.leaves[0].asset_key == waves[1].key() ? 2 : 1;
    };
});
const pcbench::Register sound_random("sound_random", [](Bench& b) {
    return [&b] {
        auto* node = b.object("self");
        const auto* gains = static_cast<const float*>(apt::property(node, "Weights").as<ScriptArray>(PropKind::Array, {}).data);
        const auto spent = [&](int n) -> uint32_t& { return b.loose("spent+" + std::to_string(4 * n)); };
        const bool once = b.world.get_bool(node, "bRandomizeWithoutReplacement");
        SoundRandomMemory memory;
        std::vector<float> weights;
        for (int n = 0; n < 5; ++n) memory.used.push_back(int(spent(n))), weights.push_back(gains[n]);
        auto& count = *reinterpret_cast<int32_t*>(node->props + node->cls->find_prop(names().make("NumRandomUsed"))->offset);
        memory.count = count;
        const int pick = sound_random_child(weights, 5, once ? &memory : nullptr, float(int(b.loose("draw"))) / 32767.f);
        auto* const* below = static_cast<Object* const*>(apt::property(node, "ChildNodes").as<ScriptArray>(PropKind::Array, {}).data);
        b.loose("child") = below[pick] ? uint32_t(pick) + 1 : 0;
        for (int n = 0; n < 5; ++n) spent(n) = uint32_t(memory.used[size_t(n)]);
        count = memory.count;
    };
});
const pcbench::Register sound_oscillator("sound_oscillator", [](Bench& b) {
    return [&b] {
        auto node = audio_node_info(b.object("self")).oscillator;
        node.amplitude = b.number("data+4"), node.frequency = b.number("data+8"), node.offset = b.number("data+12"), node.center = b.number("data+16");
        SoundLeafNodes nodes;
        float high = 1.f;
        nodes.oscillators = {node};
        nodes.apply({}, b.world.get_float(b.object("sound"), "PlaybackTime"), 1.f, field(b, "sound", "CurrentVolume"), field(b, "sound", "CurrentPitch"), high);
    };
});
const pcbench::Register sound_attenuation("sound_attenuation", [](Bench& b) {
    return [&b] {
        const auto node = audio_node_info(b.object("self"));
        AudioPlan plan;
        plan.leaves.resize(1);
        auto& leaf = plan.leaves[0];
        leaf.attenuate = node.attenuate, leaf.low_pass = node.low_pass, leaf.distance_model = node.distance_model, leaf.db_at_max = node.db_attenuation_at_max;
        leaf.radius_min = b.number("data+4"), leaf.radius_max = b.number("data+8"), leaf.lpf_radius_min = b.number("data+12"), leaf.lpf_radius_max = b.number("data+16");
        audio_plan_allow_spatialization(&plan, b.world.get_bool(b.object("sound"), "bAllowSpatialization"));
        const double d = sound_distance(b.world.get_vec(b.object("sound"), "CurrentLocation"), {b.number("listener+4"), b.number("listener+8"), b.number("listener+12")});
        field(b, "sound", "CurrentVolume") *= leaf.falloff().level(d);
        field(b, "sound", "CurrentHighFrequencyGain") *= leaf.falloff().high(d);
    };
});
const pcbench::Register sound_far("sound_far", [](Bench& b) {
    return [&b] {
        const Vec3 from = b.world.get_vec(b.object("sound"), "CurrentLocation");
        const float distance = float(sound_distance(from, {b.number("listener+4"), b.number("listener+8"), b.number("listener+12")}));
        if (b.world.get_bool(b.object("self"), "bAttenuate"))
            field(b, "sound", "CurrentVolume") *= sound_start_level(b.number("nearest"), b.number("farthest"), distance);
    };
});

// How far a cue carries. The radius of a node is a constant distribution here.
const pcbench::Register sound_near("sound_near", [](Bench& b) {
    static const char* const nodes[] = {"near", "far"};
    std::vector<Object*> radius;
    for (const auto* name : nodes) {
        auto* object = b.object(name);
        object->package = object->cls->package;  // read as a node of the game
        radius.push_back(b.world.new_subobject(b.world.linker().find_class("Engine.DistributionFloatConstant"), object));
        const auto to = apt::property(object, "MaxRadius").field("Distribution");
        if (!to.data || !radius.back()) throw std::runtime_error("no radius");
        std::memcpy(const_cast<uint8_t*>(to.data), &radius.back(), sizeof(Object*));
    }
    return [&b, radius] {
        for (int n = 0; n < 2; ++n) b.world.set_float(radius[size_t(n)], "Constant", b.number("radius+" + std::to_string(4 * n)));
        AudioCueInfo cue;
        if (!audio_capture_cue(b.object("self"), &cue, [](AudioNodeInfo&) { return false; })) throw std::runtime_error("no cue");
        const auto place = [&](const char* name) { return Vec3{b.number(std::string(name) + "+0"), b.number(std::string(name) + "+4"), b.number(std::string(name) + "+8")}; };
        const float reach = sound_reach(cue);
        b.number("reach") = reach;
        b.loose("ret") = sound_in_reach(reach, place("from"), place("ears"));
    };
});

// The scripted sounds. The fields of the component go through our own small structures.
std::function<void()> ramp(Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto* self = b.object("self");
        const auto get = [&](const char* name) { return w.get_float(self, name); };
        VolumeRamp r{get("AdjustVolumeStartTime"), get("AdjustVolumeStopTime"), get("AdjustVolumeTargetVolume"),
                     get("CurrAdjustVolumeTargetVolume")};
        b.number("ret") = r.at(get("PlaybackTime"));
        w.set_float(self, "CurrAdjustVolumeTargetVolume", r.from);
    };
}

std::function<void()> test(Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto* self = b.object("self");
        SoundOcclusion o;
        o.interval = w.get_float(self, "OcclusionCheckInterval");
        o.checked = w.get_float(self, "LastOcclusionCheckTime");
        o.occluded = w.get_bool(self, "bWasOccluded");
        if (!o.due(b.number("now"), w.get_float(b.object("cue"), "MaxAudibleDistance"))) return;
        w.set_float(self, "LastOcclusionCheckTime", o.checked);
        if (!o.saw(!b.loose("clear"))) return;
        w.set_bool(self, "bWasOccluded", o.occluded);
        b.event("OcclusionChanged");
        b.loose("changed_to") = o.occluded;
    };
}

std::function<void()> longest(Bench& b) {
    return [&b] { b.number("ret") = longest_wave(b.object("cue")); };
}

pcbench::Register ramps("sound_ramp", ramp), tests("sound_occlusion", test), waves("longest_wave", longest);
}  // namespace

// The clock of the world, for a case that names it "now".
template<auto Member> struct OpenClock {
    friend double& clock_of(amr::World& w) { return w.*Member; }
};
double& clock_of(amr::World& w);
template struct OpenClock<&amr::World::time_>;
namespace {
const auto noise = [](pcbench::Bench& b, const char* who) -> std::function<void()> {
    return [&b, self = b.object(who)] {
        clock_of(b.world) = b.number("now");
        const auto* fn = b.world.linker().find_function(self->cls, amr::names().make("MakeNoise"));
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        std::memcpy(parms.data() + fn->find_prop(amr::names().make("Loudness"))->offset, &b.loose("loudness"), 4);
        b.vm.call(self, const_cast<amr::Function*>(fn), parms.data(), true);
        clock_of(b.world) = 0.;
    };
};
const pcbench::Register noise_thing("noise", [](pcbench::Bench& b) { return noise(b, "maker"); });
const pcbench::Register noise_her("noise_of_her", [](pcbench::Bench& b) { return noise(b, "she"); });
}  // namespace
