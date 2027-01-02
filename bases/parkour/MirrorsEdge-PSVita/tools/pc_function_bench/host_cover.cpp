// The cover of the policemen: what no script calls, and results that are not one value.
#if __has_include("core/me_cover.h")
#include "core/me_cover.h"
#include "core/particle_source.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register claim("cover_claim", [](Bench& b) {
    return [&b] { b.loose("ret") = me_cover_claim_valid(b.world, b.object("link"), b.object("self"), int(b.loose("slot"))); };
});

// A native of the scripts that takes one number and gives none.
void call(Bench& b, const char* name, const std::function<void(Function*, uint8_t*)>& fill, uint32_t* result = nullptr) {
    auto* self = b.object("self");
    Function* fn = b.world.linker().find_function(self->cls, names().make(name));
    std::vector<uint8_t> parms(size_t(std::max(1, fn->props_size)), 0);
    fill(fn, parms.data());
    b.vm.call(self, fn, parms.data(), true);
    if (result) *result = bool_get(fn->return_prop, parms.data() + fn->return_prop->offset);
}

const pcbench::Register ignored("cover_ignore", [](Bench& b) {
    auto& self = *b.object("self");
    auto& list = *reinterpret_cast<ScriptArray*>(self.props + b.world.prop_of(&self, "IgnoreList")->offset);
    // Our function makes the list shorter: every row starts with the same three entries.
    const auto* inner = prop_inner(b.world.prop_of(&self, "IgnoreList"));
    return [&b, &self, &list, inner] {
        const auto whole = list;
        std::vector<uint8_t> held(size_t(list.num * prop_element_stride(inner)));
        std::memcpy(held.data(), list.data, held.size());
        call(b, "ShouldIgnore", [&](Function* fn, uint8_t* parms) {
            auto* link = b.object("link");
            std::memcpy(parms + fn->find_prop(names().make("L"))->offset, &link, sizeof link);
            std::memcpy(parms + fn->find_prop(names().make("S"))->offset, &b.loose("slot"), 4);
        }, &b.loose("ret"));
        b.loose("left") = uint32_t(list.num);
        for (int n = 0; n < 3; ++n)
            b.number("left" + std::to_string(n)) =
                n < list.num ? apt::property(&self, "IgnoreList").element(n).field("IgnoreTime").as<float>(PropKind::Float) : 0.f;
        if (list.data != whole.data) throw std::runtime_error("the list has moved");
        list.num = whole.num;
        std::memcpy(list.data, held.data(), held.size());
    };
});

const pcbench::Register plaza("cover_plaza", [](Bench& b) {
    return [&b] {
        int slot = -1;
        auto* link = me_closest_cover(b.world, b.object("self"), slot);
        b.loose("link") = ~0u;
        for (int n = 0; link && b.objects.count("link" + std::to_string(n)); ++n)
            if (b.object("link" + std::to_string(n)) == link) b.loose("link") = uint32_t(n);
        b.loose("slot") = uint32_t(slot);
    };
});

void start(Bench& b, uint8_t action) {
    call(b, "SetCoverAction", [&](Function* fn, uint8_t* parms) { parms[fn->find_prop(names().make("CoverAction"))->offset] = action; });
}

void report(Bench& b) { b.loose("latent") = b.loose("frame+40") = uint32_t(b.vm.state_of(b.object("self")).latent_id); }

const pcbench::Register action("cover_action", [](Bench& b) {
    return [&b] {
        start(b, uint8_t(b.loose("action")));
        report(b);
    };
});

const pcbench::Register poll("cover_action_poll", [](Bench& b) {
    return [&b] {
        start(b, b.world.get_byte(b.object("cover"), "PendingCoverAction"));
        auto& state = b.vm.state_of(b.object("self"));
        if (state.latent(0.f)) state.clear_latent();  // what the machine does with the answer
        report(b);
    };
});
}  // namespace
#endif
