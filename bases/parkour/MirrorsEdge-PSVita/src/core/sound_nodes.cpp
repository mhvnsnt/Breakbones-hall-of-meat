#include "sound_nodes.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "detmath.h"
#include "particle_source.h"
#include "props.h"
#include "ue_math.h"
#include "world.h"

namespace amr {
double sound_curve(uint8_t method, double t) {
    switch (method) {
    case 1: return ((double(3.55f) - t * double(2.7f)) * t * t + double(.15f)) * t;
    case 2: return t * t;
    case 3: return (2. - t) * t;
    default: return t;
    }
}

double sound_part(float x, float from, float to, uint8_t method) {
    if (from == to) return from;
    const float t = (x - from) / (to - from);
    return sound_curve(method, t >= 0.f ? std::min(t, 1.f) : 0.f);
}

double sound_between(float x, float from, float to, float first, float last, uint8_t method) {
    if (first == last) return first;
    return sound_part(x, from, to, method) * (double(last) - double(first)) + double(first);
}

void SoundEnvelope::fit(float seconds) {
    if (!(release + attack + decay > seconds)) return;
    if (seconds >= attack + decay) release = seconds - attack - decay;
    else if (seconds > attack) {
        decay = 0.f;
        sustain = 1.f;
        release = seconds - attack;
    }
}

float SoundEnvelope::at(float time, float seconds) const {
    if (time > seconds) return 0.f;
    if (attack > time) return float(sound_part(time, 0.f, attack, attack_curve));
    const float decayed = decay + attack;
    if (decayed > time) return float(sound_between(time, attack, decayed, 1.f, sustain, decay_curve));
    if (release > seconds - time && release != 0.f) return float(sound_between(time, seconds - release, seconds, sustain, 0.f, release_curve));
    return sustain;
}

float SoundSlowMotion::at(float t) const {
    switch (curve) {
    case 1: return ((3.55f - t * 2.7f) * t * t + .15f) * t;
    case 2: return t * t;
    case 3: return (2.f - t) * t;
    default: return t;
    }
}

Vec3 SoundPlace::place(Vec3 at, const Rot3* rotation) {
    if (!once || !turned) {
        turned = true;
        const float length = std::sqrt(beside.x * beside.x + beside.y * beside.y + beside.z * beside.z);
        offset = {};
        if (length > 0.f && rotation) {
            // 004A0D70, with its order of the products.
            const UeMath& m = UeMath::get();
            const float sr = m.sin_u(rotation->roll), sp = m.sin_u(rotation->pitch), sy = m.sin_u(rotation->yaw);
            const float cr = m.cos_u(rotation->roll), cp = m.cos_u(rotation->pitch), cy = m.cos_u(rotation->yaw);
            const float x[] = {cy * cp, cp * sy, sp};
            const float y[] = {cy * sp * sr - cr * sy, sy * sp * sr + cy * cr, -(cp * sr)};
            const float z[] = {-(cy * cr * sp + sy * sr), cy * sr - cr * sy * sp, cp * cr};
            const auto part = [&](int k) { return z[k] * beside.z + y[k] * beside.y + x[k] * beside.x; };
            offset = {part(0), part(1), part(2)};
        } else if (length > 0.f && eyes) {
            offset = beside;  // 0122B9C2: without an actor the turn of the eyes is zero
        }
    }
    return {at.x + offset.x, at.y + offset.y, at.z + offset.z};
}

void SoundMixGroups::load(const Object* device) {
    groups.clear();
    const auto rows = apt::property(device, "MixGroups");
    for (int i = 0; i < rows.array().num; ++i) {
        const auto row = rows.element(i);
        const Name name = row.field("GroupName").as<Name>(PropKind::Name);
        if (index(name) >= 0) continue;
        Group g;
        g.name = name;
        g.slow = row.field("SloMo").flag(true);
        g.volume = g.volume_goal = row.field("Volume").as<float>(PropKind::Float);
        g.pitch = row.field("Pitch").as<float>(PropKind::Float);
        g.high = g.high_goal = row.field("LowPass").as<float>(PropKind::Float);
        groups.push_back(g);
    }
}

int SoundMixGroups::index(Name name) const {
    for (size_t i = 0; i < groups.size(); ++i)
        if (groups[i].name == name) return int(i);
    return -1;
}

void SoundMixGroups::fade(int group, float level, float seconds) {
    auto& g = groups[size_t(group)];
    const auto to = [&](float& now, float& goal, float& rate) {
        goal = level;
        rate = seconds > 0.f && level != now ? (level - now) / seconds : 0.f;
        if (!(seconds > 0.f) || level == now) now = level;
    };
    to(g.volume, g.volume_goal, g.volume_rate);
    to(g.high, g.high_goal, g.high_rate);
}

void SoundMixGroups::duck(int group, float level, float seconds) {
    auto& g = groups[size_t(group)];
    if (g.ducked && !(g.level > level)) return;
    g.ducked = true;
    g.level = level;
    g.left = seconds;
}

void SoundMixGroups::duck(const SoundDuck& asked) {
    if (!(1.f > asked.level)) return;  // 0122B4FD
    const auto& chosen = asked.groups;
    for (int i = 0; i < int(groups.size()); ++i)
        if ((std::find(chosen.begin(), chosen.end(), i) != chosen.end()) != asked.others) duck(i, asked.level, asked.seconds);
}

void SoundMixGroups::add(const std::vector<Name>& names, std::vector<int>& numbers) const {
    for (const Name name : names)
        if (const int group = index(name); group >= 0) numbers.push_back(group);
}

double sound_distance(Vec3 from, Vec3 to) {
    const double x = double(to.x) - from.x, y = double(to.y) - from.y, z = double(to.z) - from.z;
    return std::sqrt(x * x + y * y + z * z);
}

double SoundFalloff::level(double distance) const {
    if (!attenuate) return 1.;
    // Node +4c selects linear/log/inverse/reverse-log (00B7DF15..00B7E06E) or natural (00B7E073, dB +88). The curves with a
    // logarithm take the distance as it is, the others and the two ends round it.
    const float d = float(distance);
    if (d >= radius_max) return 0.;
    if (d <= radius_min) return 1.;
    const double nearest = radius_min, farthest = radius_max;
    const double scale = radius_min == 0.f ? .25 : -1. / std::log(nearest / farthest);
    if (model == 1) return float(std::min(1., -std::log(distance / farthest) * scale));
    if (model == 2) return std::min(1.f, .02f / (d / radius_max) * (radius_min == 0.f ? 1.f : radius_max / radius_min));
    if (model == 3) return float(std::max(0., 1. - std::log(1. / (1. - distance / farthest)) * scale));
    if (model == 4) return std::pow(10., (distance - nearest) / (farthest - nearest) * db_at_max * double(.05f));
    return 1.f - (d - radius_min) / (radius_max - radius_min);
}

float SoundFalloff::high(double distance) const {
    if (!low_pass) return 1.f;
    const float d = float(distance);
    if (d >= lpf_radius_max) return 0.f;
    if (d <= lpf_radius_min) return 1.f;
    return 1.f - (d - lpf_radius_min) / (lpf_radius_max - lpf_radius_min);
}

float sound_start_level(float nearest, float farthest, float distance) {
    if (distance >= farthest) return 0.f;
    return distance > nearest ? 1.f - (distance - nearest) / (farthest - nearest) : 1.f;
}

void SoundMixGroups::tick(float seconds, float dilation) {
    const float dt = dilation * seconds;
    for (auto& g : groups) {
        const auto go = [&](float& now, float goal, float& rate) {
            if (goal == now) return;
            now = rate * dt + now;
            if ((goal > now && rate <= 0.f) || (now > goal && rate >= 0.f)) {
                now = goal;
                rate = 0.f;
            }
        };
        go(g.volume, g.volume_goal, g.volume_rate);
        go(g.high, g.high_goal, g.high_rate);
        if (g.ducked) {
            g.left -= dt;
            if (g.left > 0.f) {
                // The last second climbs back, whatever the length.
                if (1.f > g.left) g.level = (1.f - g.level) / g.left * dt + g.level;
            } else {
                g.left = 0.f;
                g.ducked = false;
                g.level = 1.f;
            }
            g.volume_part = g.high_part = g.level;
        } else {
            g.volume_part = g.high_part = 1.f;
        }
        g.pitch_part = g.slow ? dilation : 1.f;
    }
}

void SoundLeafNodes::apply(const SoundMixGroups& mix, float played, float dilation, float& volume, float& pitch, float& high) const {
    if (no_group) volume = 0.f;
    for (int group : groups) {
        if (size_t(group) >= mix.groups.size()) continue;  // a number of an older list of groups
        pitch = float(mix.pitch(group) * pitch);
        volume = float(mix.volume(group) * volume);
        high = float(mix.high(group) * high);
    }
    for (size_t i = 0; i < envelopes.size(); ++i) {
        const float level = envelopes[i].at(played, envelope_seconds[i]);
        if (envelopes[i].volume) volume *= level;
        if (envelopes[i].pitch) pitch *= level;
    }
    for (const auto& node : slow) {
        if (node.pitch) pitch *= node.at(dilation);
        if (node.volume) volume *= node.at(dilation);
    }
    for (const auto& node : oscillators) {
        const float level = node.at(played);
        if (node.volume) volume *= level;
        if (node.pitch) pitch *= level;
    }
}

float SoundOscillator::at(float played) const {
    return float(detmath::sin_double(double(played) * frequency * 3.14159265358979323846 + offset) * amplitude + center);
}

int sound_random_child(const std::vector<float>& weights, size_t children, SoundRandomMemory* once, float draw) {
    if (once) once->used.resize(children, 0);  // 00B77DF0
    const auto spent = [&](size_t i) { return once && i < once->used.size() && once->used[i] == 1; };
    float all = 0.f;
    for (size_t i = 0; i < weights.size(); ++i)
        if (!spent(i)) all += weights[i];
    float left = draw * all;
    int pick = 0;
    for (size_t i = 0; i < children && i < weights.size(); ++i) {
        if (!(weights[i] < left) && !spent(i)) {
            pick = int(i);
            if (once) once->used[i] = 1, ++once->count;
            break;
        }
        left -= weights[i];  // of a child that waits too
    }
    if (once && !once->used.empty() && once->count >= int(once->used.size())) {
        // The one that plays now stays marked, so it does not play twice in a row.
        std::fill(once->used.begin(), once->used.end(), 0);
        once->used[size_t(pick)] = 1;
        once->count = 1;
    }
    return pick;
}

float sound_speed(uint8_t source, Vec3 actor, Vec3 listener, float input) {
    if (source == 3) return input;
    if (source == 2) return sound_distance(actor, listener);  // the length of the difference
    return sound_distance({}, source == 0 ? actor : listener);
}

void sound_eyes(World& world, Object* actor, Vec3& at, Rot3& rotation) {
    at = world.get_vec(actor, "Location");
    rotation = world.get_rot(actor, "Rotation");
    world.event_parms(actor, "GetActorEyesViewPoint",
                      [&](Function* fn, uint8_t* args) {
                          for (Property* p : fn->own_props) {
                              if (!(p->prop_flags & CPF_Parm)) continue;
                              if (p->name == names().make("out_Location")) std::memcpy(args + p->offset, &at, sizeof at);
                              if (p->name == names().make("out_Rotation")) std::memcpy(args + p->offset, &rotation, sizeof rotation);
                          }
                      },
                      [&](Function* fn, const uint8_t* args) {
                          for (Property* p : fn->own_props) {
                              if (!(p->prop_flags & CPF_Parm)) continue;
                              if (p->name == names().make("out_Location")) std::memcpy(&at, args + p->offset, sizeof at);
                              if (p->name == names().make("out_Rotation")) std::memcpy(&rotation, args + p->offset, sizeof rotation);
                          }
                      });
}
}  // namespace amr
