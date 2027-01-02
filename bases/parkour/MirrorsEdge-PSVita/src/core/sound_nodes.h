#pragma once
#include <optional>
#include <vector>

#include "names.h"
#include "objects.h"
#include "vm.h"

namespace amr {
class World;

// The way from 0 to 1 of the sound nodes of Mirror's Edge, 01227F40: 1 smooth, 2 square, 3 fast, else straight.
double sound_curve(uint8_t method, double t);
// Where `x` is between two values, on that curve (01227FE0).
double sound_part(float x, float from, float to, uint8_t method);

// From `first` to `last` while `x` goes from `from` to `to`, on that curve (01228060, 012280B0).
double sound_between(float x, float from, float to, float first, float last, uint8_t method);

// UTdSoundNodeADSR 0122A810: the level of a sound over its life.
struct SoundEnvelope {
    uint8_t attack_curve = 0, decay_curve = 0, release_curve = 0;
    bool volume = true, pitch = false;
    float attack = 0.f, decay = 0.f, sustain = 0.f, release = 0.f;  // seconds, a level, seconds: drawn when the sound starts
    // Shortens the release, or takes the decay away, in a sound too short for them.
    void fit(float seconds);
    float at(float time, float seconds) const;
};

// UTdSoundNodeSlowMotion 01229060: the speed of the world changes the sound itself. Both use the curve of the pitch.
struct SoundSlowMotion {
    uint8_t curve = 0;
    bool volume = false, pitch = false;
    float at(float dilation) const;  // the curves of sound_curve in single precision, as this node has its own copy of them
};

// USoundNodeOscillator 00B7E2E0: the level swings around a center while the sound plays.
struct SoundOscillator {
    bool volume = false, pitch = false;
    float amplitude = 0.f, frequency = 0.f, offset = 0.f, center = 0.f;  // drawn when the sound starts
    float at(float played) const;
};

// USoundNodeRandom 00B7EF20. `once`: a child that has played waits until all the others have.
struct SoundRandomMemory {
    std::vector<int32_t> used;
    int32_t count = 0;
};
// `draw` from 0 to 1. The number of a child, also of an empty one.
int sound_random_child(const std::vector<float>& weights, size_t children, SoundRandomMemory* once, float draw);

// UTdSoundNodeRelativePosition 0122B8F0: the sound is beside its actor, or beside the eyes of its actor.
struct SoundPlace {
    bool once = false, eyes = false;
    Vec3 beside{};
    // Kept while the sound plays: the first turn, for `once`.
    bool turned = false;
    Vec3 offset{};
    // `at` and `rotation` are those of the eyes when `eyes` is set. Without an actor `rotation` is null.
    Vec3 place(Vec3 at, const Rot3* rotation);
};

// UTdSoundNodeDuckTrigger 0122B2A0: what a cue asks of the other sounds when it starts.
struct SoundDuck {
    std::vector<int> groups;
    bool others = false;  // all but these
    float level = 1.f, seconds = 0.f;
};

// The mix groups of the sound device, 011C8AE0 to 011C89F0. A cue names its groups in TdSoundNodeMixGroup. Another cue lowers
// some of them for a moment (TdSoundNodeDuckTrigger), and most groups go down in pitch when the world is slow.
class SoundMixGroups {
public:
    struct Group {
        Name name{};
        bool slow = false;                   // follows the speed of the world
        float volume = 1.f, volume_part = 1.f;
        float pitch = 1.f, pitch_part = 1.f;
        float high = 1.f, high_part = 1.f;   // of the high tones
        bool ducked = false;
        float left = 0.f, level = 1.f;       // seconds, and how loud meanwhile
        float volume_goal = 1.f, high_goal = 1.f;
        float volume_rate = 0.f, high_rate = 0.f;
    };
    void load(const Object* device);
    int index(Name name) const;  // 011C8850, -1 when there is none
    // To a level in some seconds, 011C8680 and 011C87B0.
    void fade(int group, float level, float seconds);
    // 011C8890: a lower level replaces the one that runs, another one does not count.
    void duck(int group, float level, float seconds);
    void duck(const SoundDuck& asked);  // 011C8930, 011C89F0
    void add(const std::vector<Name>& names, std::vector<int>& numbers) const;  // a name without a group is left out
    // `seconds` of the player's clock, `dilation` the speed of the world (011C8620, 011C8490).
    void tick(float seconds, float dilation);
    double volume(int group) const { return double(groups[size_t(group)].volume) * groups[size_t(group)].volume_part; }
    double pitch(int group) const { return double(groups[size_t(group)].pitch) * groups[size_t(group)].pitch_part; }
    double high(int group) const { return double(groups[size_t(group)].high) * groups[size_t(group)].high_part; }
    std::vector<Group> groups;
};

// UTdSoundNodeAttenuation 0122B057: a straight fall over the distance at the start.
double sound_distance(Vec3 from, Vec3 to);
float sound_start_level(float nearest, float farthest, float distance);

// USoundNodeAttenuation 00B7DD60: how loud a sound is at a distance, and how much of its high tones is left. Several of
// these nodes over one wave multiply.
struct SoundFalloff {
    bool attenuate = false;
    float radius_min = 0.f, radius_max = 0.f, db_at_max = 0.f;
    int model = 0;  // linear, logarithmic, inverse, reverse logarithmic, natural
    bool low_pass = false;
    float lpf_radius_min = 0.f, lpf_radius_max = 0.f;
    double level(double distance) const;
    float high(double distance) const;
};

// What the nodes on the way to one wave do to it while it plays.
struct SoundLeafNodes {
    std::vector<int> groups;
    bool no_group = false;  // the node names no group that exists: silent (01229328)
    std::vector<SoundEnvelope> envelopes;
    std::vector<float> envelope_seconds;
    std::vector<SoundSlowMotion> slow;
    std::vector<SoundOscillator> oscillators;
    std::optional<SoundPlace> place;
    bool empty() const {
        return groups.empty() && !no_group && envelopes.empty() && slow.empty() && oscillators.empty() && !place;
    }
    void apply(const SoundMixGroups& mix, float played, float dilation, float& volume, float& pitch, float& high) const;
};

// The speed that UTdSoundNodeVelocity reads, 0122BEB9: of the actor, of the listener, of one beside the other, or the number that
// a pawn gives itself (TdPawn.CustomSoundInput).
float sound_speed(uint8_t source, Vec3 actor, Vec3 listener, float input);

// AActor.GetActorEyesViewPoint of the actor of a sound (01227E90).
void sound_eyes(World& world, Object* actor, Vec3& at, Rot3& rotation);
}  // namespace amr
