// The background sound of a place: which calls the rule makes, and with what.
#include "core/zone_ambience.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
struct Heard final : ZoneSounds {
    Bench& b;
    explicit Heard(Bench& bench) : b(bench) {}
    std::string label(Object* component) const { return component == b.object("sound") ? "V" : "C"; }
    Object* zone_at(Vec3) override { return b.loose("found") ? b.object("zone") : nullptr; }
    Object* component(Object* zone) override { return b.world.get_object(zone, "AmbientSoundComponent"); }
    void fade_in(Object* component, float seconds, float level) override {
        b.event("in_" + label(component));
        b.number("in_seconds") = seconds;
        b.number("in_level") = level;
    }
    void fade_out(Object* component, float seconds) override {
        b.event("out_" + label(component));
        b.number("out_seconds") = seconds;
    }
    void levels(float indoor, float outdoor, float seconds) override {
        b.event("levels");
        b.number("indoor") = indoor;
        b.number("outdoor") = outdoor;
        b.number("levels_seconds") = seconds;
    }
};

const pcbench::Register zone("zone", [](Bench& b) {
    return [&b] {
        // The PC compares the names of the two places.
        b.object("last")->name = b.loose("same_name") ? b.object("zone")->name : names().make("Another");
        Heard sounds(b);
        // Without a sound device the PC has no number for the group.
        const bool device = int32_t(b.loose("group")) != -1;
        me_tick_zone(b.world, b.object("self"), b.number("dt"), device ? &sounds : nullptr);
    };
});
}  // namespace
