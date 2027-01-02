#include "vita/body_shadow.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace amr::vita {
namespace {
constexpr float kFalloff = .5f;                    // ShadowFalloffExponent of the lamp that 0x00ff3e50 makes
constexpr float kLeast = 32, kMost = 1024;         // texels of a shadow on the PC, at 2 for each pixel of the radius

// Numbers its keys in the order of their first sight. Emptied by turning a page.
class Numbers {
    struct Slot { uint64_t key; uint32_t page, number; };
    std::vector<Slot> slots_;
    uint32_t page_ = 0, count_ = 0;
public:
    explicit Numbers(size_t keys) {
        size_t n = 64;
        while (n < 2*keys) n *= 2;
        slots_.resize(n);
    }
    void clear() { ++page_, count_ = 0; }
    uint32_t count() const { return count_; }
    uint32_t operator()(uint64_t key) {
        const size_t mask = slots_.size() - 1;
        size_t at = size_t((key*0x9e3779b97f4a7c15ull) >> 32) & mask;
        while (slots_[at].page == page_ && slots_[at].key != key) at = (at + 1) & mask;
        if (slots_[at].page != page_) slots_[at] = {key, page_, count_++};
        return slots_[at].number;
    }
};
}

BodyShadow body_shadow(const ShadowShade& shade, const NpcSphere& body, float light_distance, float shadow_distance,
                       const float plane[4], float pixels) {
    BodyShadow out;
    if (!shade.any || body.radius <= 0 || 2*pixels <= kLeast) return out;
    const auto& c = body.center;
    const auto& d = shade.towards;
    const float height = plane[0]*c.x + plane[1]*c.y + plane[2]*c.z - plane[3];
    const float slope = plane[0]*d.x + plane[1]*d.y + plane[2]*d.z;
    if (height <= 0 || slope <= 1e-3f) return out;
    // Along the light, from the lamp to where the middle of the body falls on the floor.
    const float way = light_distance*body.radius + height/slope;
    const float reach = (light_distance + shadow_distance + 2)*body.radius;
    if (way >= reach) return out;
    const float far = std::pow(1 - way*way/(reach*reach), kFalloff);
    const float small = std::pow(std::min(1.f, (2*pixels - kLeast)/(kMost - kLeast)), .2f);
    out.on = true;
    for (int k = 0; k < 3; ++k) out.frame[k] = std::sqrt(std::max(0.f, 1 + (shade.left[k] - 1)*far*small));
    const float from = light_distance*body.radius;
    out.light = {c.x + d.x*from, c.y + d.y*from, c.z + d.z*from};
    std::copy_n(plane, 4, out.plane);
    return out;
}

bool press_body(const BodyShadow& s, const float wvp[16], const Vec3& eye, float lift, float out[16]) {
    // For the light L and the plane n.p = d, the vertex P falls on (P (n.L-d) - L (n.P-d)) / (n.L - n.P).
    const double n[3] = {s.plane[0], s.plane[1], s.plane[2]}, light[3] = {s.light.x, s.light.y, s.light.z};
    const double level = n[0]*light[0] + n[1]*light[1] + n[2]*light[2], above = level - s.plane[3];
    const double see = n[0]*eye.x + n[1]*eye.y + n[2]*eye.z - s.plane[3];
    if (above <= 0 || see <= std::abs(lift) + 1) return false;
    // In the picture the light is a point too: that keeps the numbers small, thousands of units from the origin.
    double at[4];
    for (int k = 0; k < 4; ++k) at[k] = light[0]*wvp[k] + light[1]*wvp[4+k] + light[2]*wvp[8+k] + wvp[12+k];
    // Towards the eye the pixel stays and only the depth changes: the clip point of the eye has nothing but a depth.
    const double depth = double(eye.x)*wvp[2] + double(eye.y)*wvp[6] + double(eye.z)*wvp[10] + wvp[14];
    const double pull = lift/(see - lift)*depth;
    for (int k = 0; k < 4; ++k) {
        for (int i = 0; i < 3; ++i) out[i*4+k] = float(above*wvp[i*4+k] - n[i]*(at[k] + (k == 2 ? pull : 0)));
        out[12+k] = float(above*wvp[12+k] + s.plane[3]*at[k] + (k == 2 ? pull*level : 0));
    }
    return true;
}

