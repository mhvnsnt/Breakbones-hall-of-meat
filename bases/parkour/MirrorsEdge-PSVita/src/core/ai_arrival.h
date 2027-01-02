// Several factories of men can fire in the same tick. The PC makes all their
// men in that tick and keeps them hidden for eleven more. Here the work can be
// spread over those hidden ticks. All men still appear in the tick of the PC.
#pragma once

#include <vector>

#include "vm.h"

namespace amr {

enum class AiArrival {
    Together,    // as on the PC
    OnePerTick,  // the others wait, and run more of their setup per tick later
    Stages,      // and each man is made in parts, over several ticks
};
// A value of the platform, for each game. ME_AI_ARRIVAL=0, 1 or 2 on the host,
// ai_arrival_1.flag or ai_arrival_2.flag on the console.
extern AiArrival ai_arrival;

// One man of a factory, from the wish to make him until he is complete. This is
// the only place that knows the men who are not complete: what can end a wave
// asks here for them.
struct Arrival {
    enum Part {
        Make,     // the object with its components and its tree. Nothing lists it.
        Build,    // the tree is set up
        Enter,    // a place in the world of this tick, and his start scripts
        Control,  // his controller takes him
        Setup,    // the factory has him: DeferState
    };
    const Object* op = nullptr;
    Object* pawn = nullptr;
    int start = 0;  // the tick in which the PC makes him
    int make = 0, build = 0, enter = 0;  // the ticks of his parts here
    int late = 0;   // steps of the setup to catch up
    Part part = Make;
    Vec3 at{};      // where he entered
    int point = 0;
    bool listed = false;  // the world knows him
    // bCollideWorld, bHidden, bStasis, bInitializing after his start scripts
    bool flags[4] = {};
    bool ended = false;
};

class ArrivalQueue {
public:
    // The setup of a man after his own template has four steps at least. One
    // of them stays for the tick he appears in.
    static constexpr int kMostLate = 3;
    // Ticks between the creation of a man and his appearance. They pace the
    // stages. The steps of the setup decide when it ends.
    static constexpr int kHidden = 11;
    // Men of one tick whose places in time are looked for. The others come last.
    static constexpr size_t kPlanned = 8;

    // OnePerTick. The factory `op` wants to make a man now. True: next tick.
    bool waits(const Object* op, int tick);
    void made(int tick) { last_ = tick; }

    // Stages. The man of `op`, a new one if it has none.
    Arrival& man_of(const Object* op, int tick);
    Arrival* find(const Object* op);
    // Does the next part of this man come in this tick?
    static bool due(const Arrival& man, int tick);

    // One more step of the setup in this tick, for one tick of waiting. `step`
    // counts those of this tick, `own`: the template of the pawn is not done.
    bool catches_up(const Object* op, int tick, int step, bool own);

    // The steps he is still behind the PC, one for each tick.
    int late(const Object* op) const;

    // The men of a respawn are gone. A factory that waited ends, like one whose
    // man was taken during his setup.
    void end_all();
    void end(const Object* op);
    bool ended(const Object* op) const;
    void forget(const Object* op);
    template<class Gone>
    void forget_if(const Gone& gone) {
        for (size_t i = rows_.size(); i-- > 0;)
            if (gone(rows_[i])) rows_.erase(rows_.begin() + std::ptrdiff_t(i));
    }
    const std::vector<Arrival>& men() const { return rows_; }

    // Men whom the PC would have by now, and those of them before `op`.
    int to_come(const Object* op = nullptr) const;

private:
    void plan(int tick);
    int limit_ = 0;  // the worst tick of the last plan

    std::vector<Arrival> rows_;  // few: the factories of one wave
    int last_ = -1;
};

}  // namespace amr
