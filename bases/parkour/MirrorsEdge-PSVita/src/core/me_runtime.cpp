#include "me_runtime.h"
#include "me_menus.h"
#include "me_post.h"
#include "me_exposure.h"
#include "actor_collision.h"
#include "particle_source.h"
#include "world.h"

#include <chrono>
#include <cmath>
#include <cstring>

namespace amr {
namespace {
bool read_settings(apt::Value data, apt::Value modifier, MePostSettings& out) {
    auto scalar = [&](const char* name) {
        return data.field(name).as<float>(PropKind::Float) +
               modifier.field(name).as<float>(PropKind::Float);
    };
    out.low = scalar("Scene_ExposureLow");
    out.high = scalar("Scene_ExposureHigh");
    out.speed_up = scalar("Scene_ExposureSpeedUp");
    out.speed_down = scalar("Scene_ExposureSpeedDown");
    out.manual = scalar("Scene_ExposureManual");
    out.duration = scalar("Scene_InterpolationDuration");
    out.desaturation = scalar("Scene_Desaturation");
    auto vector = [&](const char* name, float (&dst)[3]) {
        using RGB = std::array<float, 3>;
        auto v = data.field(name).as<RGB>(PropKind::Struct);
        auto m = modifier.field(name).as<RGB>(PropKind::Struct);
        for (int k = 0; k < 3; ++k) dst[k] = v[k] + m[k];
    };
    vector("Scene_HighLights", out.highlights);
    vector("Scene_MidTones", out.midtones);
    vector("Scene_Shadows", out.shadows);
    // The changes for the PC version (0x00c0f820) hold nothing about the haze.
    auto plain = [&](const char* name) { return data.field(name).as<float>(PropKind::Float); };
    auto flag = [&](const char* name) { return data.field(name).flag(); };
    auto place = [&](const char* name, float (&dst)[3]) {
        const auto v = data.field(name).as<std::array<float, 3>>(PropKind::Struct);
        std::copy(v.begin(), v.end(), dst);
    };
    auto& haze = out.haze;
    place("HazeColor", haze.color);
    haze.angle_curve = plain("HazeAngleCurve");
    haze.angle_start = plain("HazeAngleStart");
    haze.distance_curve = plain("HazeDistanceCurve");
    haze.distance_divider = plain("HazeDistanceDivider");
    haze.angle_high = plain("HazeAngleClampHigh");
    haze.close_high = plain("HazeTotalClampCloseHigh");
    haze.far_high = plain("HazeTotalClampFarHigh");
    haze.far_distance = plain("HazeTotalClampFarDistance");
    haze.multiplier = plain("HazeMultiplier");
    haze.low = plain("HazeTotalClampLow");
    place("HazeSunLocation", haze.sun);
    haze.on = flag("HazeEnabled");
    auto curves = data.field("Curves");
    auto coefficients = [&](const char* name, auto& dst) {
        auto field = curves.field(name);
        const auto* p = field.property;
        if (!p || !field.data || p->pk != PropKind::Struct ||
            p->array_dim != MePost::segments + 1 || p->elem_size != sizeof dst[0]) return false;
        std::memcpy(dst, field.data, sizeof dst);
        return true;
    };
    return coefficients("Ms", out.slope) && coefficients("Bs", out.intercept) && out.valid();
}

// 0x0101d970. The height is the place of the actor, 0x00fe1dd0.
bool read_fog(World& w, Object* actor, Object* component, MeFogLayer& out) {
    const auto* color = component ? w.prop_of(component, "LightColor") : nullptr;
    if (!color || color->elem_size != 4) return false;
    const uint8_t* bytes = component->props + color->offset;  // B, G, R, A
    const float bright = w.get_float(component, "LightBrightness");
    for (int k = 0; k < 3; ++k) out.light[k] = std::pow(float(bytes[2 - k]) / 255.f, 2.2f) * bright;
    out.height = w.get_vec(actor, "Location").z;
    out.density = w.get_float(component, "Density");
    out.reach = w.get_float(component, "ExtinctionDistance");
    out.start = w.get_float(component, "StartDistance");
    return out.density >= 0.f && out.density < 1.f && std::isfinite(out.height);
}
} // namespace

bool MePostSettings::valid() const {
    if (!(low > 0 && low <= 64 && high > 0 && high <= 64 && manual > 0 && manual <= 64 &&
          duration >= 0 && std::isfinite(duration) && desaturation >= 0 && desaturation <= 1 &&
          std::isfinite(speed_up) && speed_up >= 0 && std::isfinite(speed_down) && speed_down >= 0))
        return false;
    for (int k = 0; k < 3; ++k) {
        if (!(highlights[k] >= .0001f && highlights[k] <= 64 && midtones[k] > 0 &&
              midtones[k] <= 64 && std::abs(shadows[k]) <= 64)) return false;
        for (int i = 0; i <= segments; ++i)
            if (!(std::abs(slope[i][k]) <= 65504 && std::abs(intercept[i][k]) <= 65504)) return false;
    }
    return true;
}

bool read_me_post(Linker& linker, const std::string& level, MePost& out, std::string& error) {
    for (size_t i = 0; i < linker.packages().size(); ++i) {
        const auto& pkg = *linker.packages()[i];
        if (pkg.name() != level || !pkg.summary().is_me()) continue;
        for (const auto* obj : linker.package_exports(i)) {
            if (!obj || !obj->props || !obj->cls || obj->cls->name != names().make("WorldInfo"))
                continue;
            MePost post;
            if (!read_settings(apt::property(obj, "DefaultPostProcessSettings"),
                               apt::property(obj, "DefaultPostProcessSettingsModifierPC"), post)) {
                error = level + ": invalid WorldInfo.DefaultPostProcessSettings";
                return false;
            }
            out = post;
            return true;
        }
    }
    error = level + ": missing WorldInfo";
    return false;
}

bool read_me_post(MeRuntime::MapLinker& linker, const std::string& level, MePost& out, std::string& error) {
    if (!read_me_post(static_cast<Linker&>(linker), level, out, error)) return false;
    out.vm = linker.owner.vm.get();
    return true;
}

void MePostVolumeEvaluator::reset(const MePost& post) {
    *this = MePostVolumeEvaluator{};
    if (post.valid()) world_ = post;
    else for (auto& row : world_.slope) std::fill_n(row, 3, 1.f);
    current_ = target_ = world_;
    const float initial = current_.bound(1.f);
    gain_ = initial * initial * current_.manual;
}

void MePostVolumeEvaluator::select_camera(float x, float y, float z) {
    World* w = world_.vm ? world_.vm->world : nullptr;
    Object* best = nullptr;
    MePostSettings target;
    float priority = 0;
    if (w && std::isfinite(x) && std::isfinite(y) && std::isfinite(z)) {
        // Registration order breaks ties (GOG 41238 00E76CA3..00E76CFD).
        // Never follow an actor from a previous streaming generation.
        if (generation_ != w->generation() || revision_ != w->actor_list_revision()) {
            generation_ = w->generation();
            revision_ = w->actor_list_revision();
            count_ = 0;
            fog_count_ = 0;
            for (auto* a : w->actors()) {
                if (height_fog && fog_count_ < fogs_.size() && apt::is_a(a, "HeightFog"))
                    if (Fog fog{a, w->get_object(a, "Component"), {}}; read_fog(*w, a, fog.component, fog.layer)) fogs_[fog_count_++] = fog;
                if (apt::is_a(a, "PostProcessVolume") && count_ < actors_.size())
                    actors_[count_++] = a;
            }
        }
        // 00C15F1A..00C15F60 checks bEnabled and Encompasses(view origin).
        for (size_t i = 0; i < count_; ++i) {
            Object* a = actors_[i];
            if (!w->actor_render_visible(a) || !w->get_bool(a, "bEnabled")) continue;
            const float p = w->get_float(a, "Priority");
            if (!std::isfinite(p) || (best && p <= priority) ||
                !volume_contains_point(*w, a, {x,y,z})) continue;
            MePostSettings candidate;
            if (!read_settings(apt::property(a, "Settings"),
                               apt::property(a, "PostProcessSettingsModifierPC"), candidate)) continue;
            best = a;
            priority = p;
            target = candidate;
        }
    }
    fog_.count = 0;
    if (w) for (size_t i = 0; i < fog_count_; ++i)
        if (w->actor_render_visible(fogs_[i].actor) && w->get_bool(fogs_[i].component, "bEnabled")) fog_.add(fogs_[i].layer);
    target_ = best ? target : static_cast<const MePostSettings&>(world_);
    target_key_ = best;
}

void MePostVolumeEvaluator::update(const MePostVolume* volumes, size_t count, float dt, float luminance) {
    const MePostVolume* best = nullptr;
    for (size_t i = 0; i < count; ++i) {
        const auto& v = volumes[i];
        if (v.enabled && v.inside && std::isfinite(v.priority) && (!best || v.priority > best->priority)
            && v.settings && v.settings->valid()) best = &v;
    }
    advance(best ? *best->settings : static_cast<const MePostSettings&>(world_), best, dt,
            scalar_sample(luminance));
}

void MePostVolumeEvaluator::advance(const MePostSettings& target, const void* key,
                                    float dt, std::array<float, 3> rgb) {
    if (!(dt >= 0 && std::isfinite(dt))) dt = 0;
    // 00B3E901..00B3EDC8. The first delta counts, but the transition
    // starts at *this* real time. Reversals resume from the blended state.
    const bool changed = key != selected_;
    selected_ = key;
    if (changed) elapsed_ = 0;
    const float remaining = target.duration - elapsed_;
    if (!changed) elapsed_ += dt;
    auto& s = current_;
    if (remaining <= dt) s = target;
    else {
        const float alpha = dt / remaining;
        auto mix = [alpha](float& a, float b) { a += (b-a)*alpha; };
        mix(s.low, target.low);
        mix(s.high, target.high);
        mix(s.speed_up, target.speed_up);
        mix(s.speed_down, target.speed_down);
        mix(s.manual, target.manual);
        mix(s.desaturation, target.desaturation);
        s.duration = target.duration;
        // 0x00b3f06e..0x00b3f29d: the numbers of the haze too. The switches and the sun change at once.
        auto& haze = s.haze;
        const auto& next = target.haze;
        for (int k = 0; k < 3; ++k) mix(haze.color[k], next.color[k]);
        for (float MeHaze::*f : {&MeHaze::angle_curve, &MeHaze::angle_start, &MeHaze::distance_curve,
                                 &MeHaze::distance_divider, &MeHaze::angle_high, &MeHaze::close_high, &MeHaze::far_high,
                                 &MeHaze::far_distance, &MeHaze::multiplier, &MeHaze::low}) mix(haze.*f, next.*f);
        std::copy_n(next.sun, 3, haze.sun);
        haze.on = next.on;
        for (int k = 0; k < 3; ++k) {
            mix(s.highlights[k], target.highlights[k]);
            mix(s.midtones[k], target.midtones[k]);
            mix(s.shadows[k], target.shadows[k]);
            for (int i = 0; i <= s.segments; ++i) {
                mix(s.slope[i][k], target.slope[i][k]);
                mix(s.intercept[i][k], target.intercept[i][k]);
            }
        }
    }

    gain_ = me_exposure_texel(s, rgb, gain_ / 64.f, dt) * 64.f;
}

bool MeRuntime::boot(const std::string& root, const std::string& language, const Log& log, Use use) {
    using std::to_string;
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    const auto io_start = io_counters();
    auto fail = [&](const std::string& reason) {
        log("ERROR " + reason);
        return false;
    };
    if (!linker.packages().empty()) return fail("runtime already started");
    std::string error;
    if (!load_pc_config(root + "/game", language, &config, &error)) return fail(error);
    log("config sources=" + to_string(config.sources) + " files=" + to_string(config.files.size()) +
        " sections=" + to_string(config.sections) + " keys=" + to_string(config.keys));

    const auto open_begin = Clock::now();
    // The persistent package and its sublevels have cross-imports and four
    // additional script structs. Link the whole closure before building CDOs.
    for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame",
                             "Tutorial_p", "Tutorial_Art", "Tutorial_LW", "Tutorial_Spt",
                             "Tutorial_lgts", "Tutorial_Bac", "Tutorial_Aud"}) {
        auto pkg = Package::load_file(root + "/plain/" + name + ".upk", Package::Mode::kStream, &error);
        if (!pkg) return fail(std::string(name) + ": " + error);
        if (!pkg->summary().is_me()) return fail(std::string(name) + ": expected v536/43 LE");
        linker.add_package(std::move(pkg));
    }
    if (me_real_menus) add_me_menu_packages(linker, root, language);
    log("stream tables=" + to_string(linker.packages().size()));
    const auto link_begin = Clock::now();
    const bool linked = linker.link();
    const auto linked_at = Clock::now();
    const auto& s = linker.stats();
    log("link exports=" + to_string(s.exports) + " imports=" + to_string(s.imports) +
        " shells=" + to_string(s.imports_synthesized) + " unresolved=" + to_string(s.imports_unresolved) +
        " scripts=" + to_string(s.scripts_ok) + "/" + to_string(s.scripts));
    if (!linker.errors().empty()) return fail(linker.errors().front());
    if (!linked || linker.profile() != GameProfile::MirrorsEdge || s.imports_unresolved ||
        s.fields_failed || s.scripts_failed || s.scripts_ok != s.scripts) return fail("link incomplete");

    const bool built = instantiate_all(linker, &instances, [&] {
        applied = apply_config(linker, config, config);
        log("CDO applied=" + to_string(applied.props_applied) + " inherited=" +
            to_string(applied.props_inherited) + " localized=" + to_string(applied.localized_applied) +
            " failed=" + to_string(applied.import_failed) + " missing=" + to_string(applied.objects_missing));
        for (const auto& item : applied.failed)
            log(item.first + " x" + to_string(item.second) + ": " +
                applied.failed_example.at(item.first).substr(0, 180));
    });
    auto us = [](auto duration) {
        return std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(duration).count());
    };
    log("SP00 open_us=" + us(link_begin - open_begin) + " link_us=" + us(linked_at - link_begin) +
        " instantiate_us=" + us(Clock::now() - linked_at));
    log("instances=" + to_string(instances.objects) + " CDOs=" + to_string(instances.cdos) +
        " tags=" + to_string(instances.tags_parsed) + " failures=" + to_string(instances.failures));
    uint64_t bytes = 0, size = 0;
    for (const auto& pkg : linker.packages()) {
        if (!pkg->io_error().empty()) return fail(pkg->io_error());
        bytes += pkg->file_bytes_read();
        size += pkg->file_size();
        if (use == Use::Runtime && !me_menu_package(pkg->name())) pkg->release_bytes();
        else pkg->release_bodies();  // native decoders need the package file, not cached tags
    }
    const auto io = io_delta(io_start);
    log("IO reads=" + to_string(io.reads) + " disk_bytes=" + to_string(io.disk_bytes) +
        " read_us=" + to_string(io.read_us) + " package_bytes=" + to_string(bytes) + " logical=" + to_string(size) +
        " resident_graph=" + to_string(linker.memory_report().accounted()) +
        " elapsed_ms=" + to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now() - start).count()));
    if (!instances.errors.empty()) return fail(instances.errors.front());
    if (!built || instances.cdos != s.classes || instances.tags_failed || instances.size_mismatch ||
        instances.unknown_props || instances.bad_array_index || instances.unsupported_props ||
        instances.enum_value_missing) return fail("instance layout incomplete");

    auto* jump = linker.find_class("TdGame.TdMove_Jump");
    auto* prop = jump ? jump->find_prop(names().make("BaseJumpZ")) : nullptr;
    const auto* section = config.section("PawnMovement.ini", "TdGame.TdMove_Jump");
    const auto* key = section ? section->find("BaseJumpZ") : nullptr;
    float expected = 0, actual = 0;
    if (!prop || prop->pk != PropKind::Float || !jump->cdo || !jump->cdo->props ||
        !key || !key->read_float(&expected)) return fail("missing jump config or CDO");
    std::memcpy(&actual, jump->cdo->props + prop->offset, sizeof actual);
    log("TdMove_Jump.BaseJumpZ=" + to_string(actual) + " ini=" + to_string(expected));
    if (actual != expected) return fail("jump CDO mismatch");
    if (applied.import_failed || applied.objects_missing) return fail("config incomplete");
    vm = std::make_unique<Vm>(linker);
    vm->register_core_natives();
    log("Core bindings=" + to_string(vm->native_count()));
    return true;
}

}  // namespace amr
