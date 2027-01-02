#pragma once
// A lamp of a level, and the light that it gives to a point. The cook bakes some of them, the game moves the others.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>

#include "core/vm.h"
#include "core/ue_math.h"

namespace amr::me {

using Light3 = std::array<float,3>;

struct PlacedLight {
    enum class Kind { Point, Spot, Directional, Sky } kind = Kind::Point;
    Vec3 origin{}, direction{};  // direction: the way the light travels
    float radius = 0, falloff = 2, inner = 1, outer = 0;  // cone limits are cosines
    Light3 color{}, lower{};     // linear, brightness included; `lower` is the ground half of a sky light
    uint32_t channels = 0;       // for a direct meeting
    uint32_t composite = 0;      // for a light environment: CompositeDynamic stands for Dynamic
    bool shadows = false;
    bool movable = false;  // a lamp that rides with a lift: each point is lit by itself
};

inline float dot3(const Vec3& a, const Vec3& b) { return a.x*b.x+a.y*b.y+a.z*b.z; }

// Light that arrives at a point, and the direction it comes from.
inline Light3 arriving(const PlacedLight& l, const Vec3& at, Vec3& from) {
    float gain = 1;
    if (l.kind == PlacedLight::Kind::Directional) from={-l.direction.x,-l.direction.y,-l.direction.z};
    else {
        const Vec3 d{l.origin.x-at.x,l.origin.y-at.y,l.origin.z-at.z};
        const float square = dot3(d,d), length = std::sqrt(square);
        from = length > 0 ? Vec3{d.x/length,d.y/length,d.z/length} : Vec3{0,0,1};
        gain = l.radius > 0 ? std::pow(std::max(0.f,1-square/(l.radius*l.radius)),l.falloff) : 0;
        if (l.kind == PlacedLight::Kind::Spot) {
            const float k = std::clamp((-dot3(from,l.direction)-l.outer)/std::max(1e-4f,l.inner-l.outer),0.f,1.f);
            gain *= k*k;
        }
    }
    return {l.color[0]*gain,l.color[1]*gain,l.color[2]*gain};
}

// The bits of some channels, by their names in the struct of a component.
inline uint32_t channel_bits(const Object* component, std::initializer_list<const char*> wanted) {
    const auto* p = component && component->cls ? component->cls->find_prop(names().make("LightingChannels")) : nullptr;
    if (!p || p->pk != PropKind::Struct || !p->ref) return 0;
    uint32_t bits = 0;
    for (const char* name : wanted) {
        const auto* b = static_cast<const Struct*>(p->ref)->find_prop(names().make(name));
        if (b && b->pk == PropKind::Bool) bits |= b->bool_mask;
    }
    return bits;
}

// Lighting channels are named bits of a struct. `composite` moves CompositeDynamic onto Dynamic,
// the way a light environment reads a light.
inline uint32_t lighting_channels(const Object* component, bool composite = false) {
    const auto* p = component && component->cls && component->props
        ? component->cls->find_prop(names().make("LightingChannels")) : nullptr;
    if (!p || p->pk != PropKind::Struct || !p->ref) return 0;
    const auto* type = static_cast<const Struct*>(p->ref);
    auto bit = [&](const char* name) {
        const auto* b = type->find_prop(names().make(name));
        return b && b->pk == PropKind::Bool ? b->bool_mask : 0u;
    };
    uint32_t bits = 0;
    std::memcpy(&bits,component->props+p->offset,std::min<size_t>(4,size_t(p->elem_size)));
    bits &= ~bit("bInitialized");
    if (composite) {
        const bool on = bits & bit("CompositeDynamic");
        bits = (bits & ~(bit("Dynamic") | bit("CompositeDynamic"))) | (on ? bit("Dynamic") : 0);
    } else bits &= ~bit("CompositeDynamic");
    return bits;
}

// Those of a mesh that moves. The PC gives Dynamic alone to one whose channels nobody set, when it attaches it (0x00d321a0).
inline uint32_t moving_channels(const Object* component) {
    const uint32_t mark = channel_bits(component, {"bInitialized"});
    const auto* p = mark ? component->cls->find_prop(names().make("LightingChannels")) : nullptr;
    uint32_t bits = 0;
    if (p && component->props) std::memcpy(&bits, component->props + p->offset, std::min<size_t>(4, size_t(p->elem_size)));
    return bits & mark ? lighting_channels(component) : channel_bits(component, {"Dynamic"});
}

} // namespace amr::me
