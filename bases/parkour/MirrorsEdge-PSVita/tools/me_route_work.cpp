#include "me_route_work.h"

#include <cstdlib>
#include <stdexcept>

#include "core/particle_source.h"
#include "core/vm.h"
#include "core/work_counts.h"
#include "core/world.h"

using namespace amr;

namespace {
// perf::RootPhase, in its order
constexpr const char* kPhases[perf::RootCount + 1] = {
    "world", "script", "audio", "animtree", "collision", "kismet", "particle", "ui", "fight", "streaming", "pawn",
    "move", "special", "sight", "focus", "aim", "state", "player", "manager", "pose", "none"};
constexpr const char* kContacts[3] = {"any", "blocking", "clearance"};
static_assert(perf::RootCount == 20, "name the new phase");
}  // namespace

struct RouteWork::Impl {
    std::unique_ptr<FILE, decltype(&std::fclose)> out{nullptr, std::fclose};
    work::Counts now;
    perf::RootTick phases;
    std::unique_ptr<perf::RootTickScope> scope;
    VmStats before;

    // A living bot whose controller has an enemy.
    static int fighters(World& w) {
        int count = 0;
        for (auto* actor : w.actors()) {
            if (!apt::is_a(actor, "TdBotPawn") || !w.is_live(actor)) continue;
            auto* mind = w.get_object(actor, "Controller");
            count += mind && w.get_object(mind, "Enemy") &&
                     apt::property(actor, "Health").as<int>(PropKind::Int) > 0;
        }
        return count;
    }
};

RouteWork::RouteWork(const std::string& table) {
    if (!std::getenv("ME_ROUTE_WORK")) return;
    impl = std::make_unique<Impl>();
    impl->out.reset(std::fopen((table + ".work.tsv").c_str(), "w"));
    if (!impl->out) throw std::runtime_error("cannot open the table of the work");
    auto* out = impl->out.get();
    std::fputs("frame\tcheckpoint\tfighters\tactors\tdraws\tscript_calls\tnative_calls\tscript_steps\tallocations\tsights\toverlaps", out);
    for (const char* kind : {"rays", "boxes"})
        for (const char* contact : kContacts) std::fprintf(out, "\t%s_%s", kind, contact);
    std::fputs("\tpose_plans\tpose_chains\tbones", out);
    for (const char* phase : kPhases) std::fprintf(out, "\tposes_%s", phase);
    std::fputc('\n', out);
}
RouteWork::~RouteWork() { work::counts = nullptr; }

void RouteWork::begin(World& w) {
    if (!impl) return;
    impl->now = {};
    impl->phases = {};
    // The phases say who asks for a pose. RouteCost may have opened them already.
    if (!perf::root_tick) impl->scope = std::make_unique<perf::RootTickScope>(&impl->phases);
    impl->before = w.vm().stats();
    work::counts = &impl->now;
}

void RouteWork::end(World& w, int frame, const std::string& checkpoint, long draws) {
    if (!impl) return;
    work::counts = nullptr;
    impl->scope.reset();
    const auto& n = impl->now;
    const auto& vm = w.vm().stats();
    const auto u = [](uint64_t v) { return static_cast<unsigned long long>(v); };
    auto* out = impl->out.get();
    std::fprintf(out, "%d\t%s\t%d\t%zu\t%ld\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu", frame,
                 checkpoint.empty() ? "-" : checkpoint.c_str(), Impl::fighters(w), w.actors().size(), draws,
                 u(vm.calls - impl->before.calls), u(vm.native_calls - impl->before.native_calls),
                 u(vm.steps - impl->before.steps), u(n.allocations), u(n.sights), u(n.overlaps));
    for (const auto* kind : {n.rays, n.boxes})
        for (int i = 0; i < 3; ++i) std::fprintf(out, "\t%llu", u(kind[i]));
    std::fprintf(out, "\t%llu\t%llu\t%llu", u(n.plans), u(n.chains), u(n.bones));
    for (const auto poses : n.poses) std::fprintf(out, "\t%llu", u(poses));
    std::fputc('\n', out);
}
