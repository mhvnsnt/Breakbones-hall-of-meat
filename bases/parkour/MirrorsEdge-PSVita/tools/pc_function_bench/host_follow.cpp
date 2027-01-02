// What goes with a thing that moves: the red help of the runner and the smoke of a shot.
#include "core/me_runner_vision.h"
#include "core/particle_life.h"
#include "core/particle_source.h"
#include "core/props.h"
#include "host.h"

using namespace amr;

namespace {
std::function<void()> help(pcbench::Bench& b) {
    return [&b] { runner_vision_follow(b.world, b.object("self")); };
}
const pcbench::Register crate("help_of_a_crate", help), person("help_of_a_person", help), lift("help_of_a_lift", [](pcbench::Bench& b) {
    return [&b] { if (runner_vision_moves(b.object("self"))) runner_vision_follow(b.world, b.object("self")); };
});

const pcbench::Register smoke("smoke_follows", [](pcbench::Bench& b) {
    return [&b] {
        auto* pool = b.object("self");
        // The list of the case stays as it was given: ours takes rows out of a copy.
        const auto* field = b.world.prop_of(pool, "RelativePSCs");
        auto& list = *reinterpret_cast<ScriptArray*>(pool->props + field->offset);
        const ScriptArray given = list;
        const int row = prop_element_stride(prop_inner(field));
        ScriptArray copy{};
        array_resize(copy, given.num, row);
        std::memcpy(copy.data, given.data, size_t(given.num) * size_t(row));
        list = copy;
        pool_follow_bases(b.world, pool);
        const auto rows = apt::property(pool, "RelativePSCs");
        uint32_t kept = 0;
        for (int n = 0; n < rows.array().num; ++n)
            for (uint32_t k = 0; k < 3; ++k)
                if (rows.element(n).field("PSC").as<Object*>(PropKind::Component) == b.object("smoke" + std::to_string(k))) kept = kept * 4 + k + 1;
        b.loose("event.kept") = kept;
        array_resize(list, 0, row);
        list = given;
    };
});
}  // namespace
