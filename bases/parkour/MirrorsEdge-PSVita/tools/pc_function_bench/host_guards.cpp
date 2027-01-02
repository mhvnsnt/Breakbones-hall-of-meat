// The guards: functions of ours that no script calls.
#include "core/me_ai.h"
#include "core/me_navigation.h"
#include "core/me_path_fields.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
// The latent action that runs, as the state of the controller holds it.
void latent(Bench& b) {
    auto& state = b.vm.state_of(b.object("self"));
    state.latent_id = int32_t(b.loose("latent"));
    if (state.latent_id) state.latent = [](float) { return false; };
    else state.latent = nullptr;
}

const pcbench::Register distance("route_distance", [](Bench& b) {
    return [&b] {
        // Ours also does what the caller does with the answer.
        auto* self = b.object("self");
        const float before = b.world.get_float(self, "fCurrentRouteDistance");
        me_update_route_distance(b.world, self);
        b.number("ret") = b.world.get_float(self, "fCurrentRouteDistance");
        b.world.set_float(self, "fCurrentRouteDistance", before);
    };
});

const pcbench::Register flags("move_flags", [](Bench& b) {
    return [&b] { b.loose("ret") = uint32_t(path::capabilities(b.world, b.object("self"))); };
});

const pcbench::Register anchor("set_anchor", [](Bench& b) {
    return [&b] { me_set_bot_anchor(b.world, b.object("self"), b.object("node")); };
});

const pcbench::Register suppress("suppression", [](Bench& b) {
    auto* self = b.object("self");
    Function* fn = b.world.linker().find_function(self->cls, names().make("OkToLaySuppressionFire"));
    return [&b, self, fn] {
        latent(b);
        std::vector<uint8_t> parms(size_t(std::max(1, fn->props_size)), 0);
        b.vm.call(self, fn, parms.data(), true);
        b.loose("ret") = bool_get(fn->return_prop, parms.data() + fn->return_prop->offset);
    };
});

const pcbench::Register fire("fire_condition", [](Bench& b) {
    return [&b] {
        latent(b);
        me_check_bot_fire(b.world, b.object("self"));
    };
});
}  // namespace
