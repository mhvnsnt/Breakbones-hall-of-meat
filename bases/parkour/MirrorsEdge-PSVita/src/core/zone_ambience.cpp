#include "zone_ambience.h"

#include "names.h"
#include "particle_source.h"
#include "world.h"

namespace amr {
namespace {
// 012279B0. Answers whether the place has a sound. A place without one is asked again at each poll.
bool enter(World& w, Object* zone, ZoneSounds& sounds) {
    const auto ambient = apt::property(zone, "StereoAmbient");
    auto* component = sounds.component(zone);
    if (!component) return false;
    if (!w.get_object(component, "SoundCue")) w.set_object(component, "SoundCue", ambient.field("AmbientSound").object());
    sounds.fade_in(component, ambient.field("FadeInTime").as<float>(PropKind::Float),
                   ambient.field("Volume").as<float>(PropKind::Float));
    return w.get_object(component, "SoundCue") != nullptr;
}

// 01227990
void leave(Object* zone, ZoneSounds& sounds) {
    if (auto* component = sounds.component(zone))
        sounds.fade_out(component, apt::property(zone, "StereoAmbient").field("FadeOutTime").as<float>(PropKind::Float));
}
}  // namespace

void me_tick_zone(World& w, Object* pawn, float dt, ZoneSounds* sounds) {
    const float timer = dt + w.get_float(pawn, "ReverbVolumeTimer");
    w.set_float(pawn, "ReverbVolumeTimer", timer);
    if (!(timer > w.get_float(pawn, "ReverbVolumePollTime")) || !sounds) return;
    w.set_float(pawn, "ReverbVolumeTimer", 0.f);
    auto* zone = sounds->zone_at(w.get_vec(pawn, "Location"));
    auto* last = w.get_object(pawn, "CurrentReverbVolume");
    if (last && !w.is_live(last)) last = nullptr;
    const float ducked = w.get_float(pawn, "OcclusionDuckLevel"), seconds = w.get_float(pawn, "OcclusionDuckFadeTime");
    const auto indoor = [&](Object* o) { return w.get_byte(o, "vType") == 0; };
    if (!zone) {
        if (last) {
            sounds->levels(1.f, 1.f, seconds);
            leave(last, *sounds);
        }
        w.set_object(pawn, "CurrentReverbVolume", nullptr);
        return;
    }
    // Names, not places: the same name in two levels counts as one, 0045ADD0.
    if (last && names().str(last->name) == names().str(zone->name)) return;
    if (!last || indoor(zone) != indoor(last))
        sounds->levels(indoor(zone) ? 1.f : ducked, indoor(zone) ? ducked : 1.f, seconds);
    if (!last) w.set_object(pawn, "CurrentReverbVolume", zone);
    if (!enter(w, zone, *sounds) || !last) return;
    leave(last, *sounds);
    w.set_object(pawn, "CurrentReverbVolume", zone);
}

void me_zone_in_new_mixer(World& w, Object* pawn, ZoneSounds& sounds) {
    if (auto* zone = w.get_object(pawn, "CurrentReverbVolume"); zone && w.is_live(zone)) enter(w, zone, sounds);
}
}  // namespace amr