std::vector<uint16_t> shadow_triangles(const AliceMesh& mesh, size_t most) {
    std::vector<uint16_t> all;
    for (const auto& s : mesh.sections) {
        const uint32_t flags = s.material >= 0 && size_t(s.material) < mesh.materials.size()
            ? mesh.materials[size_t(s.material)].flags : 0;
        if (flags & (kAliceTranslucent | kMeRotorPan | kMeRotorSpin | kMeAircraftGlass)) continue;
        if (size_t(s.first_index) + s.index_count > mesh.indices.size()) continue;
        all.insert(all.end(), mesh.indices.begin() + s.first_index, mesh.indices.begin() + s.first_index + s.index_count/3*3);
    }
    if (all.size() <= most*3 || !most || mesh.vertices.empty()) return all.size() <= most*3 ? all : std::vector<uint16_t>();
    // One vertex for each small box of the bind pose, the outermost: that keeps the outline. Limbs that touch stay apart by
    // the bone that they follow.
    const auto bone = [](const AliceVertex& v) { return v.bone[std::max_element(v.weight, v.weight + 4) - v.weight]; };
    std::vector<uint16_t> to(mesh.vertices.size()), out;
    Numbers boxes(to.size()), once(all.size()/3);
    struct Middle { Vec3 at{}; int count = 0; };
    std::array<Middle, 256> middle;
    for (const auto& v : mesh.vertices) {
        auto& m = middle[bone(v)];
        m.at = {m.at.x + v.pos.x, m.at.y + v.pos.y, m.at.z + v.pos.z};
        ++m.count;
    }
    std::vector<float> away(to.size());
    for (size_t i = 0; i < away.size(); ++i) {
        const auto& v = mesh.vertices[i];
        const auto& m = middle[bone(v)];
        const float x = v.pos.x - m.at.x/float(m.count), y = v.pos.y - m.at.y/float(m.count), z = v.pos.z - m.at.z/float(m.count);
        away[i] = x*x + y*y + z*z;
    }
    const Vec3 lo = mesh.bounds_min, hi = mesh.bounds_max;
    const float size = std::max({hi.x-lo.x, hi.y-lo.y, hi.z-lo.z, 1.f});
    std::vector<uint32_t> in(to.size());
    std::vector<uint16_t> outermost;
    for (float box = size/100; box < 2*size; ) {
        boxes.clear();
        outermost.clear();
        for (size_t i = 0; i < to.size(); ++i) {
            const auto& v = mesh.vertices[i];
            const auto cell = [&](float a, float b) { return uint64_t(std::max(0.f, (a-b)/box)) & 0xffff; };
            const uint64_t key = cell(v.pos.x, lo.x) | cell(v.pos.y, lo.y) << 16 | cell(v.pos.z, lo.z) << 32 | uint64_t(bone(v)) << 48;
            in[i] = boxes(key);
            if (in[i] == outermost.size()) outermost.push_back(uint16_t(i));
            else if (away[i] > away[outermost[in[i]]]) outermost[in[i]] = uint16_t(i);
        }
        for (size_t i = 0; i < to.size(); ++i) to[i] = outermost[in[i]];
        out.clear();
        once.clear();
        for (size_t i = 0; i < all.size(); i += 3) {
            uint16_t t[3] = {to[all[i]], to[all[i+1]], to[all[i+2]]};
            if (t[0] == t[1] || t[1] == t[2] || t[2] == t[0]) continue;
            std::sort(t, t + 3);  // both sides are drawn
            const uint32_t known = once.count();
            if (once(uint64_t(t[0]) | uint64_t(t[1]) << 16 | uint64_t(t[2]) << 32) == known) out.insert(out.end(), t, t + 3);
        }
        if (out.size() <= most*3) return out;
        box *= std::max(1.05f, std::pow(float(out.size())/float(most*3), .35f));  // a flat mesh loses them faster than a round one
    }
    return {};
}

}  // namespace amr::vita
