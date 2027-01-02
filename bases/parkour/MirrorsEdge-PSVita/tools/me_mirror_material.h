#pragma once
// The surfaces that show the picture of a mirror, and the mirrors of the loaded maps. docs/engine/rule-mirrors-of-a-level.md.
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/collision_instanced.h"
#include "core/linker.h"
#include "core/me_mirror.h"
#include "core/ue_math.h"
#include "me_diffuse_material.h"

namespace amr::me::mirrors {

// What the picture is multiplied by before it is added to the rest of the surface.
struct Part {
    graph::Program factor;
    bool lit = false;  // the light of the surface falls on it too
};

// The colour is `picture * factor + rest` when no step but products and sums touches the picture. The base image of the
// surface is the rest, baked with a black picture. Anything else has no factor.
inline std::optional<Part> part(const graph::Program& p, std::string* why = nullptr) {
    using graph::Op;
    const auto no = [&](const char* text) { if (why) *why = text; return std::nullopt; };
    if (p.mirror_reads.empty() || !p.complete()) return no("mirror-not-read");
    Part out;
    out.factor = p;
    auto& q = out.factor;
    // The factor of each register: -1 when the picture has no part in it, -2 when it has one that is no factor.
    std::map<int, int> done;
    const auto walk = [&](const auto& self, int id) -> int {
        if (const auto it = done.find(id); it != done.end()) return it->second;
        const auto n = q.code.at(size_t(id));
        int at = -1;
        if (p.mirror_reads.count(id)) {
            at = q.emit({Op::Constant,0,0,0,graph::scalar(1),4});
        } else {
            std::vector<int> in;
            bool bad = false;
            for (int i : graph::Compiler::inputs_of(n)) {
                in.push_back(self(self, i));
                bad |= in.back() == -2;
            }
            const auto has = [&](size_t i) { return in.size() > i && in[i] >= 0; };
            if (bad) at = -2;
            else if (!has(0) && !has(1) && !has(2)) at = -1;
            else if (n.op == Op::Mask) at = (n.b & 7) == 7 ? q.emit({Op::Mask,in[0],n.b}) : -2;  // each channel stays its own
            else if (n.op == Op::Multiply) at = has(0) && has(1) ? -2 : has(0) ? q.emit({Op::Multiply,in[0],n.b}) : q.emit({Op::Multiply,n.a,in[1]});
            else if (n.op == Op::Divide && !has(1)) at = q.emit({Op::Divide,in[0],n.b});
            else if (n.op == Op::Add || n.op == Op::Subtract || (n.op == Op::Lerp && !has(2))) {
                const int none = q.constant(0), a = has(0) ? in[0] : none, b = has(1) ? in[1] : none;
                at = q.emit(n.op == Op::Lerp ? graph::Node{Op::Lerp,a,b,n.c} : graph::Node{n.op,a,b});
            } else at = -2;
        }
        done[id] = at;
        return at;
    };
    const int colour = p.color >= 0 ? walk(walk, p.color) : -1, glow = p.glow >= 0 ? walk(walk, p.glow) : -1;
    if (colour == -2 || glow == -2) return no("mirror-is-no-factor");
    if (colour >= 0 && glow >= 0) return no("mirror-in-two-parts");
    if (colour < 0 && glow < 0) return no("mirror-without-effect");
    if (p.alpha >= 0 && walk(walk, p.alpha) != -1) return no("mirror-in-the-coverage");
    out.lit = colour >= 0 && p.emission != p.color;
    q.color = q.select(colour >= 0 ? colour : glow, q.code[size_t(colour >= 0 ? colour : glow)].width > 3 ? 7 : 0);
    q.glow = q.alpha = q.emission = -1;
    q.masked = false;
    q.mirror = nullptr;
    q.mirror_reads.clear();
    if (q.film) {
        const auto reads = graph::reads(q);
        bool shown = false;
        for (size_t i = 0; i < q.code.size(); ++i)
            shown |= reads.node[i] && q.code[i].op == Op::Sample && q.textures[size_t(q.code[i].b)] == q.film;
        if (!shown) q.film = nullptr;
    }
    return out;
}

// The mirrors of the loaded maps, by the picture that each one draws. `at(component)` places a point of that component.
template<class At>
std::map<Object*, Mirror> of_maps(Linker& lk, At at) {
    std::map<Object*, Mirror> out;
    for (auto* o : lk.objects()) {
        if (!o || !o->cls || !o->props || (o->flags & RF_ArchetypeObject) || !apt::is_a(o, "SceneCaptureReflectComponent")) continue;
        auto* target = apt::property(o, "TextureTarget").object();
        auto* actor = o->outer;
        if (!target || !actor || !actor->cls || !actor->props || !apt::is_a(actor, "Actor")) continue;
        Mirror m;
        const auto turn = apt::property(actor, "Rotation").as<Rot3>(PropKind::Struct);
        const auto place = apt::property(actor, "Location").as<Vec3>(PropKind::Struct);
        float y[3], z[3];
        rot_axes(turn.pitch, turn.yaw, turn.roll, m.normal, y, z);
        m.place[0] = place.x, m.place[1] = place.y, m.place[2] = place.z;
        m.most = apt::property(o, "MaxUpdateDist").as<float>(PropKind::Float);
        m.reach = apt::property(o, "FarCullingDistance").as<float>(PropKind::Float);
        m.rate = apt::property(o, "FrameRate").as<float>(PropKind::Float);
        if (auto* volume = apt::property(actor, "ReflectionVolume").object(); volume && volume->props) {
            auto* brush = apt::property(volume, "BrushComponent").object();
            std::vector<alc3::LocalHull> hulls;
            if (brush && brush->props && alc3::read_hulls(brush, "BrushAggGeom", {}, &hulls)) {
                const auto pose = at(brush);
                for (const auto& hull : hulls) for (const auto& p : hull.points) {
                    const auto w = pose.point(p);
                    const float v[3] = {w.x, w.y, w.z};
                    for (int k = 0; k < 3; ++k) {
                        m.lo[k] = m.room ? std::min(m.lo[k], v[k]) : v[k];
                        m.hi[k] = m.room ? std::max(m.hi[k], v[k]) : v[k];
                    }
                    m.room = true;
                }
            }
        }
        out.emplace(target, m);
    }
    return out;
}

}  // namespace amr::me::mirrors
