#include "character_light.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "actor_collision.h"
#include "animtree.h"
#include "me_trace.h"
#include "me_scene_lamps.h"
#include "movement.h"
#include "particle_source.h"
#include "player.h"
#include "props.h"
#include "skelmesh.h"
#include "world.h"

namespace amr {
bool people_shadows = std::getenv("ME_PEOPLE_SHADOWS") != nullptr;
namespace {
constexpr float kPi = 3.14159265358979f;
// 0x00ff11e0: movers, the level, what casts a shadow, and stop at the first hit. People are left out: the PC meets them
// too, but here a guard beside another would switch his lamp off by the size of a whole box.
constexpr uint32_t kRay = 0x2396;
constexpr float kFarLight = 100000.f;  // TraceDistance
// In one tick, over everybody: rays for the lamps that stand, and as many for those that ride.
constexpr int kRays = 1;
// The PC does not sum again for somebody who has not moved. Here his rays keep, but a door may have opened.
constexpr float kStep = 10.f;
constexpr double kStanding = 2., kRiding = .3, kRidingAtMost = 1.;
// A thing out of the picture keeps its light so long: when it comes back, it needs no whole sum at once. If it is asked for
// again after more than kGone and has moved further than kMoved, it is as new.
constexpr double kKept = 60., kGone = 1.;
constexpr float kMoved = 200.f;
constexpr size_t kStates = 64;

// As me_trace::world_blocks, but each lamp of each person remembers what was in the way last.
bool in_the_way(const Object* source, const Object* lamp, const Vec3& at, const Vec3& end) {
    auto* geometry = collision_world();
    if (!geometry) return false;
    auto* body = const_cast<Object*>(source);
    ActorLineTrace policy{body, ActorTraceTargets::World};
    policy.flags = kRay;
    auto query = policy.geometry_query();
    const auto filter = blocking_volume_trace_filter(body, kRay);
    query.filter = &filter;
    const auto memory = reinterpret_cast<uintptr_t>(source)*31 + reinterpret_cast<uintptr_t>(lamp);
    return geometry->ray_blocked(at, end, &query, reinterpret_cast<const Object*>(memory), RayPurpose::Light);
}

float linear(uint8_t code) {
    static const auto table = [] {
        std::array<float, 256> t;
        for (int i = 0; i < 256; ++i) {
            const float u = i / 255.f;
            t[i] = std::pow(u, 2.2f);
        }
        return t;
    }();
    return table[code];
}

float luminance(const float c[3]) { return c[0]*.3f + c[1]*.59f + c[2]*.11f; }

// Times the share that each order keeps on a wall: 1, 2/3, 1/4 of the plain basis (times pi).
struct Basis { float y[9]; };
Basis basis(const Vec3& d) {
    return {{.282095f, .488603f*d.x, .488603f*d.y, .488603f*d.z, 1.092548f*d.x*d.y, 1.092548f*d.y*d.z,
             .315392f*(3*d.z*d.z-1), 1.092548f*d.x*d.z, .546274f*(d.x*d.x-d.y*d.y)}};
}
constexpr float kWall[9] = {kPi, 2*kPi/3, 2*kPi/3, 2*kPi/3, kPi/4, kPi/4, kPi/4, kPi/4, kPi/4};

// The masks of LightingChannelContainer, read once: the struct is the same in every class of components.
struct Channels {
    uint32_t bits = 0, dynamic = 0, composite = 0, initialized = 0;
    explicit Channels(const Object* component) {
        const auto* p = component && component->cls && component->props
            ? apt::find_property(component->cls, "LightingChannels") : nullptr;
        if (!p || p->pk != PropKind::Struct || !p->ref) return;
        const auto* type = static_cast<const Struct*>(p->ref);
        const auto bit = [&](const char* name) {
            const auto* b = apt::find_property(type, name);
            return b && b->pk == PropKind::Bool ? uint32_t(b->bool_mask) : 0u;
        };
        std::memcpy(&bits, component->props + p->offset, std::min<size_t>(4, size_t(p->elem_size)));
        dynamic = bit("Dynamic");
        composite = bit("CompositeDynamic");
        initialized = bit("bInitialized");
    }
    // 0x00d321a0: a mesh that names no channel gets one when it is attached, and people move.
    uint32_t mesh() const { return ((bits & initialized ? bits : bits | dynamic) & ~(composite | initialized)); }
    // 0x00ff1490: a lamp meets an environment by CompositeDynamic, never by Dynamic.
    uint32_t environment() const {
        return (bits & ~(dynamic | composite | initialized)) | (bits & composite ? dynamic : 0);
    }
    uint32_t plain() const { return bits & ~(composite | initialized); }
};

float dot(const Vec3& a, const Vec3& b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
}  // namespace

void LightSphere::lamp(const Vec3& d, const float color[3], float gain) {
    const auto b = basis(d);
    for (int k = 0; k < 3; ++k)
        for (int i = 0; i < 9; ++i) c[k][i] += color[k]*gain*b.y[i];
}

void LightSphere::sky(const float upper[3], const float lower[3]) {
    // On a wall: upper*(.5+.5 n.z) + lower*(.5-.5 n.z).
    for (int k = 0; k < 3; ++k) {
        c[k][0] += (upper[k] + lower[k])*.5f/(kWall[0]*.282095f);
        c[k][3] += (upper[k] - lower[k])*.5f/(kWall[3]*.488603f);
    }
}

void LightSphere::bounce(float share) {
    if (share <= 0) return;
    LightSphere back;
    for (int i = 0; i < 9; ++i) {
        const float one[3] = {c[0][i], c[1][i], c[2][i]}, grey = luminance(one);
        for (int k = 0; k < 3; ++k) back.c[k][i] = share*(2*one[k] - grey)*(i ? -1.f : 1.f);
    }
    add(back);
}

void LightSphere::glow(const float color[3]) {
    for (int k = 0; k < 3; ++k) c[k][0] += color[k]/(kWall[0]*.282095f);
}

void LightSphere::add(const LightSphere& o) {
    for (int k = 0; k < 3; ++k) for (int i = 0; i < 9; ++i) c[k][i] += o.c[k][i];
}

void LightSphere::towards(const LightSphere& o, float a) {
    for (int k = 0; k < 3; ++k) for (int i = 0; i < 9; ++i) c[k][i] += (o.c[k][i] - c[k][i])*a;
}

void LightSphere::value(const Vec3& n, float out[3]) const {
    const auto b = basis(n);
    for (int k = 0; k < 3; ++k) {
        out[k] = 0;
        for (int i = 0; i < 9; ++i) out[k] += c[k][i]*b.y[i]*kWall[i];
    }
}

LightSphere::Lamp LightSphere::main_lamp(LightSphere* rest) const {
    Lamp lamp;
    float axis[3];
    for (int i = 0; i < 3; ++i) {
        const float one[3] = {c[0][i+1], c[1][i+1], c[2][i+1]};
        axis[i] = luminance(one);
    }
    // 0x00ff3e50 compares the squared length at 0x00ff3eb6, called for both light and shadow at 0x00ff46eb and 0x00ff4730.
    // Leave the whole sum in the rest. A zero direction also keeps its slope out of the vertex lamp.
    const float squared = axis[0]*axis[0] + axis[1]*axis[1] + axis[2]*axis[2];
    if (squared < 1e-5f) {
        if (rest) *rest = *this;
        lamp.towards = {};
        return lamp;
    }
    const float length = std::sqrt(squared);
    lamp.towards = {axis[0]/length, axis[1]/length, axis[2]/length};
    const auto b = basis(lamp.towards);
    float norm = 0;
    for (float y : b.y) norm += y*y;
    for (int k = 0; k < 3; ++k) {
        float sum = 0;
        for (int i = 0; i < 9; ++i) sum += c[k][i]*b.y[i];
        lamp.color[k] = std::max(0.f, sum/norm);
    }
    if (rest) {
        *rest = *this;
        rest->lamp(lamp.towards, lamp.color, -1);
    }
    return lamp;
}

CharacterShade character_shade(const LightSphere& light) {
    LightSphere rest;
    const auto lamp = light.main_lamp(&rest);
    CharacterShade out;
    out.direction = lamp.towards;
    // The rest is mean + slope x along the lamp. The nearest a + b max(0, x) over a sphere has b = 1.6 slope.
    for (int k = 0; k < 3; ++k) {
        const float slope = (rest.c[k][1]*lamp.towards.x + rest.c[k][2]*lamp.towards.y + rest.c[k][3]*lamp.towards.z)*
                            .488603f*kWall[1];
        const float more = std::max(1.6f*slope, -lamp.color[k]);
        out.lamp[k] = lamp.color[k] + more;
        out.ambient[k] = std::max(0.f, rest.c[k][0]*.282095f*kWall[0] - more/4);
    }
    return out;
}

SpotCone spot_cone(float inner, float outer) {
    constexpr float kDegree = kPi/180;
    // 0x00f62690: the inner angle has the upper hand, the outer one is never less than a thousandth of a radian wider.
    const float in = std::clamp(inner, 0.f, 89.f)*kDegree;
    const float out = std::min(std::max(outer*kDegree, in + .001f), 89.f*kDegree + .001f);
    const float a = std::cos(in), b = std::cos(out);
    return {a, b, 1/(a - b)};
}

CharacterShade character_shade(LightSphere light, float bounce, const float glow[3]) {
    light.bounce(bounce);
    light.glow(glow);  // 0x00ff52fb: after the bounce
    auto out = character_shade(light);
    // The package gives its materials a grey picture, CH_Dummy_GREY. Only a pawn of a player gets another one (0x012bb280).
    for (float& c : out.second) c = .215861f;
    return out;
}

ShadowShade shadow_shade(const LightSphere& cast) {
    ShadowShade out;
    LightSphere rest;
    const auto lamp = cast.main_lamp(&rest);
    if (std::max({lamp.color[0], lamp.color[1], lamp.color[2]}) <= 0) return out;
    out.any = true;
    out.towards = lamp.towards;
    for (int k = 0; k < 3; ++k) {
        const float even = rest.c[k][0]/.282095f;  // the rest without a direction
        out.left[k] = std::clamp(even/std::max(even + lamp.color[k], 1e-5f), 0.f, 1.f);
    }
    return out;
}

// Where a class of light components keeps what the game can change.
struct CharacterLights::Fields {
    const Class* cls;
    const Property *enabled, *brightness, *color, *lower_brightness, *lower_color, *radius, *falloff;
    static void read(const Property* color, const Property* brightness, const uint8_t* props, float out[3]) {
        float gain = 0;
        uint8_t code[4]{};  // B, G, R, A
        if (color && brightness) {
            std::memcpy(&gain, props + brightness->offset, 4);
            std::memcpy(code, props + color->offset, 4);
        }
        for (int k = 0; k < 3; ++k) out[k] = linear(code[2-k])*gain;
    }
};

CharacterLights::CharacterLights() = default;
CharacterLights::~CharacterLights() = default;

const CharacterLights::Fields& CharacterLights::fields(const Class* cls) {
    for (const auto& f : fields_) if (f.cls == cls) return f;
    const auto find = [&](const char* name) { return apt::find_property(cls, name); };
    fields_.push_back({cls, find("bEnabled"), find("Brightness"), find("LightColor"), find("LowerBrightness"), find("LowerColor"),
                       find("Radius"), find("FalloffExponent")});
    return fields_.back();
}

void CharacterLights::place(World& w, Light& l) {
    l.at = w.get_vec(l.actor, "Location");
    const auto rot = w.get_rot(l.actor, "Rotation");
    float axis[3];
    rot_to_vector(rot.pitch, rot.yaw, axis);
    l.direction = {axis[0], axis[1], axis[2]};
}

void CharacterLights::reach(Light& l) {
    const auto& f = fields(l.component->cls);
    if (f.radius) std::memcpy(&l.radius, l.component->props + f.radius->offset, 4);
    if (f.falloff) std::memcpy(&l.falloff, l.component->props + f.falloff->offset, 4);
}

void CharacterLights::actor_listed(World& w, Object* actor) {
    if (!ready_ || !actor || !actor->props || !apt::is_a(actor, "Light")) return;
    Object* c = w.get_object(actor, "LightComponent");
    if (!c || !c->props) return;
    Light l;
    using Kind = Light::Kind;
    if (apt::is_a(c, "SkyLightComponent")) l.kind = Kind::Sky;
    else if (apt::is_a(c, "DirectionalLightComponent")) l.kind = Kind::Directional;
    else if (apt::is_a(c, "SpotLightComponent")) l.kind = Kind::Spot;
    else if (!apt::is_a(c, "PointLightComponent")) return;
    l.actor = actor;
    l.component = c;
    const Channels names(c);
    l.channels = names.environment();
    l.plain = names.plain();
    if (!l.channels && !l.plain) return;
    if (!vita::rooftop_light && w.get_bool(c, "bUseVolumes")) l.volumes = MeLightVolumes::read(c);
    // 0x00ed9210: a lamp that stands is in the list that is read about three times a second.
    // 0x00eda560: a lamp that is itself lit, or that must stay dynamic, is not in it.
    const bool fixed = (w.get_bool(actor, "bStatic") || (w.get_bool(actor, "bNoDelete") && !w.get_bool(actor, "bMovable"))) &&
                       !w.get_bool(c, "bForceDynamicLight") && !w.get_object(c, "LightEnvironment");
    l.dynamic = !fixed && l.kind != Kind::Sky;
    if (l.kind == Kind::Sky && !w.get_bool(actor, "bStatic")) l.dynamic = true;
    l.shadows = l.kind != Kind::Sky && w.get_bool(c, "CastShadows") && w.get_bool(c, "CastStaticShadows");
    l.composite = w.get_bool(c, "bCastCompositeShadow");
    l.changes = l.dynamic || !w.get_bool(actor, "bStatic");
    reach(l);
    if (l.kind == Kind::Spot) l.cone = spot_cone(w.get_float(c, "InnerConeAngle"), w.get_float(c, "OuterConeAngle"));
    place(w, l);
    lights_.push_back(l);
    if (l.dynamic) riding_.push_back(uint32_t(lights_.size()-1));
    else stand(uint32_t(lights_.size()-1));
}

void CharacterLights::actor_unlisted(const Object* actor) {
    states_.erase(std::remove_if(states_.begin(), states_.end(), [&](const State& s) { return s.key == actor; }), states_.end());
    if (!apt::is_a(actor, "Light")) return;
    lights_.erase(std::remove_if(lights_.begin(), lights_.end(), [&](const Light& l) { return l.actor == actor; }),
                  lights_.end());
    again();
}

void CharacterLights::stand(uint32_t light) {
    const auto& l = lights_[light];
    standing_.push_back(light);
    reach_.x.push_back(l.at.x);
    reach_.y.push_back(l.at.y);
    reach_.z.push_back(l.at.z);
    const bool near = !l.changes && (l.kind == Light::Kind::Point || l.kind == Light::Kind::Spot);
    reach_.square.push_back(near ? l.radius*l.radius : INFINITY);
}

// Hundreds of lamps are loaded and a few are near: eight at a time, with the numbers of the test in gather().
size_t CharacterLights::next_in_reach(const Vec3& at, size_t i) const {
    const size_t n = standing_.size();
    const auto near = [&](size_t k) {
        const float x = reach_.x[k]-at.x, y = reach_.y[k]-at.y, z = reach_.z[k]-at.z;
        return x*x + y*y + z*z < reach_.square[k];
    };
    while (i < n) {
        if (i + 8 <= n) {
            uint32_t any = 0;
            for (size_t k = i; k < i + 8; ++k) any |= uint32_t(near(k));
            if (!any) { i += 8; continue; }
        }
        for (const size_t end = std::min(n, i + 8); i < end; ++i) if (near(i)) return i;
    }
    return n;
}

void CharacterLights::again() {
    standing_.clear();
    riding_.clear();
    reach_ = {};
    for (size_t i = 0; i < lights_.size(); ++i) {
        if (lights_[i].dynamic) riding_.push_back(uint32_t(i));
        else stand(uint32_t(i));
    }
    for (auto& s : states_) {  // the places in the list have changed
        s.building = false;
        s.answers.clear();
    }
}

void CharacterLights::remove(const ObjectSet& removed) {
    lights_.erase(std::remove_if(lights_.begin(), lights_.end(),
                                 [&](const Light& l) { return removed.count(l.actor) || removed.count(l.component); }),
                  lights_.end());
    states_.erase(std::remove_if(states_.begin(), states_.end(),
                                 [&](const State& s) { return removed.count(const_cast<Object*>(s.key)); }), states_.end());
    fields_.clear();
    again();
}

void CharacterLights::reset() {
    ready_ = false;
    lights_.clear();
    states_.clear();
    fields_.clear();
    again();
}

void CharacterLights::scan(World& w) {
    lights_.clear();
    again();
    ready_ = true;
    for (Object* a : w.actors()) if (w.is_live(a)) actor_listed(w, a);
}

CharacterLights::Settings CharacterLights::settings(World& w, Object* mesh) {
    Settings s;
    s.channels = Channels(mesh).mesh();
    if (!mesh || !mesh->cls || !mesh->props) return s;
    Object* e = w.get_object(mesh, "LightEnvironment");
    s.environment = e && w.get_bool(e, "bEnabled");
    // The bounds of the component where the game keeps them, else those of its body. The light makes no tree.
    const auto* bounds = apt::find_property(mesh->cls, "Bounds");
    const auto* type = bounds ? prop_struct_type(bounds) : nullptr;
    if (const auto* radius = type ? type->find_prop(names().make("SphereRadius")) : nullptr)
        std::memcpy(&s.radius, mesh->props + bounds->offset + radius->offset, 4);
    if (!vita::rooftop_light) s.extent = apt::property(mesh, "Bounds").field("BoxExtent").as<Vec3>(PropKind::Struct);
    if (const auto* tree = s.radius > 0 ? nullptr : w.find_animtree_runtime(mesh))
        if (const auto* body = tree->mesh()) {
            s.radius = body->bounds_radius;
            if (!dot(s.extent, s.extent)) s.extent = body->bounds_extent;
        }
    if (!s.environment) return s;
    s.interval = w.get_float(e, "MinTimeBetweenFullUpdates");
    s.hidden = w.get_float(e, "InvisibleUpdateTime");
    s.bounce = w.get_float(e, "BouncedLightingIntensity");
    if (const auto* p = apt::find_property(e->cls, "AmbientGlow")) std::memcpy(s.glow, e->props + p->offset, sizeof s.glow);
    s.casts = people_shadows && w.get_bool(e, "bCastShadows");
    if (!s.casts) return s;
    if (const auto* p = apt::find_property(e->cls, "AmbientShadowColor")) std::memcpy(s.ambient, e->props + p->offset, 12);
    s.ambient_from = w.get_vec(e, "AmbientShadowSourceDirection");
    s.light_distance = w.get_float(e, "LightDistance");
    s.shadow_distance = w.get_float(e, "ShadowDistance");
    return s;
}

float CharacterLights::bounce(World& w, Object* mesh) {
    Object* e = mesh ? w.get_object(mesh, "LightEnvironment") : nullptr;
    return e && w.get_bool(e, "bEnabled") ? w.get_float(e, "BouncedLightingIntensity") : 0;
}

// 0x00ff58ce: AmbientShadowColor, a lamp of the shadow alone.
static void least_lamp(const CharacterLights::Settings& s, LightSphere& cast) {
    const Vec3 d = s.ambient_from;
    const float length = std::sqrt(dot(d, d));
    if (length > 1e-4f) cast.lamp({d.x/length, d.y/length, d.z/length}, s.ambient);
}

bool CharacterLights::gather(World& w, const Object* source, const Vec3& at, const Settings& s, bool dynamic,
                             LightSphere& out, LightSphere* cast, size_t& from_light, int* rays, State* state, std::vector<Part>* parts) {
    const auto& order = dynamic ? riding_ : standing_;
    for (; from_light < order.size(); ++from_light) {
        if (!dynamic && (from_light = next_in_reach(at, from_light)) >= order.size()) break;
        auto& l = lights_[order[from_light]];
        if (!((s.environment ? l.channels : l.plain) & s.channels)) continue;
        if (l.volumes && !l.volumes->reaches(at, s.extent)) continue;
        // Once a tick for everybody; a sum out of turn asks again.
        if (l.changes && (!rays || l.read != ticks_)) {
            l.read = ticks_;
            if (l.dynamic) place(w, l);
            reach(l);
        }
        float gain = 1;
        Vec3 from{0, 0, 1}, end;
        if (l.kind == Light::Kind::Directional) {
            from = {-l.direction.x, -l.direction.y, -l.direction.z};
            end = {at.x + from.x*kFarLight, at.y + from.y*kFarLight, at.z + from.z*kFarLight};
        } else if (l.kind != Light::Kind::Sky) {
            const Vec3 d{l.at.x-at.x, l.at.y-at.y, l.at.z-at.z};
            const float square = dot(d, d);
            if (square >= l.radius*l.radius) continue;
            const float length = std::sqrt(square);
            if (length > 0) from = {d.x/length, d.y/length, d.z/length};
            if (l.kind == Light::Kind::Spot) {
                const float k = std::clamp((-dot(from, l.direction)-l.cone.outer)*l.cone.scale, 0.f, 1.f);
                if (k <= 0) continue;
                gain = k*k;
            }
            gain *= std::pow(1-square/(l.radius*l.radius), l.falloff);
            end = l.at;
        }
        const auto& f = fields(l.component->cls);
        const uint8_t* props = l.component->props;
        if (!f.enabled || !bool_get(f.enabled, props + f.enabled->offset)) continue;
        float color[3], lower[3]{};
        Fields::read(f.color, f.brightness, props, color);
        if (l.kind == Light::Kind::Sky) {
            ++counts.near;
            Fields::read(f.lower_color, f.lower_brightness, props, lower);
            out.sky(color, lower);
            if (cast && l.composite) cast->sky(color, lower);
        } else {
            if ((color[0]+color[1]+color[2])*gain <= 0) continue;
            if (l.shadows) {
                Answer* a = nullptr;
                bool ask = true;
                if (state) {
                    for (auto& x : state->answers) if (x.lamp == l.component) a = &x;
                    if (a) {
                        const double age = now_ - a->when;
                        const Vec3 d{at.x-a->at.x, at.y-a->at.y, at.z-a->at.z};
                        ask = age < 0 || (dynamic ? age >= kRiding : age >= kStanding || dot(d, d) > kStep*kStep);
                        if (dynamic && age < kRidingAtMost && rays && *rays <= 0) ask = false;
                    }
                    if (ask && !dynamic && rays && *rays <= 0) return false;  // goes on here in the next tick
                    if (!a) a = &state->answers.emplace_back(Answer{l.component, {}, -kKept, false});
                }
                bool dark = a && a->dark;
                if (ask) {
                    ++counts.rays;
                    if (rays) --*rays;
                    dark = in_the_way(source, l.component, at, end);
                    if (a) *a = {l.component, at, now_, dark};
                }
                if (dark) { ++counts.near; continue; }
            }
            ++counts.near;
            for (float& x : color) x *= gain;
            out.lamp(from, color);
            if (cast && l.composite) cast->lamp(from, color);
        }
        if (parts) parts->push_back({&l, from, {color[0], color[1], color[2]}, {lower[0], lower[1], lower[2]}});
    }
    return true;
}

LightSphere CharacterLights::sum(World& w, const Object* source, const Vec3& at, const Settings& s, bool dynamic,
                                 std::vector<Part>* parts, LightSphere* cast) {
    if (!ready_) scan(w);
    LightSphere out;
    size_t light = 0;
    if (cast && !dynamic) least_lamp(s, *cast);
    gather(w, source, at, s, dynamic, out, cast, light, nullptr, nullptr, parts);
    out.bounce(s.bounce);
    out.glow(s.glow);
    return out;
}

float CharacterLights::slower(float distance, float radius) {
    if (radius <= 0) return 1;
    return std::clamp(distance/(2*std::max(radius, 50.f)), 1.f, 10.f);  // 0x00ff2810 starts with a ball of 50
}

void CharacterLights::start(World& w, State& s, Object* mesh, const Vec3& at) {
    s.settings = settings(w, mesh);
    s.built = {};
    s.built_cast = {};
    if (s.settings.casts) least_lamp(s.settings, s.built_cast);
    s.light = 0;
    s.building = true;
    s.from = at;
}

void CharacterLights::finish(State& s, double now) {
    ++counts.sums;
    s.building = false;
    s.shown.bounce = s.settings.bounce;
    std::copy_n(s.settings.glow, 3, s.shown.glow);
    s.shown.casts = s.settings.casts;
    s.shown.light_distance = s.settings.light_distance;
    s.shown.shadow_distance = s.settings.shadow_distance;
    // 0x00ff5b40: the time to the next sum is spread by a fifth to either side, so that people do not ask together.
    s.last = now;
    for (int i = 0; i < 2; ++i) {
        s.draws = s.draws*1664525u + 1013904223u;
        s.wait[i] = (.8f + .4f*float(s.draws >> 8)/float(1 << 24))*(i ? s.settings.hidden : s.settings.interval);
    }
    s.next = s.built;
    s.next_cast = s.built_cast;
    if (!s.ready || !s.visible) s.current = s.next, s.cast = s.next_cast;  // nobody sees the step
    s.ready = true;
    s.answers.erase(std::remove_if(s.answers.begin(), s.answers.end(), [&](const Answer& a) { return now - a.when > 2*kStanding; }),
                    s.answers.end());
}

const CharacterLights::Lit* CharacterLights::known(const Object* key) const {
    for (const auto& s : states_) if (s.key == key) return s.ready && s.visible && now_ - s.before <= kGone ? &s.shown : nullptr;
    return nullptr;
}

void CharacterLights::tick(World& w, double now) {
    if (states_.empty()) return;  // nobody has asked: the light is off
    states_.erase(std::remove_if(states_.begin(), states_.end(), [&](const State& s) { return s.before < now - kKept || s.before > now; }),
                  states_.end());
    // One budget for everybody: a sum may take some ticks, and who waits longest goes first.
    ++ticks_;
    looks_ = false;
    if (auto* player = w.local_player()) if (auto* controller = player->controller()) look_from(me_player_view(w, controller).location);
    now_ = now;
    int rays = kRays;
    // The level in one tick and the movers in the next: both together cost more than a tick has for the light.
    const auto wish = std::exchange(floor_, {});
    const auto half = std::exchange(floor_half_, {});
    const auto of = [&](const Object* key) { return key && std::any_of(states_.begin(), states_.end(), [&](const State& s) { return s.key == key; }); };
    const bool second = of(half.key), first = !second && !floor_last_ && of(wish.key);
    floor_last_ = second;
    if (first || second) {
        ++counts.rays;
        --rays;
        auto next = second ? half : wish;
        auto* body = const_cast<Object*>(next.key);
        const Vec3 &from = next.from, to{from.x, from.y, from.z - next.down};
        SweepHit hit;
        const auto nearer = [&] { next.normal = hit.normal, next.time = hit.time, next.found = true; };
        if (first) {
            if (me_trace::world_ray(body, from, to, kRay, hit)) nearer();
            floor_half_ = next;
        } else {
            ActorLineTrace policy{body, ActorTraceTargets::World};
            policy.flags = kRay;
            if (actor_trace(w, body, from, to, {}, false, &hit, &policy) && (!next.found || hit.time <= next.time)) nearer();
            auto& f = std::find_if(states_.begin(), states_.end(), [&](const State& s) { return s.key == next.key; })->shown.floor;
            const Vec3 n = next.normal, p{from.x, from.y, from.z - next.down*next.time};
            f = {from, now, next.found && n.z > .5f, {n.x, n.y, n.z, dot(n, p)}};
        }
    }
    std::vector<State*>& due = due_;
    due.clear();
    for (auto& s : states_) if (s.building) due.push_back(&s);
    std::sort(due.begin(), due.end(), [](const State* a, const State* b) { return a->due() != b->due() ? a->due() < b->due() : a < b; });
    for (State* s : due) {
        if (!gather(w, s->key, s->from, s->settings, false, s->built, s->settings.casts ? &s->built_cast : nullptr, s->light, &rays, s, nullptr)) break;
        finish(*s, now);
    }
    riding_rays_ = kRays;
}

const CharacterLights::Lit& CharacterLights::sample(World& w, const Object* key, Object* mesh, const Vec3& at, double now, bool visible) {
    if (!ready_) scan(w);
    auto it = std::find_if(states_.begin(), states_.end(), [&](const State& x) { return x.key == key; });
    if (it == states_.end()) {
        if (states_.size() >= kStates) {  // who was not asked for longest makes room
            const auto old = std::min_element(states_.begin(), states_.end(), [](const State& a, const State& b) { return a.before < b.before; });
            if (old->before < now) states_.erase(old);
        }
        states_.emplace_back();
        it = states_.end() - 1;
        it->key = key;
        it->draws = uint32_t(states_.size())*7919u;
        it->last = it->before = now;
    }
    auto& s = *it;
    if (now - s.before > kGone) {
        s.visible = false;
        const Vec3 d{at.x-s.from.x, at.y-s.from.y, at.z-s.from.z};
        if (dot(d, d) > kMoved*kMoved) s.ready = s.building = false;
    }
    s.visible = visible;
    // Asked anew in every tick: who comes near, or into the picture, waits no longer than the people there.
    const Vec3 far{at.x-eye_.x, at.y-eye_.y, at.z-eye_.z};
    s.slower = looks_ ? slower(std::sqrt(dot(far, far)), s.settings.radius) : 1;
    if (!s.building && (!s.ready || now >= s.due())) start(w, s, mesh, at);
    if (!visible) { s.before = now; return s.shown; }
    if (!s.ready) {
        // In the picture before the first sum is done: now, whatever it costs.
        ++counts.late;
        gather(w, key, s.from, s.settings, false, s.built, s.settings.casts ? &s.built_cast : nullptr, s.light, nullptr, &s, nullptr);
        finish(s, now);
    } else {
        // 0x00ff29d0: in a straight line, so that it arrives when the next sum is due.
        const double left = std::max(s.due() - now, 1e-5);
        const float alpha = float(std::clamp((now - s.before)/left, 0., 1.));
        s.current.towards(s.next, alpha);
        if (s.shown.casts) s.cast.towards(s.next_cast, alpha);
    }
    s.before = now;
    s.shown.direct = s.current;
    if (s.shown.casts) s.shown.cast = s.cast;
    size_t light = 0;
    gather(w, key, at, s.settings, true, s.shown.direct, s.shown.casts ? &s.shown.cast : nullptr, light, &riding_rays_, &s, nullptr);
    return s.shown;
}

}  // namespace amr
