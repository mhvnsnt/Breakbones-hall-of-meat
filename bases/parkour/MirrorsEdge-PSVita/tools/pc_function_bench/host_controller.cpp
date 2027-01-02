// The controller of the policemen: what no script calls.
#include "core/me_ai.h"
#include "core/me_navigation.h"
#include "core/me_sp01.h"
#include "core/particle_source.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register ticks("bot_ticks", [](Bench& b) {
    return [&b] { b.loose("ret") = b.loose("event.base") = me_bot_ticks(b.world, b.object("self")); };
});

const pcbench::Register crouch("slot_crouching", [](Bench& b) {
    auto* self = b.object("self");
    Function* fn = b.world.linker().find_function(self->cls, names().make("IsBusyCrouching"));
    return [&b, self, fn] {
        static const char* const known[] = {"CrouchIntoStand", "StandIntoCrouch", "StandIdle"};
        Name name = names().make(known[b.loose("name")]);
        name.number = int(b.loose("number"));
        auto* sequence = b.object("sequence");
        std::memcpy(sequence->props + b.world.prop_of(sequence, "AnimSeqName")->offset, &name, sizeof name);
        std::vector<uint8_t> parms(size_t(std::max(1, fn->props_size)), 0);
        b.vm.call(self, fn, parms.data(), true);
        b.loose("ret") = bool_get(fn->return_prop, parms.data() + fn->return_prop->offset);
    };
});

const pcbench::Register hears("hears", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        const Vec3 noise{b.number("noise+0"), b.number("noise+4"), b.number("noise+8")};
        b.loose("rays") = 0;
        b.loose("ret") = me_hears_noise(w, b.object("self"), b.object("pawn"), noise, b.number("loudness"), [&](Vec3 eye) {
            b.loose("rays") = 1;
            const float at[] = {eye.x, eye.y, eye.z, noise.x, noise.y, noise.z};
            for (int k = 0; k < 6; ++k) b.number("ray+" + std::to_string(4 * k)) = at[k];
            return b.loose("wall") == 0;
        });
    };
});

// The lists lose their empty entries: each row starts with whole ones.
const pcbench::Register group("cover_group", [](Bench& b) {
    auto* self = b.object("self");
    static const char* const lists[] = {"CoverLinkRefs", "GeneratedCoverLinkRefs"};
    b.scripts["SetDisabled"] = [&b](Object* link, Function* fn, const uint8_t* parms) {
        for (auto* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Bool) b.world.set_bool(link, "bDisabled", bool_get(p, parms + p->offset));
    };
    return [&b, self] {
        const char* const orders[] = {"EnableGroup", "DisableGroup", "ToggleGroup"};
        ScriptArray whole[2];
        std::vector<uint8_t> rows[2];
        for (int k = 0; k < 2; ++k) {
            auto* p = b.world.prop_of(self, lists[k]);
            std::memcpy(&whole[k], self->props + p->offset, sizeof whole[k]);
            const auto* at = static_cast<const uint8_t*>(whole[k].data);
            rows[k].assign(at, at + size_t(whole[k].num) * prop_element_stride(prop_inner(p)));
        }
        Function* fn = b.world.linker().find_function(self->cls, names().make(orders[b.loose("order")]));
        std::vector<uint8_t> parms(size_t(std::max(1, fn->props_size)), 0);
        b.vm.call(self, fn, parms.data(), true);
        for (int k = 0; k < 2; ++k) {
            auto* p = b.world.prop_of(self, lists[k]);
            const auto list = apt::property(self, lists[k]);
            for (int n = 0; n < 4; ++n) {
                uint32_t who = 9;
                if (n < list.array().num)
                    for (uint32_t l = 0; l < 3; ++l)
                        if (list.element(n).field("Nav").object() == b.object("link" + std::to_string(l))) who = l;
                b.loose("left" + std::to_string(4 * k + n)) = who;
            }
            auto& now = *reinterpret_cast<ScriptArray*>(self->props + p->offset);
            if (now.data != whole[k].data) throw std::runtime_error("the list has moved");
            now = whole[k];
            std::memcpy(now.data, rows[k].data(), rows[k].size());
        }
    };
});
}  // namespace
