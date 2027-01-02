#include "me_body_pairs.h"

#include <algorithm>
#include <cmath>

#include "detmath.h"

namespace amr {
namespace {
Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 mul(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float length(Vec3 a) { return detmath::sqrt(dot(a, a)); }

struct Box {
    Vec3 center, axis[3];
    float half[3];
    explicit Box(const MeBodyShape& s) : center(s.center) {
        const Vec3 sides[] = {s.x, s.y, s.z};
        for (int i = 0; i < 3; ++i) {
            half[i] = length(sides[i]);
            axis[i] = half[i] > 0 ? mul(sides[i], 1.f / half[i]) : Vec3{};
        }
    }
    float wide(Vec3 way) const {
        return half[0] * std::fabs(dot(axis[0], way)) + half[1] * std::fabs(dot(axis[1], way)) + half[2] * std::fabs(dot(axis[2], way));
    }
};

int balls(Vec3 one, float r, Vec3 other, float s, MeShapeContact* out) {
    const Vec3 d = sub(one, other);
    const float far = length(d), depth = r + s - far;
    if (!(depth > 0)) return 0;
    const Vec3 n = far > 1e-6f ? mul(d, 1.f / far) : Vec3{0, 0, 1};
    *out = {add(other, mul(n, s - .5f * depth)), n, depth};
    return 1;
}

// A ball against a box. The normal points to the ball.
int ball_box(Vec3 middle, float r, const Box& box, MeShapeContact* out) {
    const Vec3 d = sub(middle, box.center);
    float local[3], held[3];
    bool inside = true;
    for (int i = 0; i < 3; ++i) {
        local[i] = dot(d, box.axis[i]);
        held[i] = std::clamp(local[i], -box.half[i], box.half[i]);
        inside &= held[i] == local[i];
    }
    if (inside) {
        int side = 0;
        for (int i = 1; i < 3; ++i)
            if (box.half[i] - std::fabs(local[i]) < box.half[side] - std::fabs(local[side])) side = i;
        const Vec3 n = mul(box.axis[side], local[side] < 0 ? -1.f : 1.f);
        const float depth = box.half[side] - std::fabs(local[side]) + r;
        *out = {add(middle, mul(n, .5f * depth - r)), n, depth};
        return 1;
    }
    Vec3 near = box.center;
    for (int i = 0; i < 3; ++i) near = add(near, mul(box.axis[i], held[i]));
    const Vec3 out_of = sub(middle, near);
    const float far = length(out_of), depth = r - far;
    if (!(depth > 0) || !(far > 0)) return 0;
    const Vec3 n = mul(out_of, 1.f / far);
    *out = {sub(near, mul(n, .5f * depth)), n, depth};
    return 1;
}

int boxes(const Box& a, const Box& b, MeShapeContact* out) {
    const Vec3 d = sub(a.center, b.center);
    float least = 1e30f;
    Vec3 normal{};
    int kind = -1;  // 0-2 a side of a, 3-5 a side of b, 6-14 an edge of each
    const auto apart = [&](Vec3 way, int which, float worse) {
        const float along = dot(d, way), depth = a.wide(way) + b.wide(way) - std::fabs(along);
        if (!(depth > 0)) return true;
        if (depth * worse + (worse > 1 ? 1e-3f : 0.f) < least) {
            least = depth * worse;
            normal = along < 0 ? mul(way, -1.f) : way;
            kind = which;
        }
        return false;
    };
    for (int i = 0; i < 3; ++i)
        if (apart(a.axis[i], i, 1.f)) return 0;
    for (int i = 0; i < 3; ++i)
        if (apart(b.axis[i], 3 + i, 1.f)) return 0;
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) {
            const Vec3 way = cross(a.axis[i], b.axis[k]);
            const float size = length(way);
            // Two edges give one contact and a side gives up to eight, so a side wins unless the edges are clearly nearer.
            if (size > 1e-3f && apart(mul(way, 1.f / size), 6 + 3 * i + k, 1.05f)) return 0;
        }
    if (kind < 0) return 0;
    if (kind >= 6) {
        const int i = (kind - 6) / 3, k = (kind - 6) % 3;
        Vec3 p = a.center, q = b.center;
        for (int j = 0; j < 3; ++j) {
            if (j != i) p = add(p, mul(a.axis[j], dot(a.axis[j], normal) > 0 ? -a.half[j] : a.half[j]));
            if (j != k) q = add(q, mul(b.axis[j], dot(b.axis[j], normal) > 0 ? b.half[j] : -b.half[j]));
        }
        const Vec3 u = a.axis[i], v = b.axis[k], r = sub(q, p);
        const float uv = dot(u, v), ur = dot(u, r), vr = dot(v, r), under = std::max(1.f - uv * uv, 1e-7f);
        const float s = std::clamp((ur - uv * vr) / under, -a.half[i], a.half[i]), t = std::clamp((uv * ur - vr) / under, -b.half[k], b.half[k]);
        *out = {mul(add(add(p, mul(u, s)), add(q, mul(v, t))), .5f), normal, least / 1.05f};
        return 1;
    }
    // The side of one box, and what of the nearest side of the other lies over it.
    const Box &flat = kind < 3 ? a : b, &lies = kind < 3 ? b : a;
    const int side = kind % 3;
    const Vec3 up = kind < 3 ? mul(normal, -1.f) : normal;  // away from the flat box
    int under = 0;
    for (int i = 1; i < 3; ++i)
        if (std::fabs(dot(lies.axis[i], up)) > std::fabs(dot(lies.axis[under], up))) under = i;
    const int e = (under + 1) % 3, f = (under + 2) % 3;
    const Vec3 middle = add(lies.center, mul(lies.axis[under], dot(lies.axis[under], up) > 0 ? -lies.half[under] : lies.half[under]));
    Vec3 poly[16], cut[16];
    int count = 4;
    for (int i = 0; i < 4; ++i)
        poly[i] = add(middle, add(mul(lies.axis[e], i == 0 || i == 3 ? -lies.half[e] : lies.half[e]), mul(lies.axis[f], i < 2 ? -lies.half[f] : lies.half[f])));
    for (int edge = 0; edge < 4 && count; ++edge) {
        const int j = (side + 1 + edge / 2) % 3;
        const Vec3 way = mul(flat.axis[j], edge & 1 ? -1.f : 1.f);
        const float limit = dot(flat.center, way) + flat.half[j];
        int kept = 0;
        for (int i = 0; i < count; ++i) {
            const Vec3 p = poly[i], q = poly[(i + 1) % count];
            const float in = limit - dot(p, way), next = limit - dot(q, way);
            if (in >= 0) cut[kept++] = p;
            if ((in >= 0) != (next >= 0)) cut[kept++] = add(p, mul(sub(q, p), in / (in - next)));
        }
        count = kept;
        std::copy(cut, cut + count, poly);
    }
    const float top = dot(flat.center, up) + flat.half[side];
    int found = 0;
    for (int i = 0; i < count && found < kMeShapeContacts; ++i) {
        const float depth = top - dot(poly[i], up);
        if (depth > 0) out[found++] = {add(poly[i], mul(up, .5f * depth)), normal, depth};
    }
    return found;
}
}  // namespace

int me_shape_contacts(const MeBodyShape& one, const MeBodyShape& other, MeShapeContact out[kMeShapeContacts]) {
    const auto places = [](const MeBodyShape& s) { return dot(s.z, s.z) > 0 ? 3 : 1; };
    const auto place = [](const MeBodyShape& s, int i) { return add(s.center, mul(s.z, i == 1 ? 1.f : i == 2 ? -1.f : 0.f)); };
    if (one.radius == 0 && other.radius == 0) return boxes(Box(one), Box(other), out);
    int found = 0;
    if (one.radius > 0 && other.radius > 0) {
        for (int i = 0; i < places(one); ++i)
            for (int k = 0; k < places(other) && found < kMeShapeContacts; ++k) found += balls(place(one, i), one.radius, place(other, k), other.radius, out + found);
        return found;
    }
    const auto &round = one.radius > 0 ? one : other, &flat = one.radius > 0 ? other : one;
    const Box box(flat);
    for (int i = 0; i < places(round); ++i) {
        if (!ball_box(place(round, i), round.radius, box, out + found)) continue;
        if (&round == &other) out[found].normal = mul(out[found].normal, -1.f);
        ++found;
    }
    return found;
}

}  // namespace amr
