#include "ai_arrival.h"

#include <algorithm>
#include <cstdlib>

#include "host_checks.h"

namespace amr {

#if !ME_HOST_CHECKS
AiArrival ai_arrival = AiArrival::Together;
#else
AiArrival ai_arrival = [] {
    const char* value = std::getenv("ME_AI_ARRIVAL");
    return value && *value == '1' ? AiArrival::OnePerTick
         : value && *value == '2' ? AiArrival::Stages : AiArrival::Together;
}();
#endif

namespace {
// What the parts of a man cost, in tenths of a millisecond on the console,
// computed from host instructions. His weapons come two ticks after he
// enters, with the third step of his setup.
constexpr int kMake = 46, kBuild = 35, kEnter = 100, kControl = 35, kWeapons = 95;
// The last tick that a man can enter in: his weapons and the rest of his setup
// come before he appears.
constexpr int kLast = ArrivalQueue::kHidden - 3, kTicks = kLast + 3;

// The parts of men who begin in one tick, each in a tick of its own as far as
// possible.
struct Plan {
    struct Man { int make, build, enter; };
    int load[kTicks] = {}, limit = 0, steps = 0;
    Man men[ArrivalQueue::kPlanned] = {};
    size_t count = 0, made = 0;  // the first `made` have their tree

    bool put(int at, int cost) { return (load[at] += cost) <= limit; }
    bool place_parts(int first) {
        for (size_t i = made; i < count; ++i) {
            int at = first;
            for (const int cost : {kMake, kBuild}) {
                while (at <= men[i].enter && load[at] + cost > limit) ++at;
                if (at > men[i].enter) return false;
                load[at] += cost;
                (cost == kMake ? men[i].make : men[i].build) = at;
            }
        }
        return true;
    }
    bool place(size_t man, int from, int first) {
        if (man == count) {
            const auto before = *this;
            if (place_parts(first)) return true;
            *this = before;
            return false;
        }
        for (int at = from; at <= kLast && steps < 4000; ++at) {
            const auto before = *this;
            ++steps;
            men[man].enter = at;
            if ((put(at, kEnter) & put(at + 1, kControl) & put(at + 2, kWeapons)) && place(man + 1, at, first)) return true;
            const int used = steps;
            *this = before;
            steps = used;
        }
        return false;
    }
};
}  // namespace

Arrival* ArrivalQueue::find(const Object* op) {
    for (auto& row : rows_) if (row.op == op) return &row;
    return nullptr;
}

bool ArrivalQueue::waits(const Object* op, int tick) {
    auto* row = find(op);
    if (row && row->part == Arrival::Setup) forget(op), row = nullptr;  // his last man
    if (ai_arrival == AiArrival::Together || last_ != tick || (row && row->late >= kMostLate)) {
        if (row) row->part = Arrival::Setup;
        return false;
    }
    if (!row) {
        rows_.push_back({});
        row = &rows_.back();
        row->op = op;
        row->start = tick;
    }
    ++row->late;
    return true;
}

// All men of this tick, again for each one more. They enter in the order of
// their factories: the scripts of a squad give parts by that order. The best
// plan is the one with the lowest worst tick.
void ArrivalQueue::plan(int tick) {
    std::vector<Arrival*> men;
    for (auto& row : rows_) if (row.start == tick && row.part <= Arrival::Enter) men.push_back(&row);
    Plan start;
    const auto book = [&](int at, int cost) {
        if (at >= tick && at < tick + kTicks) start.load[at - tick] += cost;
    };
    for (const auto& row : rows_) {
        const bool open = row.start == tick;
        if (!open || row.part > Arrival::Make) book(row.make, kMake);
        if (!open || row.part > Arrival::Build) book(row.build, kBuild);
        if (!open) book(row.enter, kEnter), book(row.enter + 1, kControl), book(row.enter + 2, kWeapons);
    }
    start.count = std::min(men.size(), kPlanned);
    while (start.made < start.count && men[start.made]->part == Arrival::Enter) ++start.made;
    // Those before the last one have had their turn in this tick.
    const int first = men.size() > 1 ? 1 : 0;
    auto best = start;
    // One man more never makes the worst tick lighter.
    for (best.limit = men.size() > 1 ? limit_ : kEnter; best.limit < 2000; best.limit += 10) {
        auto next = start;
        next.limit = best.limit;
        if (!next.place(0, 1, first)) continue;
        best = next;
        break;
    }
    const bool found = best.limit < 2000;
    limit_ = found ? best.limit : kEnter;
    for (size_t i = 0; i < men.size(); ++i) {
        auto& man = *men[i];
        const Plan::Man at = found && i < best.count ? best.men[i] : Plan::Man{kLast, kLast, kLast};
        man.enter = tick + at.enter;
        if (man.part <= Arrival::Make) man.make = tick + at.make;
        if (man.part <= Arrival::Build) man.build = tick + at.build;
    }
}

Arrival& ArrivalQueue::man_of(const Object* op, int tick) {
    if (auto* row = find(op)) {
        if (row->part != Arrival::Setup) return *row;
        forget(op);
    }
    Arrival man;
    man.op = op;
    man.start = tick;
    rows_.push_back(man);
    plan(tick);
    return rows_.back();
}

bool ArrivalQueue::due(const Arrival& man, int tick) {
    return tick >= (man.part == Arrival::Make ? man.make : man.part == Arrival::Build ? man.build : man.enter);
}

bool ArrivalQueue::catches_up(const Object* op, int tick, int step, bool own) {
    auto* row = find(op);
    if (!row || row->part != Arrival::Setup || row->late <= 0) return false;
    if (ai_arrival == AiArrival::Stages) {
        // His weapons come with the third step. The light ones after them wait
        // for the next tick when there is one.
        if (tick == row->enter + 2 && step >= 3 && tick < row->start + kHidden - 1) return false;
    } else if (own) {
        return false;
    }
    if (!--row->late) forget(op);
    return true;
}

int ArrivalQueue::late(const Object* op) const {
    for (const auto& row : rows_) if (row.op == op && row.part == Arrival::Setup) return row.late;
    return 0;
}

void ArrivalQueue::end_all() {
    for (auto& row : rows_) row.ended = row.part != Arrival::Setup;
}

void ArrivalQueue::end(const Object* op) {
    if (auto* row = find(op)) row->pawn = nullptr, row->ended = true;
}

bool ArrivalQueue::ended(const Object* op) const {
    return std::any_of(rows_.begin(), rows_.end(), [&](const Arrival& row) { return row.op == op && row.ended; });
}

void ArrivalQueue::forget(const Object* op) {
    forget_if([&](const Arrival& row) { return row.op == op; });
}

int ArrivalQueue::to_come(const Object* op) const {
    int men = 0;
    for (const auto& row : rows_) {
        if (row.op == op) break;
        men += row.part != Arrival::Setup && !row.ended;
    }
    return men;
}

}  // namespace amr
