// The music of the levels: the track of each SeqAct_CrossFadeMusicTracks.
//
// On the PC the action holds the component that plays its track (CurrPlayingTrack, +0xfc). A new track, a fade and a
// volume change act on that component only. Here a record for each action does the same.
#include <algorithm>
#include <limits>

#include "audio_runtime.h"
#include "linker.h"
#include "world.h"

namespace amr {
namespace {
template <class Tracks>
auto track_of(Tracks& tracks, const Object* op) {
    return std::find_if(tracks.begin(), tracks.end(), [&](const auto& track) { return op && track.op == op; });
}

// The way of a fade, 0 to 1. A fade without length gives 0 in the update in which it begins.
float part(float time, float start, float stop, float height) {
    const float way = (time - start) / (stop - start) * height;
    return way >= 0.f ? std::min(way, 1.f) : 0.f;
}
}  // namespace

float AudioRuntime::MusicVolume::next(float dt) {
    if (!fresh) time += dt;  // 0x00b6f598
    fresh = false;
    const float in = in_stop >= time ? part(time, 0.f, in_stop, in_level) : in_level;  // 0x00b6fad1
    float out = out_level;                                                             // 0x00b65b30
    if (out_stop >= time)
        out = out_level < 1.f ? 1.f - part(time, out_start, out_stop, 1.f - out_level)
                              : 1.f + part(time, out_start, out_stop, out_level - 1.f);
    // 0x00b65c20. The next change begins where the last one ended. A change to the level it has already is full volume
    // while it lasts: the PC compares for less and for more only.
    float adjust = 1.f;
    if (adjust_stop < time)
        adjust = adjust_from = adjust_level;
    else if (adjust_from > adjust_level)
        adjust = adjust_from - part(time, adjust_start, adjust_stop, adjust_from - adjust_level);
    else if (adjust_from < adjust_level)
        adjust = adjust_from + part(time, adjust_start, adjust_stop, adjust_level - adjust_from);
    return in * out * adjust;
}

// 0x00fbb39b: a component with a cue. A track that has ended counts until the next collection.
bool AudioRuntime::music_has_track(const Object* op) const { return track_of(music_, op) != music_.end(); }

// 0x00fba810 compares the names of the two cues.
bool AudioRuntime::music_plays(const Object* op, const Object* cue) const {
    const auto it = track_of(music_, op);
    return it != music_.end() && cue && it->cue == cue->path();
}

// 0x00fbb3cc and 0x00fbb4be.
void AudioRuntime::music_queued(const Object* op) {
    last_music_ = op;
    last_music_left_ = false;
}

// 0x00fba8c0. The new track brings the time in which the old one goes.
void AudioRuntime::music_start(Object* op, Object* cue, const MusicFade& fade) {
    if (!op || !cue || music_plays(op, cue)) return;
    MusicTrack track{op, false, cue->path(), start_cue(cue, nullptr, nullptr, nullptr, nullptr, 1.f, 1.f, false, false,
                                                       "SeqAct_PlayMusic"), {}, 1.f};
    if (fade.in_time >= 0.f) {
        track.volume.in_stop = fade.in_time;
        track.volume.in_level = fade.in_level;
    }
    music_fade_out(op, fade.out_time, fade.out_level);
    if (auto old = track_of(music_, op); old != music_.end()) old->op = nullptr;
    music_.push_back(std::move(track));
}

// 0x00b6fe70. The fade begins at the full volume of the track, also when another fade was on its way.
void AudioRuntime::music_fade_out(const Object* op, float duration, float level) {
    const auto it = track_of(music_, op);
    if (it == music_.end()) return;
    if (duration <= 0.f) {
        mixer_.stop(it->instance);
        return;
    }
    it->volume.out_start = it->volume.time;
    it->volume.out_stop = it->volume.time + duration;
    it->volume.out_level = level;
}

// 0x00b65e40.
void AudioRuntime::music_adjust(const Object* op, float duration, float level) {
    const auto it = track_of(music_, op);
    if (it == music_.end() || duration < 0.f) return;
    it->volume.adjust_start = it->volume.time;
    it->volume.adjust_stop = it->volume.time + duration;
    it->volume.adjust_level = level;
}

// A fade ends the track at its end, whatever its level (0x00b6fcb4). A track at volume 0 goes on, but our mixer ends a
// voice that goes to 0, so it gets the smallest volume there is.
void AudioRuntime::update_music(float dt) {
    for (size_t i = 0; i < music_.size(); ++i) {
        auto& track = music_[i];
        if (!bindings_.count(track.instance)) continue;
        const float volume = std::max(track.volume.next(dt), std::numeric_limits<float>::min());
        if (track.volume.over()) {
            mixer_.stop(track.instance);
        } else if (volume != track.heard) {
            mixer_.fade(track.instance, track.volume.time > 0.f ? dt : 0.f, volume);
            track.heard = volume;
        }
    }
    music_.erase(std::remove_if(music_.begin(), music_.end(), [&](const MusicTrack& track) {
        return !track.op && !bindings_.count(track.instance);
    }), music_.end());
}

// The end of a component with bAutoDestroy marks it (0x00b6f3d3), and the collection writes None where it was
// referred to. What nobody refers to stops.
void AudioRuntime::collect_music() {
    std::vector<uint32_t> stop;
    music_.erase(std::remove_if(music_.begin(), music_.end(), [&](const MusicTrack& track) {
        if (!bindings_.count(track.instance)) return true;
        if (!track.last || last_music_left_) return false;
        stop.push_back(track.instance);
        return true;
    }), music_.end());
    for (const uint32_t id : stop) mixer_.stop(id);
}

// RemoveFromWorld (0x00b85110) stops no sound. WorldInfo.LastMusicAction still refers to the last action that got a
// track, so this one plays on until another action gets one. The others go with their action.
void AudioRuntime::music_level_leaves(const ObjectSet& removed) {
    std::vector<uint32_t> stop;
    for (auto& track : music_) {
        if (!track.op || !removed.count(const_cast<Object*>(track.op))) continue;
        track.last = track.op == last_music_;
        track.op = nullptr;
        const auto voice = bindings_.find(track.instance);
        if (voice == bindings_.end()) continue;
        if (track.last) voice->second.cue = nullptr;
        else stop.push_back(track.instance);
    }
    for (const uint32_t id : stop) mixer_.stop(id);
    if (last_music_ && removed.count(const_cast<Object*>(last_music_))) {
        last_music_ = nullptr;
        last_music_left_ = true;
    }
}

// The track of an action that stays. Its cue can leave: the component holds it, and 0x00b85110 stops no sound.
bool AudioRuntime::music_plays_on(uint32_t instance) const {
    return std::any_of(music_.begin(), music_.end(), [&](const MusicTrack& track) { return track.op && track.instance == instance; });
}

void audio_collect_music(const World& world) {
    auto* audio = audio_instance();
    if (audio && audio->owns_world(world)) audio->collect_music();
}

}  // namespace amr
