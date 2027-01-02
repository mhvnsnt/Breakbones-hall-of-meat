#include "core/morph.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/anim.h"
#include "core/linker.h"
#include "core/package.h"
#include "core/particle_source.h"
#include "core/script.h"
#include "detmath.h"

namespace amr {

// UMorphTarget::Serialize of the PC (version 536): the number of levels, then for each one the changed vertices
// (18 bytes: the move, the change of the normal, the vertex) and how many vertices the whole level has.
bool load_morph_shape(Object* target, MorphShape* out, std::string* error) {
    *out = {};
    CookedBody body;
    // A target sets no property: its list is empty, and the reader cannot vouch for that. The checks below can.
    if (!target || !target->package || target->export_index < 0 ||
        (!read_cooked_body_prefix(*target->package, size_t(target->export_index), SIZE_MAX, &body) && !body.tail)) {
        if (error) *error = body.error.empty() ? "a morph target without its bytes" : body.error;
        return false;
    }
    size_t at = body.tail;
    const auto word = [&] {
        uint32_t v = 0;
        if (at + 4 <= body.size) std::memcpy(&v, body.data + at, 4);
        at += 4;
        return v;
    };
    constexpr size_t stride = 18;
    const uint32_t levels = word(), count = word();
    if (!levels || at > body.size || count > (body.size - at) / stride) {
        if (error) *error = "not a morph target: " + target->path();
        return false;
    }
    out->name = target->name;
    out->deltas.resize(count);
    for (auto& d : out->deltas) {
        const uint8_t* p = body.data + at;
        std::memcpy(&d.position, p, 12);
        std::memcpy(d.normal, p + 12, 3);
        std::memcpy(&d.vertex, p + 16, 2);
        at += stride;
    }
    out->base_vertices = word();
    if (at > body.size || !std::is_sorted(out->deltas.begin(), out->deltas.end(),
                                          [](const auto& a, const auto& b) { return a.vertex < b.vertex; }) ||
        (count && out->deltas.back().vertex >= out->base_vertices)) {
        if (error) *error = "a morph target with a wrong vertex: " + target->path();
        return false;
    }
    return true;
}

std::vector<Object*> morph_targets(Object* component) {
    std::vector<Object*> out;
    const auto sets = apt::property(component, "MorphSets");
    for (int32_t i = sets.array().num; i-- > 0;) {
        const auto targets = apt::property(sets.element(i).object(), "Targets");
        for (int32_t j = 0; j < targets.array().num; ++j) {
            auto* target = targets.element(j).object();
            if (target && std::none_of(out.begin(), out.end(), [&](const Object* o) { return o->name == target->name; }))
                out.push_back(target);
        }
    }
    return out;
}

static void add_active(Object* node, float weight, int depth, std::vector<ActiveMorph>* out) {
    if (!node || !node->props || depth > 16) return;
    if (apt::is_a(node, "MorphNodePose")) {
        const Name name = apt::property(node, "MorphName").as<Name>(PropKind::Name);
        if (!name.none()) out->push_back({name, apt::property(node, "Weight").as<float>(PropKind::Float) * weight});
        return;
    }
    if (!apt::is_a(node, "MorphNodeWeight")) return;
    const float own = apt::property(node, "NodeWeight").as<float>(PropKind::Float);
    if (own < .01f) return;
    // The PC follows the first connector of a weight node.
    const auto children = apt::property(node, "NodeConns").element(0).field("ChildNodes");
    for (int32_t i = 0; i < children.array().num; ++i) add_active(children.element(i).object(), own * weight, depth + 1, out);
}

void active_morphs(Object* component, std::vector<ActiveMorph>* out) {
    out->clear();
    const auto roots = apt::property(apt::property(component, "Animations").object(), "RootMorphNodes");
    for (int32_t i = 0; i < roots.array().num; ++i) add_active(roots.element(i).object(), 1.f, 0, out);
}


float forearm_turn(const Mat4& forearm, const Mat4& roll) {
    const float *z = roll.m + 8, *y = forearm.m + 4;
    const float length = std::sqrt(z[0]*z[0] + z[1]*z[1] + z[2]*z[2]) * (y[0]*y[0] + y[1]*y[1] + y[2]*y[2]);
    const float turn = length > 0.f ? (z[0]*y[0] + z[1]*y[1] + z[2]*y[2]) / length : 0.f;
    return detmath::asin(std::max(-1.f, std::min(1.f, turn))) * 0.636619772f;  // 2 / pi
}

}  // namespace amr
