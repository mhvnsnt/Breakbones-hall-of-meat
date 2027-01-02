#pragma once
#include <initializer_list>
#include <stdexcept>
#include <string>

#include "core/kismet.h"
#include "core/matinee.h"
#include "core/world.h"

namespace amr {
// A chapter opens with a camera scene that locks the input on the first tick, here and on the PC. The
// tutorial gives it back at tick 452 of a 30 Hz run: me_tutorial_opening_returns_the_input_when_the_pc_does.
// A test of one move does not play that scene. Call this between the start and the first tick: the named
// actions of the opening then leave the input alone, and everything else runs as in the game.
inline void me_keep_input_in_opening(World& w, const std::string& sequence, std::initializer_list<const char*> actions) {
    for (const char* action : actions) {
        auto* op = w.linker().find(sequence + "." + action);
        if (!op || !w.get_bool(op, "bCallHandler")) throw std::runtime_error("missing " + sequence + "." + action);
        w.set_bool(op, "bCallHandler", false);
    }
}

inline void me_keep_tutorial_input(World& w) {
    me_keep_input_in_opening(w, "Tutorial_p.TheWorld.PersistentLevel.Main_Sequence",
                             {"SeqAct_TdDisablePlayerInput_5", "SeqAct_TdEnablePlayerInput_1"});
    // The camera of the pan would hold her view for the same 450 ticks. A look at a target starts from the view
    // (TdMove.UpdateViewRotation), so a jump in that time, which no player can make, would turn her another way.
    if (w.kismet() && w.kismet()->matinee()) w.kismet()->matinee()->directed_player = nullptr;
}

// Edge_Start is a cutscene. The input comes back with After_Intro, elsewhere.
inline void me_keep_story_input(World& w) {
    me_keep_input_in_opening(w, "Edge_p.TheWorld.PersistentLevel.Main_Sequence", {"SeqAct_TdDisablePlayerInput_4"});
}
} // namespace amr
