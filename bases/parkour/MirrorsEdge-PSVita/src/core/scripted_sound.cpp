#include "scripted_sound.h"

#include <vector>

#include "particle_source.h"

namespace amr {
void VolumeRamp::adjust(float now, float seconds, float level) {
    if (!(seconds >= 0.f)) return;
    start = now;
    stop = now + seconds;
    target = level;
}

float VolumeRamp::at(float now) {
    if (now > stop) return from = target;
    if (from == target) return 1.f;  // as the PC, whatever the level is
    const float size = from > target ? from - target : target - from;
    float moved = (now - start) / (stop - start) * size;
    moved = !(moved >= 0.f) ? 0.f : moved > 1.f ? 1.f : moved;
    return from > target ? from - moved : from + moved;
}

void HighRamp::adjust(float now, float seconds, float to) {
    if (to == level || !(seconds >= 0.f)) return;
    start = now;
    stop = now + seconds;
    target = to;
}

float HighRamp::at(float now) {
    if (now > stop) return level = target;
    const float way = (now - start) / (stop - start);
    const auto part = [&](float size) {
        const float moved = way * size;
        return !(moved >= 0.f) ? 0.f : moved > 1.f ? 1.f : moved;
    };
    level = target > level ? level + part(target - level) : level - part(level - target);
    start = now;
    return level;
}

bool SoundOcclusion::due(float now, float max_audible_distance) {
    if (!(interval > 0.f) || !(double(now) - double(checked) > double(interval))) return false;
    if (max_audible_distance == 524288.f) return false;  // heard everywhere
    checked = now;
    return true;
}

bool SoundOcclusion::saw(bool blocked) {
    if (blocked == occluded) return false;
    occluded = blocked;
    return true;
}

float longest_wave(const Object* cue) {
    float longest = 0.f;
    std::vector<const Object*> left{apt::property(cue, "FirstNode").object()};
    while (!left.empty()) {
        const Object* node = left.back();
        left.pop_back();
        if (!node) continue;
        if (apt::is_a(node, "SoundNodeWave")) {
            const float length = apt::property(node, "Duration").as<float>(PropKind::Float);
            if (length > longest) longest = length;
        }
        const auto children = apt::property(node, "ChildNodes");
        for (int i = 0; i < children.array().num; ++i) left.push_back(children.element(i).object());
    }
    return longest;
}
}  // namespace amr
