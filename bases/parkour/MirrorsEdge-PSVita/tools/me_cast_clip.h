#pragma once
#include "core/anim.h"
#include "core/names.h"

namespace amr {

// The sequence of `set` that a node asks for. A clip keeps its name as text, and a cooked name keeps "_90" as a number
// apart ("Windy", 91), so the two are compared as texts.
inline const AnimSequence* me_cast_clip(const AnimSet& set, const Name& wanted) {
    const auto text = names().str(wanted);
    for (const auto& clip : set.sequences)
        if (same_name(clip.name, text)) return &clip;
    return nullptr;
}

}  // namespace amr
