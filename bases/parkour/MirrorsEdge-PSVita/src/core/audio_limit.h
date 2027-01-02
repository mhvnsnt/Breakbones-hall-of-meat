#pragma once
#include <cstdint>
#include <vector>

namespace amr {
// The sounds of one cue that play, in the slots of the PC's map (USoundCue.CurrentPlayInstances).
// A new sound takes the slot that was given back last, so the first slot is not always the oldest sound.
class CueVoices {
public:
    // 00B7DA60: counts a sound that starts. Gives back the one that has to stop, or 0. It can be the new one.
    uint64_t play(uint64_t sound, float now, int most, float time_to_live, int never_above) {
        Slot* own = nullptr;
        for (auto& s : slots_)
            if (s.sound == sound) own = &s;
        if (!own && !free_.empty()) {
            own = &slots_[free_.back()];
            free_.pop_back();
        } else if (!own) own = &slots_.emplace_back();
        *own = {sound, now};
        const int count = playing();
        if (count <= most) return 0;
        const Slot* first = slots_.data();
        while (!first->sound) ++first;
        return now - first->start > time_to_live || count > never_above ? first->sound : 0;
    }
    // 00B7A6B0
    void end(uint64_t sound) {
        for (size_t i = 0; i < slots_.size(); ++i)
            if (sound && slots_[i].sound == sound) {
                slots_[i].sound = 0;
                free_.push_back(uint32_t(i));
                return;
            }
    }
    uint64_t slot(size_t i) const { return i < slots_.size() ? slots_[i].sound : 0; }
    int playing() const { return int(slots_.size() - free_.size()); }

private:
    struct Slot {
        uint64_t sound = 0;
        float start = 0.f;
    };
    std::vector<Slot> slots_;
    std::vector<uint32_t> free_;
};
}  // namespace amr
