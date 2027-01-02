// Stands for the runtime of an animation tree in the functions that only start a clip or ask for the running one.
// Without `sequence_of` the calls go to the real runtime.
#pragma once
#include "core/animtree.h"
#include "core/world.h"
#include <functional>

namespace pcbench {
struct SlotTree {
    amr::AnimTreeRuntime* tree = nullptr;
    static std::function<amr::Object*(amr::Object* slot)> sequence_of;
    static std::function<bool(amr::Object* slot, amr::Name clip, float rate, float in, float out, bool loop, bool over)> play;

    static SlotTree* find(amr::World& w, amr::Object* node) {
        static SlotTree here;
        here.tree = amr::animtree_runtime_for_object(w, node);
        return here.tree || sequence_of ? &here : nullptr;
    }
    amr::Object* custom_sequence(amr::Object* slot) { return sequence_of ? sequence_of(slot) : tree->custom_sequence(slot); }
    amr::Object* find_sequence(amr::Name clip) { return tree->find_sequence(clip); }
    bool play_custom_anim(amr::Object* slot, amr::Name clip, float rate, float in, float out, bool loop, bool over, float start) {
        return play ? play(slot, clip, rate, in, out, loop, over) : bool(tree->play_custom_anim(slot, clip, rate, in, out, loop, over, start));
    }
    void set_position(amr::Object* seq, float at, bool notify) { tree->set_position(seq, at, notify); }
    float playback_length(amr::Object* seq) { return tree->playback_length(seq); }
    template<class... A> auto set_active_move(A... a) { return tree->set_active_move(a...); }
    template<class... A> auto set_active_child(A... a) { return tree->set_active_child(a...); }
};
}  // namespace pcbench
